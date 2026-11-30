// =====================================================================
//  Morse TX/RX v3.0 pour Bruce (interpréteur JavaScript) - Cardputer ADV
//  Interface en anglais. Mêmes fonctions/fichiers SD que le firmware MorseTX.ino v3.0
//  Copier morse.js sur la SD + le dossier /morse (messages.txt).
//  Bruce : Others > JS Interpreter > morse.js
//
//  Menu : Envoyer / Messages SD / Balise / Recevoir / Réglages / Quitter
//  Échap (touche `) interrompt un envoi, une balise ou la réception.
// =====================================================================

var gpio = require("gpio");
var dialog = require("dialog");
var display = require("display");
var keyboard = require("keyboard");
var storage = require("storage");
var audio = null;
try { audio = require("audio"); } catch (e) { audio = null; }

// ---------- Brochage ----------
var PIN_LED        = 2;  // Grove fil JAUNE (G2)  -> LED + résistance
var PIN_RELAY      = 3;  // EXT 14P broche 1 (G3) -> module relais
var PIN_SENSOR     = 1;  // Grove fil BLANC (G1)  -> LDR / photodiode (ADC)
var PIN_SENSOR_PWR = 4;  // EXT 14P broche 3 (G4) -> alimente la LDR en 3,3 V
var RELAY_ACTIVE_HIGH = true;
var TONE_HZ = 700;

// ---------- Réglages (sauvegardés dans /morse/config.json) ----------
var DIR = "/morse";
var CONFIG_FILE = DIR + "/config.json";
var MSG_FILE = DIR + "/messages.txt";

var cfg = {
  wpm: 15,        // vitesse des lettres
  eff: 8,         // vitesse effective (Farnsworth). eff >= wpm = Morse normal
  out: "LED",     // "LED", "RELAY", "LED+RELAY"
  bip: true,
  pause: 30       // pause entre répétitions de la balise (s)
};

function loadConfig() {
  try {
    var c = JSON.parse(storage.read({ fs: "sd", path: CONFIG_FILE }));
    for (var k in c) if (cfg.hasOwnProperty(k)) cfg[k] = c[k];
  } catch (e) { /* pas encore de fichier */ }
  // anciens fichiers config.json (interface en français)
  if (cfg.out === "RELAIS") cfg.out = "RELAY";
  if (cfg.out === "LED+RELAIS") cfg.out = "LED+RELAY";
  if (cfg.out !== "LED" && cfg.out !== "RELAY" && cfg.out !== "LED+RELAY") cfg.out = "LED";
}
function saveConfig() {
  try { storage.write({ fs: "sd", path: CONFIG_FILE }, JSON.stringify(cfg)); } catch (e) {}
}

// ---------- Table Morse ITU ----------
var MORSE = {
  "A": ".-", "B": "-...", "C": "-.-.", "D": "-..", "E": ".", "F": "..-.",
  "G": "--.", "H": "....", "I": "..", "J": ".---", "K": "-.-", "L": ".-..",
  "M": "--", "N": "-.", "O": "---", "P": ".--.", "Q": "--.-", "R": ".-.",
  "S": "...", "T": "-", "U": "..-", "V": "...-", "W": ".--", "X": "-..-",
  "Y": "-.--", "Z": "--..",
  "0": "-----", "1": ".----", "2": "..---", "3": "...--", "4": "....-",
  "5": ".....", "6": "-....", "7": "--...", "8": "---..", "9": "----.",
  ".": ".-.-.-", ",": "--..--", "?": "..--..", "'": ".----.", "!": "-.-.--",
  "/": "-..-.", "(": "-.--.", ")": "-.--.-", "&": ".-...", ":": "---...",
  ";": "-.-.-.", "=": "-...-", "+": ".-.-.", "-": "-....-", "_": "..--.-",
  "\"": ".-..-.", "$": "...-..-", "@": ".--.-."
};
var DECODE = {};
for (var ch in MORSE) DECODE[MORSE[ch]] = ch;

// ---------- Affichage ----------
var BLACK = display.color(0, 0, 0);
var WHITE = display.color(255, 255, 255);
var GREEN = display.color(0, 255, 120);
var YELLOW = display.color(255, 210, 0);
var GREY = display.color(140, 140, 140);
var RED = display.color(255, 40, 40);

function text(s, x, y, size, color) {
  display.setTextSize(size);
  display.setTextColor(color);
  display.drawString(s, x, y);
}

function header(title) {
  display.fill(BLACK);
  text(title, 4, 4, 2, GREEN);
}

function footer(s) {
  text(s, 4, 124, 1, GREY);
}

// coupe une chaîne en lignes de n caractères, garde les dernières
function wrap(s, n, maxLines) {
  var lines = [];
  for (var i = 0; i < s.length; i += n) lines.push(s.substring(i, i + n));
  if (lines.length === 0) lines.push("");
  return lines.slice(-maxLines);
}

