// =====================================================================
//  Morse TX/RX v3.0 - firmware autonome pour M5Stack Cardputer ADV (Arduino IDE)
//  Interface en anglais. Mêmes fonctions/fichiers SD que le script Bruce morse.js v3.0
//
//  Arduino IDE : carte "ESP32S3 Dev Module", Flash Size 8MB,
//  USB CDC On Boot = Enabled. Bibliothèque : M5Cardputer (+ M5Unified, M5GFX).
//  Binaire pour Launcher : Croquis > Exporter les binaires compilés
//  -> prendre MorseTX.ino.bin (pas le .merged.bin)
//  Portage de bruce/morse.js v2.3 (mêmes fonctions, mêmes fichiers SD)
//
//  Menu : Envoyer / Messages SD / Balise / Recevoir / Réglages
//  Navigation : ; = haut   . = bas   Entrée = OK   ` (Échap) = retour/stop
//  Fichiers SD : /morse/messages.txt  /morse/config.json  /morse/recu.txt
//  (compatibles avec le script Bruce)
// =====================================================================
#include <M5Cardputer.h>
#include <SPI.h>
#include <SdFat.h>     // FAT16/FAT32 ET exFAT (bibliothèque "SdFat" de Bill Greiman)
#include <SPI.h>
#include <vector>

// ---------- Brochage ----------
constexpr int  PIN_LED        = 2;   // Grove fil JAUNE (G2)  -> LED + résistance
constexpr int  PIN_RELAY      = 3;   // EXT 14P broche 1 (G3) -> module relais
constexpr int  PIN_SENSOR     = 1;   // Grove fil BLANC (G1)  -> LDR / photodiode
constexpr int  PIN_SENSOR_PWR = 4;   // EXT 14P broche 3 (G4) -> 3,3 V pour la LDR
constexpr bool RELAY_ACTIVE_HIGH = true;
constexpr int  TONE_HZ = 700;

// microSD du Cardputer ADV
constexpr int SD_SCK = 40, SD_MISO = 39, SD_MOSI = 14, SD_CS = 12;

// LED RGB intégrée (WS2812 du Stamp-S3A)
constexpr bool USE_RGB      = true;
constexpr int  PIN_RGB_DATA = 21;    // à vérifier si elle reste éteinte
// Son alimentation passe par G38, partagé avec le rétroéclairage de l'écran :
// l'écran étant allumé, la LED est alimentée (on ne touche donc pas à G38).

// ---------- Fichiers ----------
const char* DIR_MORSE   = "/morse";
const char* CONFIG_FILE = "/morse/config.json";
const char* MSG_FILE    = "/morse/messages.txt";
const char* RX_FILE     = "/morse/recu.txt";
bool sdOk = false;
SdFs sd;               // carte SD (FAT32 ou exFAT)
SPIClass sdSpi(FSPI);          // bus SPI dédié à la carte SD (l'écran est sur un autre bus)
String sdInfo = "not tested";

// ---------- Réglages ----------
struct Config {
  int    wpm   = 15;      // vitesse des lettres
  int    eff   = 8;       // vitesse effective Farnsworth (>= wpm = off)
  String out   = "LED";   // "LED", "RELAY", "LED+RELAY"
  bool   bip   = true;
  int    pause = 30;      // pause balise (s)
} cfg;

// ---------- Types (déclarés avant toute fonction : l'IDE Arduino ajoute
//            ses déclarations automatiques juste avant la 1re fonction) ----------
struct Key {
  bool any = false, enter = false, del = false, esc = false;
  String chars;
  bool has(char c) const { return chars.indexOf(c) >= 0; }
};

struct Timing { double unit, letterGap, wordGap; };