// ---------- Sorties ----------
function useLed()   { return cfg.out === "LED" || cfg.out === "LED+RELAY"; }
function useRelay() { return cfg.out === "RELAY" || cfg.out === "LED+RELAY"; }
function relayLevel(on) { return (on === RELAY_ACTIVE_HIGH) ? HIGH : LOW; }

function setKey(on) {
  gpio.digitalWrite(PIN_LED, (on && useLed()) ? HIGH : LOW);
  gpio.digitalWrite(PIN_RELAY, relayLevel(on && useRelay()));
}

// Signal allumé pendant d ms. Avec le bip, audio.tone() BLOQUANT sert de minuterie :
// dans Bruce, tone(f, d, true) ne joue PAS le son s'il devait bloquer.
function mark(d) {
  d = Math.round(d);
  setKey(true);
  if (cfg.bip && audio) {
    var t = now();
    try { audio.tone(TONE_HZ, d); } catch (e) {}
    var left = d - (now() - t);
    if (left > 0) waitMs(left);        // au cas où tone() rendrait la main plus tôt
    if (keyboard.getEscPress()) aborted = true;
  } else {
    waitMs(d);
  }
  setKey(false);
}
function allOff() {
  gpio.digitalWrite(PIN_LED, LOW);
  gpio.digitalWrite(PIN_RELAY, relayLevel(false));
}

var aborted = false;
function waitMs(ms) {
  var end = now() + Math.round(ms);
  while (now() < end) {
    if (keyboard.getEscPress()) { aborted = true; return; }
    delay(5);
  }
}

// ---------- Timing (PARIS + Farnsworth) ----------
function timing() {
  var c = cfg.wpm, s = cfg.eff;
  var t = { unit: 1200 / c, letterGap: 3 * 1200 / c, wordGap: 7 * 1200 / c };
  if (s < c) {
    // Formule ARRL : les signes restent à c wpm, seuls les espaces s'allongent
    var ta = 1000 * (60 * c - 37.2 * s) / (s * c);   // ms de "retard" pour 1 mot
    t.letterGap = 3 * ta / 19;
    t.wordGap   = 7 * ta / 19;
  }
  return t;
}

function speedLabel() {
  return (cfg.eff < cfg.wpm) ? (cfg.wpm + "/" + cfg.eff + " wpm") : (cfg.wpm + " wpm");
}

// ---------- Émission ----------
function sendMessage(msg, info) {
  var t = timing();
  aborted = false;
  msg = msg.toUpperCase();
  for (var i = 0; i < msg.length && !aborted; i++) {
    var c = msg.charAt(i);
    if (c === " ") { waitMs(t.wordGap - t.letterGap); continue; }
    var code = MORSE[c];
    if (!code) continue;

    header("TX " + speedLabel() + " " + cfg.out);
    text(info || "", 4, 26, 1, GREY);
    var lines = wrap(msg.substring(0, i + 1), 20, 2);
    for (var l = 0; l < lines.length; l++) text(lines[l], 4, 40 + l * 18, 2, WHITE);
    text(c + "  " + code, 4, 84, 3, YELLOW);
    footer("Esc = stop");

    for (var j = 0; j < code.length && !aborted; j++) {
      var d = (code.charAt(j) === ".") ? t.unit : 3 * t.unit;
      mark(d);
      waitMs(t.unit);
    }
    waitMs(t.letterGap - t.unit);   // une unité déjà attendue
  }
  allOff();
}

// Affiche la consigne 2 s, puis ouvre une saisie VIDE.
// (Selon la version de Bruce, le 1er argument de prompt() sert de texte initial :
//  on ne lui passe donc que des chaînes vides.)
function askText(title, hint) {
  header(title);
  text(hint, 4, 50, 1, WHITE);
  text("Input in 2 s...", 4, 80, 2, YELLOW);
  delay(2000);
  return dialog.prompt("", 120, "");
}

function menuSend() {
  while (true) {
    var msg = askText("Type your message", "Enter = send, empty = back");
    if (!msg) return;
    sendMessage(msg, "");
    if (aborted) return;
  }
}

// ---------- Messages SD ----------
function readMessages() {
  var list = [];
  try {
    var raw = storage.read({ fs: "sd", path: MSG_FILE });
    var lines = raw.split("\n");
    for (var i = 0; i < lines.length; i++) {
      var s = lines[i].replace("\r", "").trim();
      if (s.length > 0 && s.charAt(0) !== "#") list.push(s);
    }
  } catch (e) {}
  return list;
}

function addMessage() {
  var msg = askText("New SD message", "Enter = save, empty = cancel");
  if (!msg) return;
  storage.write({ fs: "sd", path: MSG_FILE }, msg + "\n", "append");
}

// renvoie le message choisi, ou "" si retour
function pickMessage(title) {
  while (true) {
    var list = readMessages();
    var opts = [];
    for (var i = 0; i < list.length; i++) {
      var label = list[i].length > 22 ? list[i].substring(0, 21) + "~" : list[i];
      opts.push([label, "m" + i]);
    }
    opts.push(["+ Add message", "add"]);
    opts.push(["< Back", "back"]);
    var r = dialog.choice(opts);
    if (!r || r === "back") return "";
    if (r === "add") { addMessage(); continue; }
    return list[parseInt(r.substring(1), 10)];
  }
}

function menuSdMessages() {
  while (true) {
    var msg = pickMessage("SD messages");
    if (!msg) return;
    sendMessage(msg, "SD message");
  }
}

// ---------- Balise (boucle) ----------
function menuBeacon() {
  var msg = pickMessage("Beacon");
  if (!msg) return;
  var n = 0;
  aborted = false;
  while (!aborted) {
    n++;
    sendMessage(msg, "Beacon - TX #" + n);
    if (aborted) break;
    // pause avec compte à rebours
    for (var s = cfg.pause; s > 0 && !aborted; s--) {
      header("BEACON " + speedLabel());
      text(wrap(msg, 20, 1)[0], 4, 34, 2, WHITE);
      text("Next in: " + s + " s", 4, 70, 2, YELLOW);
      text("Sent: " + n, 4, 95, 1, GREY);
      footer("Esc = stop beacon");
      waitMs(1000);
    }
  }
  allOff();
}

// ---------- Réception (LDR / photodiode sur G1) ----------
function averageAdc(ms) {
  var sum = 0, n = 0, end = now() + ms;
  while (now() < end) { sum += gpio.analogRead(PIN_SENSOR); n++; delay(5); }
  return n ? sum / n : 0;
}

function calibrate() {
  dialog.message("Calibration 1/2: lamp OFF, then press a key", true);
  var dark = averageAdc(1000);
  dialog.message("Calibration 2/2: lamp ON, then press a key", true);
  var light = averageAdc(1000);
  if (Math.abs(light - dark) < 100) {
    dialog.message("Contrast too low (" + Math.round(dark) + " / " +
                   Math.round(light) + "). Move the sensor closer.", true);
    return null;
  }
  return { dark: dark, light: light, threshold: (dark + light) / 2, inverted: light < dark };
}

function menuReceive() {
  gpio.pinMode(PIN_SENSOR_PWR, OUTPUT);
  gpio.digitalWrite(PIN_SENSOR_PWR, HIGH);   // 3,3 V pour la LDR
  gpio.pinMode(PIN_SENSOR, INPUT);

  var cal = calibrate();
  if (!cal) return;

  var hyst = Math.abs(cal.light - cal.dark) * 0.1;  // hystérésis 10 %
  // point de départ = réglages d'émission (vitesse + Farnsworth), puis adaptation
  var t0 = timing();
  var unit = t0.unit;            // durée d'un point estimée
  var lgap = t0.letterGap;       // espace entre lettres estimé
  var state = false;             // lumière allumée ?
  var since = now();
  var symbol = "";               // points/traits de la lettre en cours
  var decoded = "";
  var letterDone = true, wordDone = true;
  var lastDraw = 0;

  function isOn(v) {
    if (!cal.inverted) return state ? v > cal.threshold - hyst : v > cal.threshold + hyst;
    return state ? v < cal.threshold + hyst : v < cal.threshold - hyst;
  }

  function endLetter() {
    if (symbol.length) {
      decoded += DECODE[symbol] || "*";
      symbol = "";
      if (decoded.length > 200) decoded = decoded.substring(decoded.length - 200);
    }
  }

  function draw(v) {
    header("RX ~" + Math.round(1200 / unit) + " wpm");
    var lines = wrap(decoded, 20, 4);
    for (var l = 0; l < lines.length; l++) text(lines[l], 4, 26 + l * 18, 2, WHITE);
    text(symbol, 4, 100, 2, YELLOW);
    display.drawFillRect(200, 100, 30, 16, state ? RED : GREY);
    footer("ADC " + v + "  thr " + Math.round(cal.threshold) + "  Esc=quit");
  }

  while (true) {
    if (keyboard.getEscPress()) break;
    var v = gpio.analogRead(PIN_SENSOR);
    var on = isOn(v);
    var t = now();
    var dur = t - since;

    if (on !== state) {
      if (dur > 15) {                      // anti-parasite
        if (state) {
          // fin d'une impulsion : point (1 u) ou trait (3 u) ?
          if (dur < 2 * unit) { symbol += "."; unit = 0.8 * unit + 0.2 * dur; }
          else                { symbol += "-"; unit = 0.8 * unit + 0.2 * (dur / 3); }
        } else if (dur < 4 * lgap) {
          // fin d'un silence : entre signes (1 u), entre lettres ou entre mots
          // (les longs silences = pause de l'émetteur, ignorés)
          if (dur < 2 * unit)          unit = 0.8 * unit + 0.2 * dur;
          else if (dur < 1.6 * lgap)   lgap = 0.7 * lgap + 0.3 * dur;
          else                         lgap = 0.7 * lgap + 0.3 * (dur * 3 / 7);
        }
        if (unit < 20) unit = 20;
        if (unit > 600) unit = 600;
        if (lgap < 2.5 * unit) lgap = 2.5 * unit;
        state = on;
        since = t;
        letterDone = false; wordDone = false;
      }
    } else if (!state) {
      // silence : fin de lettre (> 2 u) puis fin de mot (> 1,6 x espace lettre)
      if (!letterDone && dur > 2 * unit) { endLetter(); letterDone = true; }
      if (!wordDone && dur > 1.6 * lgap) {
        if (decoded.length && decoded.charAt(decoded.length - 1) !== " ") decoded += " ";
        wordDone = true;
      }
    }

    if (t - lastDraw > 150) { draw(v); lastDraw = t; }
    delay(2);
  }
  gpio.digitalWrite(PIN_SENSOR_PWR, LOW);
  if (decoded.length) {
    var r = dialog.message("Received: " + decoded, { left: "Discard", center: "", right: "Save to SD" });
    if (r === "right") {
      storage.write({ fs: "sd", path: DIR + "/recu.txt" }, decoded.trim() + "\n", "append");
    }
  }
}