// ---------- Table Morse ITU ----------
struct MorseEntry { char c; const char* code; };
static const MorseEntry TABLE[] = {
  {'A', ".-"},   {'B', "-..."}, {'C', "-.-."}, {'D', "-.."},  {'E', "."},
  {'F', "..-."}, {'G', "--."},  {'H', "...."}, {'I', ".."},   {'J', ".---"},
  {'K', "-.-"},  {'L', ".-.."}, {'M', "--"},   {'N', "-."},   {'O', "---"},
  {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."},  {'S', "..."},  {'T', "-"},
  {'U', "..-"},  {'V', "...-"}, {'W', ".--"},  {'X', "-..-"}, {'Y', "-.--"},
  {'Z', "--.."},
  {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"},
  {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."},
  {'.', ".-.-.-"}, {',', "--..--"}, {'?', "..--.."}, {'\'', ".----."},
  {'!', "-.-.--"}, {'/', "-..-."},  {'(', "-.--."},  {')', "-.--.-"},
  {'&', ".-..."},  {':', "---..."}, {';', "-.-.-."}, {'=', "-...-"},
  {'+', ".-.-."},  {'-', "-....-"}, {'_', "..--.-"}, {'"', ".-..-."},
  {'$', "...-..-"}, {'@', ".--.-."},
};

const char* encode(char c) {
  c = toupper((unsigned char)c);
  for (const auto& e : TABLE) if (e.c == c) return e.code;
  return nullptr;
}
char decode(const String& code) {
  for (const auto& e : TABLE) if (code == e.code) return e.c;
  return '*';
}

// =====================================================================
//  Affichage
// =====================================================================
M5Canvas canvas(&M5Cardputer.Display);
const uint16_t C_BLACK = TFT_BLACK, C_WHITE = TFT_WHITE, C_GREY = 0x8C51,
               C_GREEN = 0x07EF, C_YELLOW = 0xFEA0, C_RED = 0xF904, C_SEL = 0x0320;

void text(const String& s, int x, int y, int size, uint16_t color) {
  canvas.setTextSize(size);
  canvas.setTextColor(color);
  canvas.setCursor(x, y);
  canvas.print(s);
}
void header(const String& title) {
  canvas.fillSprite(C_BLACK);
  text(title, 4, 4, 2, C_GREEN);
}
void footer(const String& s) { text(s, 4, 125, 1, C_GREY); }
void show() { canvas.pushSprite(0, 0); }

// découpe en lignes de n caractères, garde les maxLines dernières
std::vector<String> wrap(const String& s, int n, int maxLines) {
  std::vector<String> lines;
  for (int i = 0; i < (int)s.length(); i += n) lines.push_back(s.substring(i, i + n));
  if (lines.empty()) lines.push_back("");
  if ((int)lines.size() > maxLines) lines.erase(lines.begin(), lines.end() - maxLines);
  return lines;
}

// =====================================================================
//  Clavier
// =====================================================================

Key readKey() {
  Key k;
  M5Cardputer.update();
  if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
    auto st = M5Cardputer.Keyboard.keysState();
    k.any = true;
    k.enter = st.enter;
    k.del = st.del;
    for (char c : st.word) {
      if (c == '`') k.esc = true;      // touche ` / Échap
      else k.chars += c;
    }
  }
  return k;
}

Key waitKey() {
  Key k;
  do { k = readKey(); delay(5); } while (!k.any);
  return k;
}

// =====================================================================
//  Sorties
// =====================================================================
bool useLed()   { return cfg.out == "LED" || cfg.out == "LED+RELAY"; }
bool useRelay() { return cfg.out == "RELAY" || cfg.out == "LED+RELAY"; }

void setKey(bool on) {
  digitalWrite(PIN_LED, (on && useLed()) ? HIGH : LOW);
  bool r = on && useRelay();
  digitalWrite(PIN_RELAY, (r == RELAY_ACTIVE_HIGH) ? HIGH : LOW);
  if (USE_RGB) neopixelWrite(PIN_RGB_DATA, on ? 80 : 0, 0, 0);
}
void allOff() {
  setKey(false);
  M5Cardputer.Speaker.stop();
}

bool aborted = false;
void waitMs(double ms) {
  uint32_t end = millis() + (uint32_t)(ms + 0.5);
  while ((int32_t)(end - millis()) > 0) {
    if (readKey().esc) { aborted = true; return; }
    delay(1);
  }
}

// =====================================================================
//  Réglages (même format JSON que le script Bruce)
// =====================================================================
int jsonInt(const String& s, const char* key, int def) {
  String k = String("\"") + key + "\":";
  int i = s.indexOf(k);
  return i < 0 ? def : s.substring(i + k.length()).toInt();
}
bool jsonBool(const String& s, const char* key, bool def) {
  String k = String("\"") + key + "\":";
  int i = s.indexOf(k);
  if (i < 0) return def;
  String rest = s.substring(i + k.length());
  rest.trim();
  return rest.startsWith("true");
}
String jsonStr(const String& s, const char* key, const String& def) {
  String k = String("\"") + key + "\":";
  int i = s.indexOf(k);
  if (i < 0) return def;
  int a = s.indexOf('"', i + k.length());
  int b = (a < 0) ? -1 : s.indexOf('"', a + 1);
  return (a < 0 || b < 0) ? def : s.substring(a + 1, b);
}

// lit une ligne (sans le \n) ; renvoie false en fin de fichier
bool readLine(FsFile& f, String& out) {
  out = "";
  if (!f.available()) return false;
  while (f.available()) {
    int c = f.read();
    if (c < 0 || c == '\n') break;
    if (c != '\r') out += (char)c;
  }
  return true;
}

void loadConfig() {
  if (!sdOk || !sd.exists(CONFIG_FILE)) return;
  FsFile f = sd.open(CONFIG_FILE, O_RDONLY);
  if (!f) return;
  String s, line;
  while (readLine(f, line)) s += line;
  f.close();
  cfg.wpm   = constrain(jsonInt(s, "wpm", cfg.wpm), 3, 40);
  cfg.eff   = constrain(jsonInt(s, "eff", cfg.eff), 1, 40);
  cfg.out   = jsonStr(s, "out", cfg.out);
  cfg.bip   = jsonBool(s, "bip", cfg.bip);
  cfg.pause = constrain(jsonInt(s, "pause", cfg.pause), 1, 3600);
  if (cfg.out == "RELAIS") cfg.out = "RELAY";            // anciens fichiers config.json
  if (cfg.out == "LED+RELAIS") cfg.out = "LED+RELAY";
  if (cfg.out != "LED" && cfg.out != "RELAY" && cfg.out != "LED+RELAY") cfg.out = "LED";
  if (cfg.eff > cfg.wpm) cfg.eff = cfg.wpm;
}

void saveConfig() {
  if (!sdOk) return;
  FsFile f = sd.open(CONFIG_FILE, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return;
  f.printf("{\"wpm\":%d,\"eff\":%d,\"out\":\"%s\",\"bip\":%s,\"pause\":%d}",
           cfg.wpm, cfg.eff, cfg.out.c_str(), cfg.bip ? "true" : "false", cfg.pause);
  f.close();
}

// =====================================================================
//  Timing (PARIS + Farnsworth ARRL)
// =====================================================================

Timing timing() {
  double c = cfg.wpm, s = cfg.eff;
  Timing t{1200.0 / c, 3 * 1200.0 / c, 7 * 1200.0 / c};
  if (s < c) {
    double ta = 1000.0 * (60 * c - 37.2 * s) / (s * c);
    t.letterGap = 3 * ta / 19;
    t.wordGap   = 7 * ta / 19;
  }
  return t;
}
String speedLabel() {
  return (cfg.eff < cfg.wpm) ? String(cfg.wpm) + "/" + cfg.eff + " wpm"
                             : String(cfg.wpm) + " wpm";
}

// =====================================================================
//  Émission
// =====================================================================
void mark(double d) {
  setKey(true);
  if (cfg.bip) M5Cardputer.Speaker.tone(TONE_HZ, (uint32_t)(d + 0.5));
  waitMs(d);
  setKey(false);
  if (aborted) M5Cardputer.Speaker.stop();
}

void sendMessage(String msg, const String& info) {
  Timing t = timing();
  aborted = false;
  msg.toUpperCase();
  for (int i = 0; i < (int)msg.length() && !aborted; i++) {
    char c = msg[i];
    if (c == ' ') { waitMs(t.wordGap - t.letterGap); continue; }
    const char* code = encode(c);
    if (!code) continue;

    header("TX " + speedLabel() + " " + cfg.out);
    text(info, 4, 24, 1, C_GREY);
    auto lines = wrap(msg.substring(0, i + 1), 20, 2);
    for (size_t l = 0; l < lines.size(); l++) text(lines[l], 4, 38 + l * 18, 2, C_WHITE);
    text(String(c) + "  " + code, 4, 82, 3, C_YELLOW);
    int w = 236 * (i + 1) / msg.length();
    canvas.drawRect(2, 110, 236, 8, C_GREY);
    canvas.fillRect(2, 110, w, 8, C_GREEN);
    footer("` = stop");
    show();

    for (const char* p = code; *p && !aborted; ++p) {
      mark(*p == '.' ? t.unit : 3 * t.unit);
      waitMs(t.unit);
    }
    waitMs(t.letterGap - t.unit);   // une unité déjà attendue
  }
  allOff();
}

// =====================================================================
//  Écrans génériques : menu et saisie
// =====================================================================
int menu(const String& title, const std::vector<String>& items, int sel = 0) {
  const int VIS = 6;
  int n = items.size(), top = 0;
  if (sel >= n) sel = 0;
  while (true) {
    if (sel < top) top = sel;
    if (sel >= top + VIS) top = sel - VIS + 1;
    header(title);
    for (int i = 0; i < VIS && top + i < n; i++) {
      int y = 22 + i * 17;
      bool s = (top + i == sel);
      if (s) canvas.fillRect(0, y - 1, 240, 17, C_SEL);
      String label = items[top + i];
      if (label.length() > 19) label = label.substring(0, 18) + "~";
      text(label, 6, y, 2, s ? C_YELLOW : C_WHITE);
    }
    footer(";/. select  Enter=OK  `=back");
    show();
    Key k = waitKey();
    if (k.esc) return -1;
    if (k.enter) return sel;
    if (k.has(';') || k.has(',')) sel = (sel - 1 + n) % n;
    if (k.has('.') || k.has('/')) sel = (sel + 1) % n;
  }
}

// Saisie : champ vide au départ. Entrée = valider, ` = annuler.
String textInput(const String& title, const String& hint, size_t maxLen = 120) {
  String s;
  while (true) {
    header(title);
    text(hint, 4, 24, 1, C_GREY);
    auto lines = wrap(s + "_", 20, 5);
    for (size_t l = 0; l < lines.size(); l++) text(lines[l], 4, 38 + l * 17, 2, C_WHITE);
    footer("Enter=OK  Del=erase  `=cancel");
    show();
    Key k = waitKey();
    if (k.esc) return "";
    if (k.enter) { s.trim(); return s; }
    if (k.del && s.length()) s.remove(s.length() - 1);
    for (size_t i = 0; i < k.chars.length() && s.length() < maxLen; i++) s += k.chars[i];
  }
}

void message(const String& title, const String& body) {
  header(title);
  auto lines = wrap(body, 20, 5);
  for (size_t l = 0; l < lines.size(); l++) text(lines[l], 4, 26 + l * 18, 2, C_WHITE);
  footer("press any key");
  show();
  waitKey();
}

// =====================================================================
//  Messages SD
// =====================================================================
std::vector<String> readMessages() {
  std::vector<String> list;
  if (!sdOk) return list;
  FsFile f = sd.open(MSG_FILE, O_RDONLY);
  if (!f) return list;
  String s;
  while (readLine(f, s)) {
    s.trim();
    if (s.length() && s[0] != '#') list.push_back(s);
  }
  f.close();
  return list;
}

void appendLine(const char* path, const String& line) {
  if (!sdOk) return;
  FsFile f = sd.open(path, O_WRONLY | O_CREAT | O_APPEND);
  if (!f) return;
  f.println(line);
  f.close();
}

// renvoie le message choisi, ou "" si retour
String pickMessage(const String& title) {
  if (!sdOk) { message("Error", "SD card missing or unreadable"); return ""; }
  int sel = 0;
  while (true) {
    auto list = readMessages();
    std::vector<String> items = list;
    items.push_back("+ Add message");
    int r = menu(title, items, sel);
    if (r < 0) return "";
    if (r == (int)list.size()) {
      String m = textInput("New message", "Will be added to messages.txt");
      if (m.length()) { appendLine(MSG_FILE, m); sel = list.size(); }
      continue;
    }
    return list[r];
  }
}

// =====================================================================
//  Menus Envoyer / Messages SD / Balise
// =====================================================================
void menuSend() {
  while (true) {
    String m = textInput("Message", "Enter = send, empty = back");
    if (!m.length()) return;
    sendMessage(m, "");
    if (aborted) return;
  }
}

void menuSdMessages() {
  while (true) {
    String m = pickMessage("SD messages");
    if (!m.length()) return;
    sendMessage(m, "SD message");
  }
}

void menuBeacon() {
  String m = pickMessage("Beacon");
  if (!m.length()) return;
  int n = 0;
  aborted = false;
  while (!aborted) {
    n++;
    sendMessage(m, "Beacon - TX #" + String(n));
    if (aborted) break;
    for (int s = cfg.pause; s > 0 && !aborted; s--) {
      header("BEACON " + speedLabel());
      text(wrap(m, 20, 1)[0], 4, 32, 2, C_WHITE);
      text("Next in: " + String(s) + " s", 4, 66, 2, C_YELLOW);
      text("Sent: " + String(n), 4, 95, 1, C_GREY);
      footer("` = stop beacon");
      show();
      waitMs(1000);
    }
  }
  allOff();
}

// =====================================================================
//  Réception (LDR / photodiode sur G1)
// =====================================================================
double averageAdc(uint32_t ms) {
  uint32_t end = millis() + ms;
  double sum = 0; int n = 0;
  while ((int32_t)(end - millis()) > 0) { sum += analogRead(PIN_SENSOR); n++; delay(5); }
  return n ? sum / n : 0;
}

bool askReady(const String& line) {
  header("Calibration");
  text(line, 4, 40, 2, C_YELLOW);
  footer("Enter = measure   ` = cancel");
  show();
  while (true) {
    Key k = waitKey();
    if (k.esc) return false;
    if (k.enter) break;
  }
  header("Calibration");
  text("Measuring...", 4, 40, 2, C_WHITE);
  show();
  return true;
}

void menuReceive() {
  pinMode(PIN_SENSOR_PWR, OUTPUT);
  digitalWrite(PIN_SENSOR_PWR, HIGH);      // 3,3 V pour la LDR
  pinMode(PIN_SENSOR, INPUT);
  analogReadResolution(12);

  if (!askReady("1/2 Lamp OFF")) { digitalWrite(PIN_SENSOR_PWR, LOW); return; }
  double dark = averageAdc(1000);
  if (!askReady("2/2 Lamp ON")) { digitalWrite(PIN_SENSOR_PWR, LOW); return; }
  double light = averageAdc(1000);
  if (fabs(light - dark) < 100) {
    message("Low contrast", "Off " + String((int)dark) + " / on " +
            String((int)light) + ". Move the sensor closer.");
    digitalWrite(PIN_SENSOR_PWR, LOW);
    return;
  }
  double threshold = (dark + light) / 2;
  bool inverted = light < dark;
  double hyst = fabs(light - dark) * 0.1;

  // départ = réglages d'émission (vitesse + Farnsworth), puis adaptation
  Timing t0 = timing();
  double unit = t0.unit, lgap = t0.letterGap;
  bool state = false, letterDone = true, wordDone = true;
  uint32_t since = millis(), lastDraw = 0, lastKey = 0;
  String symbol, decoded;

  auto isOn = [&](int v) {
    if (!inverted) return state ? v > threshold - hyst : v > threshold + hyst;
    return state ? v < threshold + hyst : v < threshold - hyst;
  };
  auto endLetter = [&]() {
    if (symbol.length()) {
      decoded += decode(symbol);
      symbol = "";
      if (decoded.length() > 200) decoded = decoded.substring(decoded.length() - 200);
    }
  };

  while (true) {
    uint32_t now = millis();
    if (now - lastKey > 20) { lastKey = now; if (readKey().esc) break; }

    int v = analogRead(PIN_SENSOR);
    bool on = isOn(v);
    uint32_t dur = now - since;

    if (on != state) {
      if (dur > 15) {                          // anti-parasite
        if (state) {                           // fin d'impulsion : point ou trait
          if (dur < 2 * unit) { symbol += '.'; unit = 0.8 * unit + 0.2 * dur; }
          else                { symbol += '-'; unit = 0.8 * unit + 0.2 * (dur / 3.0); }
        } else if (dur < 4 * lgap) {           // fin de silence (longues pauses ignorées)
          if (dur < 2 * unit)        unit = 0.8 * unit + 0.2 * dur;
          else if (dur < 1.6 * lgap) lgap = 0.7 * lgap + 0.3 * dur;
          else                       lgap = 0.7 * lgap + 0.3 * (dur * 3.0 / 7.0);
        }
        unit = constrain(unit, 20.0, 600.0);
        if (lgap < 2.5 * unit) lgap = 2.5 * unit;
        state = on;
        since = now;
        letterDone = false; wordDone = false;
        if (USE_RGB) neopixelWrite(PIN_RGB_DATA, 0, state ? 80 : 0, 0);
      }
    } else if (!state) {
      if (!letterDone && dur > 2 * unit) { endLetter(); letterDone = true; }
      if (!wordDone && dur > 1.6 * lgap) {
        if (decoded.length() && !decoded.endsWith(" ")) decoded += ' ';
        wordDone = true;
      }
    }

    if (now - lastDraw > 150) {
      lastDraw = now;
      header("RX ~" + String((int)(1200 / unit + 0.5)) + " wpm");
      auto lines = wrap(decoded, 20, 4);
      for (size_t l = 0; l < lines.size(); l++) text(lines[l], 4, 24 + l * 18, 2, C_WHITE);
      text(symbol, 4, 100, 2, C_YELLOW);
      canvas.fillRect(205, 100, 30, 16, state ? C_RED : C_GREY);
      footer("ADC " + String(v) + " thr " + String((int)threshold) + "  `=quit");
      show();
    }
    delay(1);
  }
  digitalWrite(PIN_SENSOR_PWR, LOW);
  if (USE_RGB) neopixelWrite(PIN_RGB_DATA, 0, 0, 0);
  decoded.trim();
  if (decoded.length()) {
    int r = menu("RX: " + decoded.substring(0, 14), {"Save to SD", "Discard"});
    if (r == 0) appendLine(RX_FILE, decoded);
  }
}

// =====================================================================
//  Réglages
// =====================================================================
int pickNumber(const String& title, const std::vector<int>& values, int current) {
  std::vector<String> items;
  int sel = 0;
  for (size_t i = 0; i < values.size(); i++) {
    items.push_back(values[i] == 0 ? String("off") : String(values[i]));
    if (values[i] == current) sel = i;
  }
  int r = menu(title, items, sel);
  return r < 0 ? current : values[r];
}

void menuSettings() {
  const std::vector<int> speeds = {5, 6, 8, 10, 12, 15, 18, 20, 25, 30};
  int sel = 0;
  while (true) {
    std::vector<String> items = {
      "Char speed: " + String(cfg.wpm),
      "Farnsworth: " + (cfg.eff < cfg.wpm ? String(cfg.eff) : String("off")),
      "Output: " + cfg.out,
      String("Beep: ") + (cfg.bip ? "on" : "off"),
      "Beacon gap: " + String(cfg.pause) + "s",
      "Test VVV",
      "Test beep",
      "SD: " + sdInfo,
      "Retry SD card",
    };
    sel = menu("Settings", items, sel);
    if (sel < 0) { saveConfig(); return; }
    switch (sel) {
      case 0:
        cfg.wpm = pickNumber("Char speed (wpm)", speeds, cfg.wpm);
        if (cfg.eff > cfg.wpm) cfg.eff = cfg.wpm;
        break;
      case 1: {
        int e = pickNumber("Farnsworth (wpm)", {0, 3, 4, 5, 6, 8, 10, 12, 15},
                           cfg.eff >= cfg.wpm ? 0 : cfg.eff);
        cfg.eff = (e == 0 || e >= cfg.wpm) ? cfg.wpm : e;
        break;
      }
      case 2:
        cfg.out = cfg.out == "LED" ? "RELAY" : (cfg.out == "RELAY" ? "LED+RELAY" : "LED");
        allOff();
        break;
      case 3: cfg.bip = !cfg.bip; break;
      case 4: cfg.pause = pickNumber("Beacon gap (s)", {5, 10, 15, 30, 60, 120, 300, 600}, cfg.pause); break;
      case 5: sendMessage("VVV", "Test"); break;
      case 6: M5Cardputer.Speaker.tone(TONE_HZ, 500); delay(600); break;
      case 7: message("SD card", sdInfo); break;
      case 8:
        header("SD card");
        text("Mounting...", 4, 40, 2, C_WHITE);
        show();
        sdOk = false;
        initSd();
        if (sdOk) loadConfig();
        message("SD card", sdInfo);
        break;
    }
  }
}

// =====================================================================
//  Démarrage
// =====================================================================

// Remet une broche à zéro : enlève un éventuel "hold" et la détache de tout périphérique
void freePin(int pin) {
  gpio_hold_dis((gpio_num_t)pin);
  gpio_reset_pin((gpio_num_t)pin);
}

// Test bas niveau, sans périphérique SPI : envoie CMD0 "à la main" et lit la réponse.
// 0x01 = la carte répond (câblage/alimentation OK), 0xFF = aucune réponse.
uint8_t bbXfer(uint8_t out) {
  uint8_t in = 0;
  for (int i = 7; i >= 0; i--) {
    digitalWrite(SD_MOSI, (out >> i) & 1);
    delayMicroseconds(4);
    digitalWrite(SD_SCK, HIGH);
    delayMicroseconds(4);
    in = (in << 1) | (digitalRead(SD_MISO) & 1);
    digitalWrite(SD_SCK, LOW);
  }
  return in;
}
String probeCmd0() {
  pinMode(SD_SCK, OUTPUT);  digitalWrite(SD_SCK, LOW);
  pinMode(SD_MOSI, OUTPUT); digitalWrite(SD_MOSI, HIGH);
  pinMode(SD_MISO, INPUT_PULLUP);
  pinMode(SD_CS, OUTPUT);   digitalWrite(SD_CS, HIGH);
  for (int i = 0; i < 10; i++) bbXfer(0xFF);      // >74 coups d'horloge, CS haut
  digitalWrite(SD_CS, LOW);
  bbXfer(0xFF);
  const uint8_t cmd0[] = {0x40, 0, 0, 0, 0, 0x95};
  for (uint8_t c : cmd0) bbXfer(c);
  uint8_t r = 0xFF;
  for (int i = 0; i < 16 && r == 0xFF; i++) r = bbXfer(0xFF);
  digitalWrite(SD_CS, HIGH);
  bbXfer(0xFF);
  char buf[8];
  snprintf(buf, sizeof(buf), "%02X", r);
  return String(buf);
}

// (Re)démarre le bus SPI de la SD, toujours avec les broches du Cardputer
void startSdBus() {
  sdSpi.end();
  // Libérer les broches de la SD et mettre G5 (CS du bus EXT, partagé avec la SD) à l'état haut
  const int pins[] = {SD_SCK, SD_MISO, SD_MOSI, SD_CS, 5};
  for (int p : pins) freePin(p);
  pinMode(5, OUTPUT);      digitalWrite(5, HIGH);
  pinMode(SD_CS, OUTPUT);  digitalWrite(SD_CS, HIGH);
  delay(10);
  sdSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  delay(20);
}

// ---------- Montage du volume : MBR, sans partition, ou GPT (cartes formatées sur Mac) ----------
uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
bool tryVol(uint8_t part, uint32_t start) { return sd.FsVolume::begin(sd.card(), true, part, start); }

bool mountVolume(String& how) {
  if (tryVol(1, 0)) { how = "MBR"; return true; }
  static uint8_t buf[512];
  if (!sd.card()->readSector(0, buf)) { how = "sector 0 unreadable"; return false; }
  bool sig = buf[510] == 0x55 && buf[511] == 0xAA;
  uint8_t types[4];
  bool gpt = false;
  for (int i = 0; i < 4; i++) { types[i] = buf[446 + 16 * i + 4]; if (types[i] == 0xEE) gpt = true; }
  for (int p = 2; p <= 4; p++)
    if (types[p - 1] && types[p - 1] != 0xEE && tryVol(p, 0)) { how = "MBR p" + String(p); return true; }
  if (tryVol(0, 0)) { how = "no partition table"; return true; }

  if (gpt) {
    if (!sd.card()->readSector(1, buf) || memcmp(buf, "EFI PART", 8) != 0) { how = "GPT: no header"; return false; }
    uint32_t entLba = le32(buf + 72);           // LBA des entrées (partie basse, < 2 To)
    uint32_t n      = le32(buf + 80);
    uint32_t esz    = le32(buf + 84);
    if (esz < 128 || esz > 512 || n == 0) { how = "GPT: bad entries"; return false; }
    static const uint8_t EFI_GUID[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                                         0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
    uint32_t perSec = 512 / esz, efiStart = 0, found = 0;
    for (uint32_t i = 0; i < n && i < 128; i++) {
      if (i % perSec == 0 && !sd.card()->readSector(entLba + i / perSec, buf)) break;
      const uint8_t* e = buf + (i % perSec) * esz;
      bool empty = true;
      for (int k = 0; k < 16; k++) if (e[k]) { empty = false; break; }
      if (empty) continue;
      found++;
      uint32_t first = le32(e + 32);
      if (memcmp(e, EFI_GUID, 16) == 0) { efiStart = first; continue; }   // partition EFI de macOS
      if (tryVol(0, first)) { how = "GPT p" + String(i + 1); return true; }
      if (!sd.card()->readSector(entLba + i / perSec, buf)) break;         // tryVol a utilisé le buffer ?
    }
    if (efiStart && tryVol(0, efiStart)) { how = "GPT EFI"; return true; }
    how = "GPT: " + String(found) + " partition(s), no FAT/exFAT";
    return false;
  }
  char d[48];
  snprintf(d, sizeof(d), "MBR %s, types %02X %02X %02X %02X", sig ? "ok" : "missing",
           types[0], types[1], types[2], types[3]);
  how = d;
  return false;
}

bool mountSd() {
  // USER_SPI_BEGIN : SdFat ne doit JAMAIS démarrer/arrêter le bus lui-même,
  // sinon il le relance sur les broches SPI par défaut de l'ESP32 (10-13),
  // qui ne sont pas celles du Cardputer. On n'appelle donc pas sd.end().
  const uint32_t freqs[] = {4000000, 1000000};
  bool cardOk = false;
  String volDiag;
  for (uint32_t f : freqs) {
    startSdBus();
    SdSpiConfig conf(SD_CS, SHARED_SPI | USER_SPI_BEGIN, f, &sdSpi);
    String how;
    if (sd.cardBegin(conf) && mountVolume(how)) {
      uint64_t mb = (uint64_t)sd.card()->sectorCount() / 2048ULL;   // secteurs de 512 o
      uint8_t t = sd.fatType();
      String fs = (t == FAT_TYPE_EXFAT) ? "exFAT" : ("FAT" + String(t));
      sdInfo = "OK " + fs + " " + String((uint32_t)(mb / 1024)) + "." +
               String((uint32_t)((mb % 1024) * 10 / 1024)) + " GB " + how;
      return true;
    }
    if (sd.card() && sd.card()->errorCode() == 0) { cardOk = true; volDiag = how; }   // carte OK, volume illisible
    delay(50);
  }
  if (cardOk) {
    sdInfo = "failed, card OK: " + volDiag;
    startSdBus();
    return false;
  }
  // Échec : diagnostic bas niveau, puis bus remis en état
  sdSpi.end();
  const int pins[] = {SD_SCK, SD_MISO, SD_MOSI, SD_CS, 5};
  for (int p : pins) freePin(p);
  pinMode(5, OUTPUT); digitalWrite(5, HIGH);
  String r = probeCmd0();
  if (r == "01")      sdInfo = "failed, card answers (CMD0=01)";
  else if (r == "FF") sdInfo = "failed, no answer (CMD0=FF)";
  else                sdInfo = "failed, CMD0=" + r;
  startSdBus();
  return false;
}

void initSd() {
  if (!sdOk) sdOk = mountSd();
  if (!sdOk) return;
  if (!sd.exists(DIR_MORSE)) sd.mkdir(DIR_MORSE);
  if (!sd.exists(MSG_FILE)) {
    FsFile f = sd.open(MSG_FILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (f) {
      f.print("# One message per line. Lines starting with # are ignored.\n"
              "SOS\nCQ CQ CQ DE F4XXX K\nVVV DE F4XXX BEACON\nPARIS PARIS PARIS\n");
      f.close();
    }
  }
}

void setup() {
  // sorties au repos AVANT de les passer en OUTPUT (évite un clac du relais)
  digitalWrite(PIN_LED, LOW);
  digitalWrite(PIN_RELAY, RELAY_ACTIVE_HIGH ? LOW : HIGH);
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_RELAY, OUTPUT);

  auto m5cfg = M5.config();
  M5Cardputer.begin(m5cfg, true);          // true = clavier
  // Orientation : réglée automatiquement par M5Cardputer selon le modèle.
  // Si l'écran est mal orienté, décommentez et essayez 0, 1, 2 ou 3 :
  // M5Cardputer.Display.setRotation(1);
  M5Cardputer.Speaker.setVolume(160);
  canvas.createSprite(240, 135);
  canvas.setTextWrap(false);

  // Carte SD montée APRÈS l'init M5 : la détection de la carte par M5GFX
  // sonde aussi ce bus SPI et ne doit pas le trouver occupé.
  header("MORSE");
  text("Reading SD card...", 4, 40, 2, C_WHITE);
  show();
  initSd();
  loadConfig();
  allOff();
}

void loop() {
  static int sel = 0;
  std::vector<String> items = {
    "Send", "SD messages", "Beacon", "Receive (G1)",
    "Settings " + speedLabel(),
  };
  String title = sdOk ? "MORSE" : "MORSE (no SD)";
  int r = menu(title, items, sel);
  if (r < 0) return;
  sel = r;
  switch (r) {
    case 0: menuSend(); break;
    case 1: menuSdMessages(); break;
    case 2: menuBeacon(); break;
    case 3: menuReceive(); break;
    case 4: menuSettings(); break;
  }
  allOff();
}