// ---------- Réglages ----------
function pickNumber(values, current) {
  var opts = [];
  for (var i = 0; i < values.length; i++) {
    opts.push([(values[i] === current ? "> " : "  ") + values[i], String(values[i])]);
  }
  var r = dialog.choice(opts);
  return r ? parseInt(r, 10) : current;
}

function menuSettings() {
  var speeds = [5, 6, 8, 10, 12, 15, 18, 20, 25, 30];
  while (true) {
    var r = dialog.choice([
      ["Char speed: " + cfg.wpm + " wpm", "wpm"],
      ["Farnsworth: " + (cfg.eff < cfg.wpm ? cfg.eff + " wpm" : "off"), "eff"],
      ["Output: " + cfg.out, "out"],
      ["Beep: " + (cfg.bip ? "on" : "off"), "bip"],
      ["Beacon gap: " + cfg.pause + " s", "pause"],
      ["Test output (VVV)", "test"],
      ["Test beep", "beep"],
      ["< Back", "back"]
    ]);
    if (!r || r === "back") { saveConfig(); return; }
    if (r === "wpm") cfg.wpm = pickNumber(speeds, cfg.wpm);
    if (r === "eff") {
      var effs = [0, 3, 4, 5, 6, 8, 10, 12, 15];
      var effVal = pickNumber(effs, cfg.eff >= cfg.wpm ? 0 : cfg.eff);
      cfg.eff = (effVal === 0 || effVal >= cfg.wpm) ? cfg.wpm : effVal;   // 0 = désactivé
    }
    if (r === "out") {
      cfg.out = cfg.out === "LED" ? "RELAY" : (cfg.out === "RELAY" ? "LED+RELAY" : "LED");
      allOff();
    }
    if (r === "bip") cfg.bip = !cfg.bip;
    if (r === "pause") cfg.pause = pickNumber([5, 10, 15, 30, 60, 120, 300, 600], cfg.pause);
    if (r === "test") sendMessage("VVV", "Test");
    if (r === "beep") {
      if (!audio) dialog.message("No audio module in this Bruce build", true);
      else { try { audio.tone(TONE_HZ, 500); } catch (errAudio) { dialog.message("Audio error: " + errAudio, true); } }
    }
  }
}

// ---------- Programme principal ----------
gpio.pinMode(PIN_LED, OUTPUT);
gpio.pinMode(PIN_RELAY, OUTPUT);
allOff();
loadConfig();
if (cfg.eff > cfg.wpm) cfg.eff = cfg.wpm;

while (true) {
  var choice = dialog.choice([
    ["Send a message", "send"],
    ["SD messages", "sd"],
    ["Beacon (loop)", "beacon"],
    ["Receive (G1 sensor)", "rx"],
    ["Settings  [" + speedLabel() + "]", "set"],
    ["Quit", "quit"]
  ]);
  if (!choice || choice === "quit") break;
  if (choice === "send") menuSend();
  if (choice === "sd") menuSdMessages();
  if (choice === "beacon") menuBeacon();
  if (choice === "rx") menuReceive();
  if (choice === "set") menuSettings();
  allOff();
}
allOff();
saveConfig();
