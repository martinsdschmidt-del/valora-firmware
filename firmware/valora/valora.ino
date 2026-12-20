// ============================================================
//  VALORA – Smart Scent Mixer · Prototyp v0.1
//  4 Kanäle Kaltvernebelung (Venturi), zeitbasierte Mischdosierung,
//  Web-App (http://valora.local), Home Assistant via MQTT-Discovery.
//
//  Bibliotheken (Arduino Bibliotheksverwalter):
//    - Adafruit NeoPixel   (Adafruit)
//    - PubSubClient        (Nick O'Leary)
//  Board-Einstellungen: ESP32S3 Dev Module, USB CDC On Boot: Enabled,
//    Flash Size passend, Partition Scheme: "Default 4MB with spiffs" o. größer.
// ============================================================
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <ArduinoOTA.h>
#include <time.h>
#include <Adafruit_NeoPixel.h>
#include <PubSubClient.h>
#include <Update.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <WiFiClientSecure.h>
#include "config.h"
#include <atomic>
#include "light_signals.h"
#include <SPI.h>
#include <MFRC522.h>   // NFC-Leser RC522
#include "app_html.h"

// ---------------------------------------------------------------- Zustand
struct Channel {
  String name;
  uint32_t color;     // 0xRRGGBB für App/LED
  float capMl;        // Flascheninhalt (ml)
  float flowMlH;      // Verbrauch bei Dauerbetrieb Pumpe (ml/h) – kalibrierbar
  float strength;     // Duftstärke-Faktor (1.0 = normal, 2.0 = doppelt so stark)
  float usedMl;       // verbraucht seit "Nachgefüllt"
  float mix;          // Anteil 0..100
  String scent;       // Duft-ID im Platz (z. B. "citrus"), "" = leer – manuell oder per Erkennung gesetzt
};
Channel ch[4];
bool chMissing[4] = {false, false, false, false};   // NFC: keine Flasche / unbekannter Aufkleber -> nicht dosieren

bool     power = false;
int      intensity = 50;       // 0..100
int      cycleSec = 30;        // Dosierzyklus
int      maxDutyPct = 20;      // max. Pumpen-Einschaltdauer bei 100 % Intensität
bool     quiet = false;
int      fanSpeed = 55;        // %
bool     ledOn = true;
int      ledBri = 40;          // %
int      ledFx = 0;            // 0 statisch, 1 atmen, 2 farbwechsel, 3 regenbogen, 4 umlauf, 5 funkeln, 6 duftfluss
int      ledSpd = 50;          // Tempo 1..100
uint32_t ledColor2 = 0x4FA3D9;   // Zweitfarbe (Umlauf-Hintergrund, Scanner, Zwei Farben)
bool     ledDir = false;         // true = gegen den Uhrzeigersinn
constexpr int FX_SLOTS = 16;
int ledPos[4] = {18, 24, 30, 36};
LedGroup ledGroups[4], ledPreview;
SlotLight slotLight;
int litSlot = -1;
int      ledStart = 0;           // Startpunkt (LED-Nummer, an der Effekte beginnen)
bool     ledFade = true;         // sanfte Übergänge
int      ledN = LED_COUNT;     // tatsächliche Zahl der Halo-LEDs (in der App einstellbar)
uint32_t ledColor = 0xFFB070;
bool     ledAuto = true;       // Farbe folgt Duftmischung
bool     logoOn = true;        // beleuchteter Schriftzug
bool     statusLed = false;
String   otaPw = OTA_PASSWORD;      // Update-Passwort (in der App änderbar)
// Cloud-Update (GitHub Releases)
String   updLatest = "", updNotes = "", updState = "idle";
uint32_t updLastCheck = 0; bool updCheckReq = false, updInstallReq = false;
bool verNewer(const String &a, const String &b);    // kleine RGB-LED auf dem ESP-Board (aus = dunkel)
int      logoBri = 50;         // %
int      touchTh = 6;          // % Änderung zum Auslösen
String   devName = "Valora", room = "Wohnzimmer", hostName = DEFAULT_HOST;
String   scenesStr, schedStr;
int      activeScene = -1;
uint32_t timerOffAt = 0;       // millis, 0 = aus
uint32_t boostUntil = 0; int boostSaved = -1;

String wifiSsid, wifiPass;
String wifiSsid2, wifiPass2;            // zweites WLAN, z. B. iPhone-Hotspot
int    wifiUsed = 0;                   // 1 oder 2: welches WLAN gerade verbunden ist
uint32_t wifiLostAt = 0, apScanAt = 0;
bool   mqttEn = false; String mqttHost, mqttUser, mqttPass; int mqttPort = 1883;

// Dosier-Statemachine
enum DoseState { D_IDLE, D_NEXT, D_PULSE, D_GAP };
DoseState dState = D_IDLE;
float acc[4] = {0, 0, 0, 0};
float pulseDur[4] = {0, 0, 0, 0};
int   seqIdx = 0, curCh = -1;
uint32_t cycleStart = 0, phaseEnd = 0, lastPulseEnd = 0, pulseStart = 0;
int   testCh = -1; uint32_t testEnd = 0, testStart = 0;
bool  testSolo = false;          // Testmodus: Kanal ohne Lüfter
bool  aromaLock = false;         // Aromatisierung gesperrt: nur Licht, keine Mesh-Platine
uint32_t fanTestEnd = 0; int fanTestPct = 100;   // Lüfter-Test
int   fanOutPct = 0;             // aktueller Lüfter-Ausgang in % (0 = aus)
int   fanHz = FAN_PWM_FREQ;      // PWM-Frequenz Lüfter (in der App einstellbar)
int   fanOverSec = FAN_OVERRUN_MS / 1000;   // Nachlauf nach dem letzten Impuls
bool  fanEn = true;              // Lüfter überhaupt benutzen

// Infrastruktur
// WebServer mit lokalem Aufruf: Die App-API läuft so auch über MQTT (Home-Assistant-Karte).
class VServer : public WebServer {
public:
  using WebServer::WebServer;
  bool runLocal(HTTPMethod m, const String &uri, const String &body) {
    int n = 0; for (int i = 0; i < (int)body.length(); i++) if (body[i] == '&') n++;
    RequestArgument *args = body.length() ? new RequestArgument[n + 1] : nullptr; int cnt = 0;
    for (int a = 0; body.length() && a <= (int)body.length();) {
      int e = body.indexOf('&', a); if (e < 0) e = body.length();
      String kv = body.substring(a, e); int q = kv.indexOf('=');
      args[cnt].key = dec(q < 0 ? kv : kv.substring(0, q)); args[cnt].value = q < 0 ? String("") : dec(kv.substring(q + 1));
      if (args[cnt].key.length()) cnt++;
      a = e + 1;
    }
    RequestArgument *oldA = _currentArgs, *oldP = _postArgs; int oldC = _currentArgCount, oldPL = _postArgsLen;
    HTTPMethod oldM = _currentMethod; String oldU = _currentUri;
    _currentArgs = args; _currentArgCount = cnt; _postArgs = nullptr; _postArgsLen = 0; _currentMethod = m; _currentUri = uri;
    bool found = false;
    for (RequestHandler *h = _firstHandler; h; h = h->next()) if (h->canHandle(*this, m, uri)) { h->handle(*this, m, uri); found = true; break; }
    _currentArgs = oldA; _currentArgCount = oldC; _postArgs = oldP; _postArgsLen = oldPL; _currentMethod = oldM; _currentUri = oldU;
    delete[] args;
    return found;
  }
  static String dec(const String &t) {
    String o; o.reserve(t.length());
    for (int i = 0; i < (int)t.length(); i++) {
      char c = t[i];
      if (c == '+') o += ' ';
      else if (c == '%' && i + 2 < (int)t.length()) { char h[3] = {t[i + 1], t[i + 2], 0}; o += (char)strtol(h, nullptr, 16); i += 2; }
      else o += c;
    }
    return o;
  }
};
VServer server(80);
String *mqttResp = nullptr; int mqttCode = 200;   // gesetzt, solange eine API-Anfrage über MQTT läuft
DNSServer dns;
Preferences prefs;
WiFiClient netClient;
PubSubClient mqtt(netClient);
Adafruit_NeoPixel strip(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
Adafruit_NeoPixel logo(LOGO_COUNT, LOGO_PIN, NEO_GRB + NEO_KHZ800);
bool apMode = false;
String devId;
bool dirty = false; uint32_t dirtyAt = 0;
bool usageDirty = false; uint32_t lastUsageSave = 0;
bool mqttStateDirty = true, mqttDiscoveryDirty = true;
uint32_t lastMqttTry = 0, lastMqttState = 0;
uint32_t ledFlashUntil = 0;
bool ledDirty = true;

// ---------------------------------------------------------------- Helfer
String hex6(uint32_t c) { char b[8]; snprintf(b, sizeof(b), "%06X", (unsigned)(c & 0xFFFFFF)); return String(b); }
uint32_t parseHex(const String &s) { String t = s; t.replace("#", ""); return (uint32_t)strtoul(t.c_str(), nullptr, 16) & 0xFFFFFF; }
String jsonEsc(const String &s) {
  String o; o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c == '\n') o += "\\n";
    else if (c == '\r') {}
    else if ((uint8_t)c < 0x20) o += ' ';
    else o += c;
  }
  return o;
}
String clean(String s, int maxLen = 24) { s.replace("|", "/"); s.replace("\n", " "); s.replace(";", ","); s.trim(); if ((int)s.length() > maxLen) s = s.substring(0, maxLen); return s; }
float levelPct(int i) { if (ch[i].capMl <= 0) return 0; float l = 100.0f * (ch[i].capMl - ch[i].usedMl) / ch[i].capMl; return l < 0 ? 0 : (l > 100 ? 100 : l); }
void markDirty() { dirty = true; dirtyAt = millis(); mqttStateDirty = true; ledDirty = true; }

// ---------------------------------------------------------------- Persistenz
void loadPrefs() {
  prefs.begin("valora", true);
  const char *defN[4] = {"Zitrus", "Meeresbrise", "Lavendel", "Zedernholz"};
  const uint32_t defC[4] = {0xF5B83D, 0x4FA3D9, 0x9B7FD1, 0x9C6B3E};
  const float defM[4] = {40, 35, 10, 15};
  const char *defS[4] = {"citrus", "ocean", "lavender", "cedar"};
  for (int i = 0; i < 4; i++) {
    String k = String(i);
    ch[i].name = prefs.getString(("n" + k).c_str(), defN[i]);
    ch[i].color = prefs.getUInt(("c" + k).c_str(), defC[i]);
    ch[i].capMl = prefs.getFloat(("cap" + k).c_str(), 20.0f);
    ch[i].flowMlH = prefs.getFloat(("fl" + k).c_str(), 2.0f);
    ch[i].strength = prefs.getFloat(("st" + k).c_str(), 1.0f);
    ch[i].usedMl = prefs.getFloat(("u" + k).c_str(), 0.0f);
    ch[i].mix = prefs.getFloat(("m" + k).c_str(), defM[i]);
    ch[i].scent = prefs.getString(("sid" + k).c_str(), defS[i]);
  }
  power = prefs.getBool("pw", false);
  intensity = prefs.getInt("in", 50);
  cycleSec = prefs.getInt("cy", 30);
  maxDutyPct = prefs.getInt("md", 20);
  quiet = prefs.getBool("qt", false);
  fanSpeed = prefs.getInt("fs", 55);
  ledOn = prefs.getBool("lo", true);
  ledBri = prefs.getInt("lb", 40);
  ledColor = prefs.getUInt("lc", 0xFFB070);
  ledAuto = prefs.getBool("la", true);
  logoOn = prefs.getBool("go", true);
  statusLed = prefs.getBool("sl", false);
  aromaLock = prefs.getBool("al", false);
  fanHz = prefs.getInt("fh", FAN_PWM_FREQ);
  fanOverSec = prefs.getInt("fo", FAN_OVERRUN_MS / 1000);
  fanEn = prefs.getBool("fe", true);
  otaPw = prefs.getString("op", OTA_PASSWORD);
  logoBri = prefs.getInt("gb", 50);
  touchTh = prefs.getInt("tt", 6);
  ledN = constrain(prefs.getInt("ln", LED_COUNT), 1, 150);
  ledFx = constrain(prefs.getInt("lx", 0), 0, FX_SLOTS);
  // Dieselben Positionsschlüssel und logischen LED-Nummern wie im Claude-Kanal.
  for (int i = 0; i < 4; ++i) {
    String key = "q" + String(i + 1);
    ledPos[i] = constrain(prefs.getInt(key.c_str(), 18 + 6 * i), 0, 149);
  }
  if (prefs.getBytesLength("ledmap") != sizeof(ledGroups) ||
      prefs.getBytes("ledmap", ledGroups, sizeof(ledGroups)) != sizeof(ledGroups)) {
    for (int i = 0; i < 4; ++i) {
      ledGroups[i] = {};
      ledGroups[i].add(min(ledPos[i], ledN - 1));
    }
    if (ledPos[0] == 18 && ledN > 18) ledGroups[0].add(17);
  }
  ledColor2 = prefs.getUInt("l2", 0x4FA3D9); ledDir = prefs.getBool("ld", false); ledStart = prefs.getInt("lp", 0); ledFade = prefs.getBool("lf", true); ledSpd = constrain(prefs.getInt("ls", 50), 1, 100);
  devName = prefs.getString("dn", "Valora");
  room = prefs.getString("rm", "Wohnzimmer");
  hostName = prefs.getString("hn", DEFAULT_HOST);
  activeScene = prefs.getInt("as", -1);
  scenesStr = prefs.getString("sc",        // Standard-Szenen für Zitrus | Meer | Lavendel | Zeder (App gleicht die Liste an die Kartuschen an)
    "Morning Breeze|50,40,10,0|55|FFE2A8\n"
    "Tropical Escape|60,40,0,0|65|FFB347\n"
    "Coastal Walk|10,55,0,35|50|8EC5E8\n"
    "Focus|45,25,0,30|50|CFE8FF\n"
    "Relax|0,0,70,30|40|B49CFF\n"
    "Sleep|0,0,85,15|25|6E5BB5\n"
    "Provence|25,0,60,15|50|C9A6FF\n"
    "Forest Cabin|15,0,15,70|45|FF8A3D\n"
    "Earl Grey|60,0,25,15|45|F2C27A\n"
    "Fresh Linen|15,45,40,0|50|EAF4FF\n"
    "Gentleman|30,0,20,50|50|D99A5B\n"
    "Spa|0,50,35,15|45|9FE0D8");
  schedStr = prefs.getString("sd", "");
  wifiSsid = prefs.getString("ws", "");
  wifiSsid2 = prefs.getString("ws2", ""); wifiPass2 = prefs.getString("wp2", "");
  wifiPass = prefs.getString("wp", "");
  mqttEn = prefs.getBool("me", false);
  mqttHost = prefs.getString("mh", "");
  mqttPort = prefs.getInt("mp", 1883);
  mqttUser = prefs.getString("mu", "");
  mqttPass = prefs.getString("mw", "");
  prefs.end();
}

void savePrefs() {
  prefs.begin("valora", false);
  for (int i = 0; i < 4; i++) {
    String k = String(i);
    prefs.putString(("n" + k).c_str(), ch[i].name);
    prefs.putUInt(("c" + k).c_str(), ch[i].color);
    prefs.putFloat(("cap" + k).c_str(), ch[i].capMl);
    prefs.putFloat(("fl" + k).c_str(), ch[i].flowMlH);
    prefs.putFloat(("st" + k).c_str(), ch[i].strength);
    prefs.putFloat(("u" + k).c_str(), ch[i].usedMl);
    prefs.putFloat(("m" + k).c_str(), ch[i].mix);
    prefs.putString(("sid" + k).c_str(), ch[i].scent);
    prefs.putInt(("q" + String(i + 1)).c_str(), ledPos[i]);
  }
  prefs.putBytes("ledmap", ledGroups, sizeof(ledGroups));
  prefs.putBool("pw", power); prefs.putInt("in", boostSaved >= 0 ? boostSaved : intensity);
  prefs.putInt("cy", cycleSec); prefs.putInt("md", maxDutyPct); prefs.putBool("qt", quiet);
  prefs.putInt("fs", fanSpeed); prefs.putBool("lo", ledOn); prefs.putInt("lb", ledBri);
  prefs.putUInt("lc", ledColor); prefs.putBool("la", ledAuto); prefs.putBool("go", logoOn); prefs.putInt("gb", logoBri); prefs.putInt("tt", touchTh); prefs.putInt("ln", ledN); prefs.putBool("sl", statusLed); prefs.putBool("al", aromaLock); prefs.putInt("fh", fanHz); prefs.putInt("fo", fanOverSec); prefs.putBool("fe", fanEn); prefs.putString("op", otaPw); prefs.putInt("lx", ledFx); prefs.putInt("ls", ledSpd); prefs.putUInt("l2", ledColor2); prefs.putBool("ld", ledDir); prefs.putInt("lp", ledStart); prefs.putBool("lf", ledFade);
  prefs.putString("dn", devName); prefs.putString("rm", room); prefs.putString("hn", hostName);
  prefs.putInt("as", activeScene); prefs.putString("sc", scenesStr); prefs.putString("sd", schedStr);
  prefs.end();
  dirty = false; usageDirty = false; lastUsageSave = millis();
}

void saveUsageOnly() {
  prefs.begin("valora", false);
  for (int i = 0; i < 4; i++) prefs.putFloat(("u" + String(i)).c_str(), ch[i].usedMl);
  prefs.end();
  usageDirty = false; lastUsageSave = millis();
}

// ---------------------------------------------------------------- Aktoren
bool slotOccupied(int i) { return ch[i].scent.length() > 0 && !chMissing[i]; }   // Platz belegt (NFC oder manuell)
void pumpWrite(int i, bool on) {
  if (!slotOccupied(i) && !(testSolo && testCh == i)) on = false;   // freier Platz: niemals ansteuern – nur im Testmodus
  if (aromaLock && !(testSolo && testCh == i)) on = false;   // Sperre: Mesh bleibt aus – außer im Testmodus
#if ATOMIZER_MESH
  ledcWrite(PUMP_PINS[i], on ? 255 : 0);                    // Mesh-Platine: voll an oder aus (eigene Elektronik, kein PWM)
#else
  ledcWrite(PUMP_PINS[i], on ? (quiet ? PUMP_QUIET_DUTY : 255) : 0);
#endif
}
void allPumpsOff() { for (int i = 0; i < 4; i++) pumpWrite(i, false); curCh = -1; }
void fanWrite(bool on, int pct) {
  fanOutPct = on ? constrain(pct, 5, 100) : 0;
#if FAN_2PIN
  ledcWrite(FAN_PWR_PIN, on ? map(constrain(pct, 5, 100), 0, 100, 0, 255) : 0);
  return;
#endif
  digitalWrite(FAN_PWR_PIN, on ? HIGH : LOW);
  int d = on ? map(constrain(pct, 0, 100), 0, 100, 0, 255) : 0;
#if FAN_PWM_INVERT
  d = 255 - d;
#endif
  ledcWrite(FAN_PWM_PIN, d);
}
void fanAuto(bool on) {                                       // Automatik, außer ein Lüfter-Test läuft
  if (fanTestEnd) { if ((int32_t)(millis() - fanTestEnd) < 0) { fanWrite(true, fanTestPct); return; } fanTestEnd = 0; }
  fanWrite(on && fanEn, fanSpeed);
}

// ---------------------------------------------------------------- Szenen
int sceneCount() { if (scenesStr.length() == 0) return 0; int n = 1; for (size_t i = 0; i < scenesStr.length(); i++) if (scenesStr[i] == '\n') n++; return n; }
String sceneLine(int idx) {
  int start = 0;
  for (int i = 0; i < idx; i++) { start = scenesStr.indexOf('\n', start); if (start < 0) return ""; start++; }
  int end = scenesStr.indexOf('\n', start); if (end < 0) end = scenesStr.length();
  return scenesStr.substring(start, end);
}
String sceneName(int idx) { String l = sceneLine(idx); int p = l.indexOf('|'); return p < 0 ? l : l.substring(0, p); }
bool applyScene(int idx) {
  String l = sceneLine(idx); if (l.length() == 0) return false;
  int p1 = l.indexOf('|'), p2 = l.indexOf('|', p1 + 1), p3 = l.indexOf('|', p2 + 1);
  if (p1 < 0 || p2 < 0) return false;
  String mix = l.substring(p1 + 1, p2);
  int s = 0;
  for (int i = 0; i < 4; i++) {
    if (s < 0) { ch[i].mix = 0; continue; }
    int c = mix.indexOf(',', s);
    String v = c < 0 ? mix.substring(s) : mix.substring(s, c);
    ch[i].mix = constrain(v.toFloat(), 0, 100);
    s = c < 0 ? -1 : c + 1;
  }
  String in = p3 < 0 ? l.substring(p2 + 1) : l.substring(p2 + 1, p3);
  if (in.toInt() > 0) intensity = constrain(in.toInt(), 1, 100);
  if (p3 > 0) { ledColor = parseHex(l.substring(p3 + 1)); ledAuto = false; }   // Szene bringt ihr Licht mit
  activeScene = idx;
  markDirty();
  return true;
}

// ---------------------------------------------------------------- Dosierung
void computeCycle() {
  float budget = cycleSec * (maxDutyPct / 100.0f) * (intensity / 100.0f);
  float w[4], ws = 0;
  for (int i = 0; i < 4; i++) {
    bool empty = levelPct(i) <= 0.5f || !slotOccupied(i);
    w[i] = (ch[i].mix > 0 && !empty) ? ch[i].mix / (max(ch[i].strength, 0.05f) * max(ch[i].flowMlH, 0.05f)) : 0;
    ws += w[i];
  }
  for (int i = 0; i < 4; i++) {
    float t = ws > 0 ? budget * w[i] / ws : 0;
    acc[i] = min(acc[i] + t, (float)cycleSec * 0.95f);
    if (acc[i] >= MIN_PULSE_S) { pulseDur[i] = min(acc[i], cycleSec * 0.9f); acc[i] -= pulseDur[i]; }
    else pulseDur[i] = 0;
  }
}

void stopDosing() { allPumpsOff(); dState = D_IDLE; }

void doseLoop() {
  uint32_t now = millis();
  // Testlauf / Kalibrierung hat Vorrang
  if (testCh >= 0) {
    if (aromaLock && !testSolo) { allPumpsOff(); testCh = -1; fanAuto(false); return; }
    if (!testSolo && !slotOccupied(testCh)) { allPumpsOff(); testCh = -1; fanAuto(false); return; }
    if (curCh != testCh) { allPumpsOff(); pumpWrite(testCh, true); curCh = testCh; }
    if ((int32_t)(now - testEnd) >= 0) {
      ch[testCh].usedMl += (now - testStart) / 3600000.0f * ch[testCh].flowMlH;
      usageDirty = true; mqttStateDirty = true;
      allPumpsOff(); testCh = -1; lastPulseEnd = testSolo ? now - (uint32_t)fanOverSec * 1000UL : now;
    }
    fanAuto(!testSolo);
    return;
  }
  if (!power || aromaLock) {                                  // aus oder gesperrt: alles sofort aus (Licht läuft weiter)
    if (dState != D_IDLE || curCh >= 0) stopDosing();
    fanAuto(false);
    return;
  }
  switch (dState) {
    case D_IDLE:
      if (now - cycleStart >= (uint32_t)cycleSec * 1000UL) { cycleStart = now; computeCycle(); seqIdx = 0; dState = D_NEXT; }
      break;
    case D_NEXT: {
      int i = seqIdx; while (i < 4 && pulseDur[i] <= 0) i++;
      if (i >= 4) { dState = D_IDLE; break; }
      curCh = i; pumpWrite(i, true); pulseStart = now;
      phaseEnd = now + (uint32_t)(pulseDur[i] * 1000.0f); dState = D_PULSE; break;
    }
    case D_PULSE:
      if (!slotOccupied(curCh)) phaseEnd = now;          // Flasche weg / Platz geleert: Stoß sofort beenden
      if ((int32_t)(now - phaseEnd) >= 0) {
        pumpWrite(curCh, false);
        ch[curCh].usedMl += (now - pulseStart) / 3600000.0f * ch[curCh].flowMlH;
        usageDirty = true; mqttStateDirty = true;
        seqIdx = curCh + 1; curCh = -1; lastPulseEnd = now; phaseEnd = now + GAP_MS; dState = D_GAP;
      }
      break;
    case D_GAP:
      if ((int32_t)(now - phaseEnd) >= 0) dState = D_NEXT;
      break;
  }
  fanAuto(curCh >= 0 || (now - lastPulseEnd) < (uint32_t)fanOverSec * 1000UL);
}

void setPower(bool on) {
  if (on == power) return;
  power = on;
  if (on) { cycleStart = millis() - (uint32_t)cycleSec * 1000UL; dState = D_IDLE; }
  else { stopDosing(); lastPulseEnd = millis() - (uint32_t)fanOverSec * 1000UL; fanTestEnd = 0; fanAuto(false); timerOffAt = 0; if (boostSaved >= 0) { intensity = boostSaved; boostSaved = -1; boostUntil = 0; } }
  markDirty();
}

// ---------------------------------------------------------------- LED
uint32_t mixColor() {
  float r = 0, g = 0, b = 0, s = 0;
  for (int i = 0; i < 4; i++) { float m = ch[i].mix; r += m * ((ch[i].color >> 16) & 255); g += m * ((ch[i].color >> 8) & 255); b += m * (ch[i].color & 255); s += m; }
  if (s <= 0) return 0xFFB070;
  return ((uint32_t)(r / s) << 16) | ((uint32_t)(g / s) << 8) | (uint32_t)(b / s);
}
// ---- Licht-Effekte -------------------------------------------------------
// Jede Animation rechnet ein Bild in frame[] (Reihenfolge ab Startpunkt, in Laufrichtung),
// ledUpdate() blendet sanft dorthin über und zeigt es an (ca. 50 Bilder/s).
const char *FX_NAMES[] = {"Statisch", "Atmen", "Farbwechsel", "Regenbogen", "Umlauf", "Funkeln", "Duftfluss", "Kerze",
                          "Meereswellen", "Polarlicht", "Abendrot", "Feuer", "Scanner", "Lauflicht", "Konfetti", "Zwei Farben", "Duftplätze"};
const int FX_COUNT = sizeof(FX_NAMES) / sizeof(*FX_NAMES);
static_assert(FX_COUNT == FX_SLOTS + 1, "Effektliste prüfen");
static float fxBuf[150];
static uint32_t fxCol[150], frame[150], shown[150];
String fxList() { String o = "["; for (int i = 0; i < FX_COUNT; i++) { if (i) o += ","; o += "\"" + String(FX_NAMES[i]) + "\""; } return o + "]"; }
uint32_t scaleCol(uint32_t c, float f) {
  f = constrain(f, 0.0f, 1.0f);
  return ((uint32_t)(((c >> 16) & 255) * f) << 16) | ((uint32_t)(((c >> 8) & 255) * f) << 8) | (uint32_t)((c & 255) * f);
}
uint32_t lerpCol(uint32_t a, uint32_t b, float t) {
  t = constrain(t, 0.0f, 1.0f);
  int r = ((a >> 16) & 255) + (int)((((int)((b >> 16) & 255)) - (int)((a >> 16) & 255)) * t);
  int g = ((a >> 8) & 255) + (int)((((int)((b >> 8) & 255)) - (int)((a >> 8) & 255)) * t);
  int bl = (a & 255) + (int)((((int)(b & 255)) - (int)(a & 255)) * t);
  return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}
uint32_t hsvCol(float hue01, float sat, float val) {
  uint32_t c = strip.ColorHSV((uint16_t)(fmodf(hue01 + 10.0f, 1.0f) * 65535.0f), (uint8_t)(sat * 255), (uint8_t)(val * 255));
  return strip.gamma32(c);
}
uint32_t palette(const uint32_t *pal, int k, float p) {   // zyklischer Farbverlauf, p 0..1
  p = fmodf(p + 10.0f, 1.0f) * k; int a = (int)p; float f = p - a; f = f * f * (3 - 2 * f);
  return lerpCol(pal[a % k], pal[(a + 1) % k], f);
}
void fxRender(uint32_t c, uint32_t c2, uint32_t now, int n) {
  float t = now / 1000.0f * (0.15f + ledSpd / 30.0f);
  const float TAU = 6.2831853f;
  switch (ledFx) {
    case 1: { float f = 0.15f + 0.85f * (0.5f + 0.5f * sinf(t * 1.6f)); for (int i = 0; i < n; i++) frame[i] = scaleCol(c, f * f); } break;
    case 2: { uint32_t h = hsvCol(t * 0.05f, 1.0f, 1.0f); for (int i = 0; i < n; i++) frame[i] = h; } break;
    case 3: for (int i = 0; i < n; i++) frame[i] = hsvCol((float)i / n + t * 0.1f, 1.0f, 1.0f); break;
    case 4: { float head = fmodf(t * n / 4.0f, (float)n);
      for (int i = 0; i < n; i++) { float d = fmodf(head - i + n, (float)n); float f = d < 10 ? powf(1.0f - d / 10.0f, 2.0f) : 0.0f;
        frame[i] = lerpCol(scaleCol(c2, 0.10f), c, f); } } break;
    case 5: for (int i = 0; i < n; i++) { fxBuf[i] *= 0.90f; if (random(1000) < 3 + ledSpd / 8) fxBuf[i] = 1.0f;
        frame[i] = lerpCol(scaleCol(c, 0.18f), 0xFFFFFF, fxBuf[i] * 0.85f); } break;
    case 6: { uint32_t cols[4]; int k = 0;
      for (int j = 0; j < 4; j++) if (ch[j].mix > 0.01f) cols[k++] = ch[j].color;
      if (k == 0) { cols[0] = c; k = 1; }
      if (k == 1) { cols[1] = scaleCol(cols[0], 0.35f); k = 2; }
      for (int i = 0; i < n; i++) frame[i] = palette(cols, k, (float)i / n + t * 0.05f); } break;
    case 7: for (int i = 0; i < n; i++) {                                     // Kerze: warmes, unruhiges Flackern
        float target = 0.55f + random(0, 46) / 100.0f; if (random(100) < 4) target = 0.25f;
        fxBuf[i] = fxBuf[i] * 0.80f + target * 0.20f;
        frame[i] = scaleCol(lerpCol(0xFF4A00, 0xFFA040, fxBuf[i]), fxBuf[i]); } break;
    case 8: for (int i = 0; i < n; i++) {                                     // Meereswellen
        float x = (float)i / n * TAU;
        float w = 0.5f + 0.3f * sinf(x * 2 + t * 1.3f) + 0.2f * sinf(x * 5 - t * 2.1f);
        uint32_t col = lerpCol(0x002850, 0x10B4C8, w);
        if (w > 0.88f) col = lerpCol(col, 0xD8F4FF, (w - 0.88f) * 6.0f);
        frame[i] = col; } break;
    case 9: for (int i = 0; i < n; i++) {                                     // Polarlicht
        float x = (float)i / n * TAU;
        float hue = 0.33f + 0.22f * (0.5f + 0.5f * sinf(x * 1.3f + t * 0.35f));
        float v = 0.25f + 0.75f * powf(0.5f + 0.5f * sinf(x * 3 + t * 0.9f) * cosf(x * 1.7f - t * 0.5f), 1.5f);
        frame[i] = hsvCol(hue, 0.9f, v); } break;
    case 10: { static const uint32_t pal[] = {0x8C0A14, 0xFF5014, 0xFFB450, 0xFF7838, 0x50186E};   // Abendrot
      for (int i = 0; i < n; i++) frame[i] = palette(pal, 5, (float)i / n * 0.8f + t * 0.015f); } break;
    case 11: {                                                                // Feuer
      for (int i = 0; i < n; i++) { fxBuf[i] *= 0.88f; if (random(1000) < 40) fxBuf[i] = max(fxBuf[i], 0.6f + random(0, 40) / 100.0f); }
      for (int i = 0; i < n; i++) { float h = 0.15f + 0.85f * (fxBuf[i] * 0.6f + 0.2f * (fxBuf[(i + 1) % n] + fxBuf[(i + n - 1) % n]));
        uint32_t col = h < 0.5f ? lerpCol(0x200000, 0xE02000, h * 2) : lerpCol(0xE02000, 0xFFC040, (h - 0.5f) * 2);
        frame[i] = col; } } break;
    case 12: { float pos = (n - 1) * (0.5f - 0.5f * cosf(t * 1.4f));       // Scanner (hin und her)
      for (int i = 0; i < n; i++) { float d = fabsf(i - pos); float f = d < 5 ? powf(1 - d / 5, 2) : 0; frame[i] = lerpCol(scaleCol(c2, 0.08f), c, f); } } break;
    case 13: { int off = (int)(t * 6.0f);                                     // Lauflicht
      for (int i = 0; i < n; i++) frame[i] = ((i + off) % 4 == 0) ? c : (((i + off) % 4 == 1) ? scaleCol(c, 0.35f) : scaleCol(c2, 0.10f)); } break;
    case 14: for (int i = 0; i < n; i++) {                                    // Konfetti
        fxBuf[i] *= 0.93f; if (random(1000) < 6 + ledSpd / 6) { fxBuf[i] = 1.0f; fxCol[i] = hsvCol(random(1000) / 1000.0f, 1.0f, 1.0f); }
        frame[i] = scaleCol(fxCol[i], fxBuf[i]); } break;
    case 15: for (int i = 0; i < n; i++) frame[i] = lerpCol(c, c2, 0.5f + 0.5f * sinf((float)i / n * TAU + t * 1.2f)); break;
    case FX_SLOTS: {
      const LedGroup *group = litSlot < 0 ? nullptr : curCh < 0 ? &ledPreview : &ledGroups[litSlot];
      uint32_t col = litSlot < 0 ? 0 : ch[litSlot].color;
      SlotLight::render(frame, n, group, col ? col : c);
    } break;
    default: for (int i = 0; i < n; i++) frame[i] = c; break;
  }
}
int physIdx(int i, int n) { int k = ledDir ? (n - 1 - i) : i; return (k + ledStart) % n; }
void ledUpdate() {
  static uint32_t lastFrame = 0, lastShowMs = 0; static bool settled = false; static uint8_t lastB = 255;
  uint32_t now = millis();
  const bool slots = ledFx == FX_SLOTS;
  const int prevSlot = litSlot;
  litSlot = slotLight.select(curCh, slots && ledOn && power, now);
  bool flash = !slots && now < ledFlashUntil;
  bool on = (ledOn && power) || flash;                   // Valora aus = Licht aus
  uint32_t c = 0; int bri = 0;
  if (on) { c = ledAuto ? mixColor() : ledColor; bri = flash ? max(ledBri + 35, 60) : ledBri; }
  if (c == 0 && on) c = 0xFFB070;
  uint8_t b8 = (uint8_t)map(constrain(bri, 0, 100), 0, 100, 0, LED_MAX_BRI);
  bool anim = on && ledFx && !flash;
  if (!anim && settled && !ledDirty && b8 == lastB && now - lastShowMs < 1000) return;   // ruhig: nur jede Sekunde auffrischen
  if (slots && !ledDirty && litSlot == prevSlot && b8 == lastB && now - lastShowMs < 1000) return;
  if (!slots && now - lastFrame < 20) return;
  lastFrame = now;
  int n = min(ledN, 150);
  if (slots) strip.setBrightness(b8);
  if (anim) fxRender(c, ledColor2, now, n); else for (int i = 0; i < n; i++) frame[i] = c;
  bool conv = true;
  for (int i = 0; i < n; i++) {
    uint32_t tgt = frame[i];
    if (!slots && ledFade && !anim) { uint32_t nv = lerpCol(shown[i], tgt, 0.18f); if (nv == shown[i]) nv = tgt; shown[i] = nv; }
    else shown[i] = tgt;
    if (shown[i] != tgt) conv = false;
    strip.setPixelColor(physIdx(i, n), shown[i]);
  }
  strip.setBrightness(b8);
  strip.show();
  lastShowMs = now; lastB = b8; settled = conv && !anim; ledDirty = flash;
}
// Die Anzeige läuft auch während setupWifi() und blockierender MQTT-/HTTP-Aufrufe.
// Nur diese Aufgabe schreibt das Logo. Die NeoPixel-Bibliothek serialisiert RMT.
std::atomic<int> logoInput{LogoSignal::LOST};
std::atomic<uint32_t> logoRGB{0};
bool logoTaskStarted = false, tryingNetwork = false;
uint32_t tryingSince = 0;

void paintLogo() {
  static LogoSignal signal;
  static uint32_t lastShow = 0;
  static int lastBri = -1;
  const uint32_t now = millis();
  const int input = logoInput.load();
  const uint32_t rgb = signal.color(now, input, LOGO_COLOR);
  const int bri = rgb == LOGO_COLOR ? input : 40;
  if (rgb == logoRGB.load() && bri == lastBri && now - lastShow < 1000) return;
  logo.setBrightness((uint8_t)map(constrain(bri, 0, 100), 0, 100, 0, LED_MAX_BRI));
  logo.fill(rgb);
  logo.show();
  lastBri = bri;
  lastShow = now;
  logoRGB.store(rgb);
}

void logoTask(void *) {
  for (;;) {
    paintLogo();
    vTaskDelay(pdMS_TO_TICKS(40));
  }
}

void logoUpdate() {
  const auto status = WiFi.status();
  const bool connected = !apMode && status == WL_CONNECTED;
  if (connected || apMode || millis() - tryingSince >= 12000UL) tryingNetwork = false;
  const bool searching = apMode ? WiFi.scanComplete() == WIFI_SCAN_RUNNING :
                         (tryingNetwork || status == WL_IDLE_STATUS);
  logoInput.store(connected ? (logoOn && power ? logoBri : 0) :
                  searching ? LogoSignal::SEARCH : LogoSignal::LOST);
  if (!logoTaskStarted) paintLogo();
}


void ledFlash(uint16_t ms) { ledFlashUntil = millis() + ms; ledDirty = true; }

// ---------------------------------------------------------------- Touch
float tBase[3]; bool tDown[3] = {0, 0, 0}; uint8_t tCnt[3] = {0, 0, 0};
uint32_t tStart[3] = {0, 0, 0}; bool tLongFired[3] = {0, 0, 0}; uint32_t tRaw[3] = {0, 0, 0};
void touchInit() {
  for (int p = 0; p < 3; p++) { float s = 0; for (int k = 0; k < 16; k++) { s += touchRead(TOUCH_PINS[p]); delay(5); } tBase[p] = s / 16; }
}
void onTouch(int pad, bool longPress) {
  ledFlash(180);
  if (pad == 1) {
    if (longPress) { int n = sceneCount(); if (n > 0) { applyScene((activeScene + 1) % n); setPower(true); } }
    else setPower(!power);
  } else if (pad == 0) {
    if (longPress) { ledOn = !ledOn; markDirty(); }
    else { intensity = max(10, intensity - 10); if (!power) setPower(true); markDirty(); }
  } else {
    if (longPress) { if (boostSaved < 0) boostSaved = intensity; intensity = 100; boostUntil = millis() + 10UL * 60000UL; setPower(true); markDirty(); }
    else { intensity = min(100, intensity + 10); if (!power) setPower(true); markDirty(); }
  }
}
void touchLoop() {
  static uint32_t last = 0; uint32_t now = millis();
  if (now - last < 40) return;
  last = now;
  for (int p = 0; p < 3; p++) {
    uint32_t v = touchRead(TOUCH_PINS[p]); tRaw[p] = v;
    float d = fabsf((float)v - tBase[p]) / max(tBase[p], 1.0f) * 100.0f;
    bool active = d > touchTh;
    if (active) { if (tCnt[p] < 3) tCnt[p]++; } else { if (tCnt[p] > 0) tCnt[p]--; }
    if (!tDown[p] && tCnt[p] >= 2) { tDown[p] = true; tStart[p] = now; tLongFired[p] = false; }
    else if (tDown[p] && tCnt[p] == 0) {
      tDown[p] = false;
      if (!tLongFired[p] && now - tStart[p] < 700) onTouch(p, false);
    }
    if (tDown[p] && !tLongFired[p] && now - tStart[p] >= 900) { tLongFired[p] = true; onTouch(p, true); }
    if (!tDown[p] && !active) tBase[p] = tBase[p] * 0.995f + v * 0.005f;   // Drift-Ausgleich
    if (tDown[p] && now - tStart[p] > 15000) { tDown[p] = false; tCnt[p] = 0; tBase[p] = v; } // klemmt? neu kalibrieren
  }
}

// ---------------------------------------------------------------- Zeitpläne
void scheduleLoop() {
  static int lastMin = -1;
  struct tm t; if (!getLocalTime(&t, 0)) return;
  if (t.tm_min == lastMin) return;
  lastMin = t.tm_min;
  int wd = (t.tm_wday + 6) % 7;  // Mo=0 .. So=6
  int nowMin = t.tm_hour * 60 + t.tm_min;
  int s = 0;
  while (s < (int)schedStr.length()) {
    int e = schedStr.indexOf(';', s); if (e < 0) e = schedStr.length();
    String it = schedStr.substring(s, e); s = e + 1;
    // days,HH:MM,HH:MM,scene,intensity,enabled
    String parts[6]; int ps = 0;
    for (int k = 0; k < 6; k++) { int c = it.indexOf(',', ps); parts[k] = c < 0 ? it.substring(ps) : it.substring(ps, c); ps = c < 0 ? it.length() : c + 1; }
    int days = parts[0].toInt();
    int st = parts[1].substring(0, 2).toInt() * 60 + parts[1].substring(3, 5).toInt();
    int en = parts[2].substring(0, 2).toInt() * 60 + parts[2].substring(3, 5).toInt();
    int sc = parts[3].length() ? parts[3].toInt() : -1;
    int in = parts[4].toInt();
    bool on = parts[5].length() == 0 || parts[5].toInt() != 0;
    if (!on || !(days & (1 << wd))) continue;
    if (nowMin == st) { if (sc >= 0) applyScene(sc); if (in > 0) intensity = in; setPower(true); markDirty(); }
    if (nowMin == en && en != st) { setPower(false); }
  }
}

// ---------------------------------------------------------------- Einstellungen (HTTP + MQTT)
bool applySetting(const String &k, const String &v) {
  if (k == "power") { if (v == "toggle") setPower(!power); else setPower(v == "1" || v == "ON" || v == "on" || v == "true"); return true; }
  if (k == "intensity") { intensity = constrain(v.toInt(), 0, 100); boostSaved = -1; boostUntil = 0; markDirty(); return true; }
  if (k.length() == 2 && k[0] == 'm' && k[1] >= '1' && k[1] <= '4') { ch[k[1] - '1'].mix = constrain(v.toFloat(), 0, 100); activeScene = -1; markDirty(); return true; }
  if (k == "mix") { int s = 0; for (int i = 0; i < 4; i++) { int c = v.indexOf(',', s); ch[i].mix = constrain((c < 0 ? v.substring(s) : v.substring(s, c)).toFloat(), 0, 100); if (c < 0) break; s = c + 1; } activeScene = -1; markDirty(); return true; }
  if (k == "scene") { return applyScene(v.toInt()); }
  if (k == "scene_name") { for (int i = 0; i < sceneCount(); i++) if (sceneName(i) == v) return applyScene(i); return false; }
  if (k == "cycle") { cycleSec = constrain(v.toInt(), 10, 300); markDirty(); return true; }
  if (k == "maxduty") { maxDutyPct = constrain(v.toInt(), 2, 100); markDirty(); return true; }
  if (k == "fanhz") { fanHz = constrain(v.toInt(), 100, 25000);
#if FAN_2PIN
    ledcChangeFrequency(FAN_PWR_PIN, fanHz, 8);
#else
    ledcChangeFrequency(FAN_PWM_PIN, fanHz, 8);
#endif
    markDirty(); return true; }
  if (k == "fanover") { fanOverSec = constrain(v.toInt(), 0, 120); markDirty(); return true; }
  if (k == "fanen") { fanEn = v == "1" || v == "ON" || v == "on"; if (!fanEn) { fanTestEnd = 0; fanWrite(false, 0); } markDirty(); mqttStateDirty = true; return true; }
  if (k == "quiet") { quiet = v == "1" || v == "ON"; markDirty(); return true; }
  if (k == "fan") { fanSpeed = constrain(v.toInt(), 20, 100); markDirty(); return true; }
  if (k == "led") { ledOn = v == "1" || v == "ON" || v == "on"; markDirty(); return true; }
  if (k == "ledbri") { ledBri = constrain(v.toInt(), 1, 100); ledOn = true; markDirty(); return true; }
  if (k == "ledcolor") { ledColor = parseHex(v); ledAuto = false; ledOn = true; markDirty(); return true; }
  if (k == "ledrgb") { int a = v.indexOf(','), b = v.indexOf(',', a + 1); if (a < 0 || b < 0) return false;
    ledColor = ((uint32_t)constrain(v.substring(0, a).toInt(), 0, 255) << 16) | ((uint32_t)constrain(v.substring(a + 1, b).toInt(), 0, 255) << 8) | (uint32_t)constrain(v.substring(b + 1).toInt(), 0, 255);
    ledAuto = false; ledOn = true; markDirty(); return true; }
  if (k == "ledauto") { ledAuto = v == "1"; markDirty(); return true; }
  if (k == "otapw") { int c = v.indexOf('|'); if (c < 0 || v.substring(0, c) != otaPw || v.length() - c - 1 < 4) return false; otaPw = v.substring(c + 1); markDirty(); return true; }
  if (k == "alock") { aromaLock = v == "1" || v == "ON" || v == "on"; if (aromaLock) { if (testCh >= 0 && !testSolo) { allPumpsOff(); testCh = -1; } if (testCh < 0) stopDosing(); } markDirty(); mqttStateDirty = true; return true; }
  if (k == "statusled") { statusLed = v == "1" || v == "ON" || v == "on"; markDirty(); return true; }
  if (k == "logo") { logoOn = v == "1" || v == "ON" || v == "on"; markDirty(); return true; }
  if (k == "logobri") { logoBri = constrain(v.toInt(), 1, 100); logoOn = true; markDirty(); return true; }
  if (k == "timer") { int m = v.toInt(); timerOffAt = m > 0 ? millis() + (uint32_t)m * 60000UL : 0; if (m > 0) setPower(true); mqttStateDirty = true; return true; }
  if (k == "boost") { int m = v.toInt(); if (m > 0) { if (boostSaved < 0) boostSaved = intensity; intensity = 100; boostUntil = millis() + (uint32_t)m * 60000UL; setPower(true); } else if (boostSaved >= 0) { intensity = boostSaved; boostSaved = -1; boostUntil = 0; } markDirty(); return true; }
  if (k == "name") { devName = clean(v); markDirty(); mqttDiscoveryDirty = true; return true; }
  if (k == "room") { room = clean(v); markDirty(); return true; }
  if (k.startsWith("ledgroup") && k.length() == 9 && k[8] >= '1' && k[8] <= '4') {
    int s = k[8] - '1';
    if (!ledGroups[s].parse(v.c_str(), ledN)) return false;
    // Eine Einzelposition für ältere Varianten beibehalten.
    if (!ledGroups[s].has(ledPos[s])) ledPos[s] = v.toInt();
    markDirty(); return true;
  }
  if (k.startsWith("ledpos") && k.length() == 7 && k[6] >= '1' && k[6] <= '4') {
    int s = k[6] - '1';
    ledPos[s] = constrain(v.toInt(), 0, ledN - 1);
    ledGroups[s] = {};
    ledGroups[s].add(ledPos[s]);
    markDirty(); return true;
  }
  if (k == "ledcheck" && v.length() && v[0] >= '0' && v[0] <= '3') {
    if (power && ledOn && ledFx == FX_SLOTS && curCh < 0) {
      int s = v[0] - '0';
      if (v.length() == 1) ledPreview = ledGroups[s];
      else if (v[1] != ':' || !ledPreview.parse(v.c_str() + 2, ledN)) return false;
      slotLight.preview(s, millis()); ledDirty = true;
    }
    return true;
  }
  if (k == "ledfx") { ledFx = constrain(v.toInt(), 0, FX_SLOTS); markDirty(); return true; }
  if (k == "ledfxname") { for (int i = 0; i < FX_COUNT; i++) if (v == FX_NAMES[i]) { ledFx = i; ledOn = true; markDirty(); return true; } return false; }
  if (k == "ledc2") { ledColor2 = parseHex(v); markDirty(); return true; }
  if (k == "leddir") { ledDir = v == "1"; markDirty(); return true; }
  if (k == "ledstart") { ledStart = constrain(v.toInt(), 0, 149); markDirty(); return true; }
  if (k == "ledfade") { ledFade = v == "1"; markDirty(); return true; }
  if (k == "ledspd") { ledSpd = constrain(v.toInt(), 1, 100); markDirty(); return true; }
  if (k == "ledn") { int n = constrain(v.toInt(), 1, 150); if (n != ledN) { strip.updateLength(150); strip.clear(); strip.show(); strip.updateLength(n); ledN = n; } markDirty(); return true; }
  if (k == "touchth") { touchTh = constrain(v.toInt(), 1, 50); markDirty(); return true; }
  return false;
}

// ---------------------------------------------------------------- JSON-Status
// ---------------------------------------------------------------- NFC
#if NFC_ENABLED
MFRC522 *nfcR[4] = {nullptr, nullptr, nullptr, nullptr};
bool     nfcOk[4] = {false, false, false, false};
String   nfcUid[4];                       // Aufkleber, der gerade aufliegt ("" = keiner)
uint8_t  nfcMiss[4] = {0, 0, 0, 0};
bool     nfcBootDone[4] = {false, false, false, false};
uint8_t  nfcVer[4] = {0, 0, 0, 0};          // Chip-Version (Diagnose: 0x91/0x92 = echt, 0x88/0x12 = Nachbau)
uint16_t nfcSeen[4] = {0, 0, 0, 0};         // Anzahl Antworten von Karten seit Start
int8_t   nfcLast[4] = {-1, -1, -1, -1};     // letzter Statuscode der Kartensuche
uint32_t nfcNext = 0, nfcRetry = 0; int nfcIdx = -1;

String nfcKey(const String &uid) { return uid.substring(0, 15); }
String nfcLookup(const String &uid) { Preferences p; p.begin("nfc", true); String v = p.getString(nfcKey(uid).c_str(), ""); p.end(); return v; }
void nfcApply(int i, const String &v) {   // gespeichert als "duft|Name|RRGGBB"
  int a = v.indexOf('|'), b = v.indexOf('|', a + 1); if (a < 0 || b < 0) return;
  String sc = v.substring(0, a);
  if (chMissing[i]) { chMissing[i] = false; markDirty(); }
  if (ch[i].scent == sc) return;
  ch[i].scent = sc; ch[i].name = v.substring(a + 1, b); ch[i].color = parseHex(v.substring(b + 1));
  mqttDiscoveryDirty = true; markDirty();
  Serial.printf("NFC Platz %d: %s\n", i + 1, sc.c_str());
}
void nfcSetEmpty(int i, const char *label) {   // Platz leer bzw. Aufkleber unbekannt
  if (chMissing[i] && ch[i].scent.length() == 0 && ch[i].name == label) return;
  chMissing[i] = true; ch[i].scent = ""; ch[i].name = label;
  mqttDiscoveryDirty = true; markDirty();
  Serial.printf("NFC Platz %d: %s\n", i + 1, label);
}
bool nfcProbe(int i) {
  nfcR[i]->PCD_Init();
  byte v = nfcR[i]->PCD_ReadRegister(MFRC522::VersionReg);
  nfcVer[i] = v;
  nfcOk[i] = (v != 0x00 && v != 0xFF);
  if (nfcOk[i]) nfcR[i]->PCD_SetAntennaGain(MFRC522::RxGain_max);   // durch den Flaschenboden lesen
  return nfcOk[i];
}
void nfcInit() {
  pinMode(NFC_RST, OUTPUT); digitalWrite(NFC_RST, HIGH);
  for (int i = 0; i < 4; i++) if (NFC_SS[i] >= 0) { pinMode(NFC_SS[i], OUTPUT); digitalWrite(NFC_SS[i], HIGH); }
  SPI.begin(NFC_SCK, NFC_MISO, NFC_MOSI);
  delay(50);
  for (int i = 0; i < 4; i++) {
    if (NFC_SS[i] < 0) continue;
    nfcR[i] = new MFRC522(NFC_SS[i], NFC_RST);
    Serial.printf("NFC-Leser %d: %s\n", i + 1, nfcProbe(i) ? "gefunden" : "nicht gefunden");
  }
}
bool nfcRead(int i, MFRC522 *r, String &uid) {
  byte atqa[2]; byte sz = sizeof(atqa);
  MFRC522::StatusCode s = r->PICC_WakeupA(atqa, &sz);
  nfcLast[i] = (int8_t)s;
  if (s == MFRC522::STATUS_OK || s == MFRC522::STATUS_COLLISION) nfcSeen[i]++;
  if (s != MFRC522::STATUS_OK && s != MFRC522::STATUS_COLLISION) return false;
  if (!r->PICC_ReadCardSerial()) return false;
  uid = ""; char h[3];
  for (byte k = 0; k < r->uid.size; k++) { snprintf(h, sizeof(h), "%02X", r->uid.uidByte[k]); uid += h; }
  r->PICC_HaltA();
  return uid.length() > 0;
}
void nfcLoop() {
  uint32_t now = millis();
  if ((int32_t)(now - nfcNext) < 0) return;
  nfcNext = now + 150;                    // je Aufruf ein Leser, reihum
  for (int n = 0; n < 4; n++) { nfcIdx = (nfcIdx + 1) % 4; if (nfcR[nfcIdx]) break; }
  int i = nfcIdx; if (i < 0 || !nfcR[i]) return;
  if (!nfcOk[i]) { if (now - nfcRetry > 5000) { nfcRetry = now; nfcProbe(i); } return; }
  String uid;
  if (nfcRead(i, nfcR[i], uid)) {
    nfcMiss[i] = 0; nfcBootDone[i] = true;
    if (uid != nfcUid[i]) {
      nfcUid[i] = uid; mqttStateDirty = true;
      Serial.printf("NFC Platz %d: Aufkleber %s\n", i + 1, uid.c_str());
      String v = nfcLookup(uid);
      if (v.length()) nfcApply(i, v); else nfcSetEmpty(i, "unbekannt");
    }
  } else if ((nfcUid[i].length() || !nfcBootDone[i]) && ++nfcMiss[i] >= 6) {   // ca. 3 s nichts = keine Flasche
    nfcUid[i] = ""; nfcMiss[i] = 0; nfcBootDone[i] = true; mqttStateDirty = true;
    if (nfcR[i]->PCD_ReadRegister(MFRC522::VersionReg) == 0x00) nfcOk[i] = false;
    else nfcSetEmpty(i, "leer");
  }
}
#endif

String stateJson() {
  String j; j.reserve(2600);
  uint32_t now = millis();
  j += "{\"fw\":\"" FW_VERSION "\",\"id\":\"" + devId + "\",\"name\":\"" + jsonEsc(devName) + "\",\"room\":\"" + jsonEsc(room) + "\",\"host\":\"" + jsonEsc(hostName) + "\"";
  j += ",\"power\":" + String(power ? "true" : "false") + ",\"intensity\":" + String(intensity);
  j += ",\"mix\":["; for (int i = 0; i < 4; i++) { if (i) j += ","; j += String(ch[i].mix, 1); } j += "]";
  j += ",\"scene\":" + String(activeScene) + ",\"cycle\":" + String(cycleSec) + ",\"maxduty\":" + String(maxDutyPct);
  j += ",\"quiet\":" + String(quiet ? "true" : "false") + ",\"fan\":" + String(fanSpeed);
  j += ",\"led\":{\"on\":" + String(ledOn ? "true" : "false") + ",\"bri\":" + String(ledBri) + ",\"color\":\"" + hex6(ledColor) + "\",\"auto\":" + String(ledAuto ? "true" : "false") + ",\"fx\":" + String(ledFx) + ",\"spd\":" + String(ledSpd) + ",\"c2\":\"" + hex6(ledColor2) + "\",\"dir\":" + String(ledDir ? 1 : 0) + ",\"start\":" + String(ledStart) + ",\"fade\":" + String(ledFade ? "true" : "false");
  j += ",\"pos\":[" + String(ledPos[0]) + "," + String(ledPos[1]) + "," + String(ledPos[2]) + "," + String(ledPos[3]) + "],\"groups\":[";
  for (int s = 0; s < 4; ++s) {
    j += s ? ",[" : "[";
    bool first = true;
    for (int p = 0; p < ledN; ++p) if (ledGroups[s].has(p)) {
      if (!first) j += ',';
      j += String(p); first = false;
    }
    j += ']';
  }
  j += "]}";
  j += ",\"logo\":{\"on\":" + String(logoOn ? "true" : "false") + ",\"bri\":" + String(logoBri) + ",\"rgb\":\"" + hex6(logoRGB.load()) + "\"}";
  j += ",\"timer\":" + String(timerOffAt ? (int)((timerOffAt - now) / 1000) : 0);
  j += ",\"boost\":" + String(boostUntil && boostSaved >= 0 ? (int)((boostUntil - now) / 1000) : 0);
  struct tm t; char tb[8] = "--:--"; if (getLocalTime(&t, 0)) strftime(tb, sizeof(tb), "%H:%M", &t);
  j += ",\"time\":\"" + String(tb) + "\",\"ap\":" + String(apMode ? "true" : "false");
  j += ",\"ip\":\"" + (apMode ? WiFi.softAPIP().toString() : WiFi.localIP().toString()) + "\",\"rssi\":" + String(apMode ? 0 : WiFi.RSSI());
  j += ",\"ssid\":\"" + jsonEsc(wifiSsid) + "\",\"ssid2\":\"" + jsonEsc(wifiSsid2) + "\",\"wifiused\":" + String(apMode ? 0 : wifiUsed);
  j += ",\"mqtt\":{\"en\":" + String(mqttEn ? "true" : "false") + ",\"host\":\"" + jsonEsc(mqttHost) + "\",\"port\":" + String(mqttPort) + ",\"user\":\"" + jsonEsc(mqttUser) + "\",\"connected\":" + String(mqtt.connected() ? "true" : "false") + "}";
  j += ",\"upd\":{\"latest\":\"" + jsonEsc(updLatest) + "\",\"notes\":\"" + jsonEsc(updNotes) + "\",\"state\":\"" + jsonEsc(updState) + "\"}";
  j += ",\"alock\":" + String(aromaLock ? "true" : "false") + ",\"solo\":" + String(testSolo ? "true" : "false");
  j += ",\"fanhz\":" + String(fanHz) + ",\"fanover\":" + String(fanOverSec) + ",\"fanen\":" + String(fanEn ? "true" : "false") + ",\"mesh\":" + String(ATOMIZER_MESH ? "true" : "false");
  j += ",\"fanOut\":" + String(fanOutPct) + ",\"fanTest\":" + String(fanTestEnd && (int32_t)(fanTestEnd - now) > 0 ? (int)((fanTestEnd - now + 999) / 1000) : 0);
  j += ",\"pins\":{\"ch\":[" + String(PUMP_PINS[0]) + "," + String(PUMP_PINS[1]) + "," + String(PUMP_PINS[2]) + "," + String(PUMP_PINS[3]) + "],\"fan\":" + String(FAN_PWR_PIN) + ",\"fanHz\":" + String(fanHz) + ",\"led\":" + String(LED_PIN) + ",\"logo\":" + String(LOGO_PIN)
    + ",\"touch\":[" + String(TOUCH_PINS[0]) + "," + String(TOUCH_PINS[1]) + "," + String(TOUCH_PINS[2]) + "]"
#if NFC_ENABLED
    + ",\"nfc\":{\"sck\":" + String(NFC_SCK) + ",\"mosi\":" + String(NFC_MOSI) + ",\"miso\":" + String(NFC_MISO) + ",\"rst\":" + String(NFC_RST) + ",\"ss\":[" + String((int)NFC_SS[0]) + "," + String((int)NFC_SS[1]) + "," + String((int)NFC_SS[2]) + "," + String((int)NFC_SS[3]) + "]}"
#endif
    + "}";
  j += ",\"ledn\":" + String(ledN) + ",\"statusled\":" + String(statusLed ? "true" : "false");
  j += ",\"touchth\":" + String(touchTh) + ",\"touch\":[";
  for (int p = 0; p < 3; p++) { if (p) j += ","; j += String((float)tRaw[p] / max(tBase[p], 1.0f) * 100.0f - 100.0f, 1); } j += "]";
  j += ",\"ch\":[";
  for (int i = 0; i < 4; i++) {
    if (i) j += ",";
    j += "{\"name\":\"" + jsonEsc(ch[i].name) + "\",\"color\":\"" + hex6(ch[i].color) + "\",\"cap\":" + String(ch[i].capMl, 1) + ",\"flow\":" + String(ch[i].flowMlH, 2) + ",\"str\":" + String(ch[i].strength, 2) + ",\"used\":" + String(ch[i].usedMl, 2) + ",\"level\":" + String(levelPct(i), 1) + ",\"scent\":\"" + jsonEsc(ch[i].scent) + "\",\"occ\":" + String(slotOccupied(i) ? "true" : "false") + "}";
  }
  j += "],\"active\":" + String(curCh) + ",\"test\":" + String(testCh) + ",\"testLeft\":" + String(testCh >= 0 ? (int)((testEnd - now) / 1000) : 0);
  j += ",\"uptime\":" + String(now / 1000) + ",\"detect\":\"" SCENT_DETECT "\"";
#if NFC_ENABLED
  j += ",\"nfc\":[";
  for (int i = 0; i < 4; i++) {
    if (i) j += ",";
    char vb[5]; snprintf(vb, sizeof(vb), "%02X", nfcVer[i]);
    j += "{\"ok\":" + String(nfcOk[i] ? "true" : "false") + ",\"ver\":\"" + vb + "\",\"seen\":" + String(nfcSeen[i]) + ",\"st\":" + String(nfcLast[i]) + ",\"uid\":\"" + nfcUid[i] + "\",\"known\":" + String(nfcUid[i].length() && nfcLookup(nfcUid[i]).length() ? "true" : "false") + "}";
  }
  j += "]";
#endif
  j += ",\"scenes\":\"" + jsonEsc(scenesStr) + "\",\"sched\":\"" + jsonEsc(schedStr) + "\"}";
  return j;
}

// ---------------------------------------------------------------- HTTP
bool otaOk = false;
void cors() { if (mqttResp) return; server.sendHeader("Access-Control-Allow-Origin", "*"); server.sendHeader("Access-Control-Allow-Headers", "Content-Type"); server.sendHeader("Access-Control-Allow-Methods", "GET,POST,OPTIONS"); }
void sendState() { if (mqttResp) { *mqttResp = stateJson(); mqttCode = 200; return; } cors(); server.sendHeader("Cache-Control", "no-store"); server.send(200, "application/json", stateJson()); }
void sendErr(const char *m) { if (mqttResp) { *mqttResp = String("{\"error\":\"") + m + "\"}"; mqttCode = 400; return; } cors(); server.send(400, "application/json", String("{\"error\":\"") + m + "\"}"); }

void setupHttp() {
  server.on("/", HTTP_GET, []() {
    server.sendHeader("Content-Encoding", "gzip"); server.sendHeader("Cache-Control", "no-cache");
    server.send_P(200, "text/html", (const char *)APP_HTML_GZ, APP_HTML_GZ_LEN);
  });
  server.on("/klassisch", HTTP_GET, []() {
    server.sendHeader("Content-Encoding", "gzip"); server.sendHeader("Cache-Control", "no-cache");
    server.send_P(200, "text/html", (const char *)APP_CLASSIC_GZ, APP_CLASSIC_GZ_LEN);
  });
  server.on("/icon.png", HTTP_GET, []() { server.sendHeader("Cache-Control", "max-age=604800"); server.send_P(200, "image/png", (const char *)APP_ICON_PNG, APP_ICON_PNG_LEN); });
  // Firmware-Update im Browser: valora.local/update (Passwort = OTA_PASSWORD)
  server.on("/update", HTTP_GET, []() {
    server.send(200, "text/html; charset=utf-8",
      "<meta name=viewport content='width=device-width,initial-scale=1'><body style='font:17px -apple-system,sans-serif;padding:24px;max-width:460px;background:#111;color:#eee'>"
      "<h2>Valora Firmware-Update</h2><p style='color:#aaa'>Aktuell: " FW_VERSION "</p>"
      "<p>Datei (.bin)<br><input id=f type=file accept='.bin' style='margin:8px 0 16px'></p>"
      "<p>Passwort<br><input id=p type=password style='width:100%;font-size:17px;padding:8px;margin:8px 0 16px'></p>"
      "<button id=b style='width:100%;font-size:17px;padding:12px' onclick='go()'>Hochladen</button><p id=s></p>"
      "<script>function go(){var f=document.getElementById('f').files[0],s=document.getElementById('s');if(!f){s.textContent='Bitte Datei wählen';return}"
      "var d=new FormData();d.append('firmware',f);var x=new XMLHttpRequest();x.open('POST','/update?pw='+encodeURIComponent(document.getElementById('p').value));"
      "x.upload.onprogress=function(e){s.textContent='Lädt… '+Math.round(e.loaded/e.total*100)+' %'};"
      "x.onload=function(){s.textContent=x.responseText};x.onerror=function(){s.textContent='Verbindung unterbrochen'};x.send(d)}</script>");
  });
  server.on("/update", HTTP_POST, []() {
    bool ok = otaOk && !Update.hasError();
    server.send(ok ? 200 : 400, "text/plain; charset=utf-8", ok ? "Fertig! Valora startet neu \xe2\x80\x93 in 20 s neu laden." : (otaOk ? "Fehler beim Schreiben." : "Falsches Passwort."));
    if (ok) { delay(800); ESP.restart(); }
  }, []() {
    HTTPUpload &up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
      otaOk = server.arg("pw") == otaPw;
      if (otaOk) { allPumpsOff(); otaOk = Update.begin(UPDATE_SIZE_UNKNOWN); }
    } else if (up.status == UPLOAD_FILE_WRITE && otaOk) {
      if (Update.write(up.buf, up.currentSize) != up.currentSize) otaOk = false;
    } else if (up.status == UPLOAD_FILE_END && otaOk) {
      otaOk = Update.end(true);
    } else if (up.status == UPLOAD_FILE_ABORTED) { Update.abort(); otaOk = false; }
  });
  server.on("/api/update/check", HTTP_POST, []() { updCheckReq = true; updState = "checking"; sendState(); });
  server.on("/api/update/install", HTTP_POST, []() { if (updLatest.length() && verNewer(updLatest, FW_VERSION)) { updInstallReq = true; updState = "downloading"; } sendState(); });
  server.on("/api/state", HTTP_GET, sendState);
  server.on("/api/set", HTTP_ANY, []() {
    for (int i = 0; i < server.args(); i++) { String n = server.argName(i); if (n != "plain" && !applySetting(n, server.arg(i)) && n == "otapw") return sendErr("Passwort falsch"); }
    sendState();
  });
  server.on("/api/scenes", HTTP_POST, []() {
    String d = server.arg("data"); d.replace("\r", ""); if (d.length() > 3000) return sendErr("zu lang");
    scenesStr = d; if (activeScene >= sceneCount()) activeScene = -1; markDirty(); mqttDiscoveryDirty = true; sendState();
  });
  server.on("/api/sched", HTTP_POST, []() {
    String d = server.arg("data"); if (d.length() > 1500) return sendErr("zu lang");
    schedStr = d; markDirty(); sendState();
  });
  server.on("/api/channel", HTTP_POST, []() {
    int i = server.arg("ch").toInt(); if (i < 0 || i > 3) return sendErr("ch");
    if (server.hasArg("name")) { ch[i].name = clean(server.arg("name")); mqttDiscoveryDirty = true; }
    if (server.hasArg("color")) ch[i].color = parseHex(server.arg("color"));
    if (server.hasArg("cap")) ch[i].capMl = constrain(server.arg("cap").toFloat(), 1, 500);
    if (server.hasArg("flow")) ch[i].flowMlH = constrain(server.arg("flow").toFloat(), 0.05, 50);
    if (server.hasArg("str")) ch[i].strength = constrain(server.arg("str").toFloat(), 0.1, 5);
    if (server.hasArg("scent")) { ch[i].scent = clean(server.arg("scent"), 16); chMissing[i] = false; mqttDiscoveryDirty = true; }
    markDirty(); sendState();
  });
#if NFC_ENABLED
  server.on("/api/nfc/learn", HTTP_POST, []() {   // Aufkleber auf Platz ch mit Duft verknüpfen
    int i = server.arg("ch").toInt(); if (i < 0 || i > 3) return sendErr("ch");
    if (!nfcUid[i].length()) return sendErr("kein Aufkleber");
    String sc = clean(server.arg("scent"), 16);
    Preferences p; p.begin("nfc", false);
    if (sc.length()) {
      String v = sc + "|" + clean(server.arg("name")) + "|" + clean(server.arg("color"), 6);
      p.putString(nfcKey(nfcUid[i]).c_str(), v); p.end();
      ch[i].scent = ""; nfcApply(i, v);
    } else { p.remove(nfcKey(nfcUid[i]).c_str()); p.end(); }
    sendState();
  });
#endif
  server.on("/api/refill", HTTP_POST, []() { int i = server.arg("ch").toInt(); if (i < 0 || i > 3) return sendErr("ch"); ch[i].usedMl = 0; markDirty(); sendState(); });
  server.on("/api/test", HTTP_POST, []() {
    int i = server.arg("ch").toInt(); int s = constrain(server.arg("sec").toInt(), 1, MAX_TEST_S);
    if (i < 0 || i > 3) { if (testCh >= 0) testEnd = millis(); return sendState(); }
    bool solo = server.arg("solo") == "1";
    if (aromaLock && !solo) return sendErr("Aromatisierung gesperrt");
    if (!solo && !slotOccupied(i)) return sendErr("Platz ist frei – nur im Testmodus");
    testSolo = solo;
    if (testCh >= 0 && testCh != i) { ch[testCh].usedMl += (millis() - testStart) / 3600000.0f * ch[testCh].flowMlH; }
    stopDosing(); testCh = i; testStart = millis(); testEnd = millis() + (uint32_t)s * 1000UL; sendState();
  });
  server.on("/api/fantest", HTTP_POST, []() {      // Lüfter einzeln: sec=0 stoppt, pct=20..100
    int s = constrain(server.arg("sec").toInt(), 0, MAX_TEST_S);
    fanTestPct = server.hasArg("pct") ? constrain(server.arg("pct").toInt(), 20, 100) : fanSpeed;
    fanTestEnd = s > 0 ? ((millis() + (uint32_t)s * 1000UL) | 1) : 0;
    if (!s) lastPulseEnd = millis() - (uint32_t)fanOverSec * 1000UL;
    sendState();
  });
  server.on("/api/stopall", HTTP_POST, []() {      // Testmodus: alles aus
    if (testCh >= 0) testEnd = millis();
    testSolo = true; fanTestEnd = 0; lastPulseEnd = millis() - (uint32_t)fanOverSec * 1000UL;
    sendState();
  });
  server.on("/wifi", HTTP_ANY, []() {
    if (server.method() == HTTP_POST && server.arg("ssid").length()) {
      prefs.begin("valora", false); prefs.putString("ws", server.arg("ssid")); prefs.putString("wp", server.arg("pass"));
      if (server.hasArg("ssid2")) { prefs.putString("ws2", server.arg("ssid2")); prefs.putString("wp2", server.arg("ssid2").length() ? server.arg("pass2") : ""); }
      prefs.end();
      server.send(200, "text/html; charset=utf-8", "<meta name=viewport content='width=device-width'><body style='font:18px sans-serif;padding:24px'><h2>Gespeichert</h2>Valora startet neu. Verbinde dich wieder mit deinem WLAN und öffne <b>http://valora.local</b>");
      delay(800); ESP.restart(); return;
    }
    String h = "<meta name=viewport content='width=device-width,initial-scale=1'><body style='font:18px sans-serif;padding:24px;max-width:420px'><h2>Valora WLAN</h2><form method=post action=/wifi>"
               "Netzwerk (SSID)<br><input name=ssid value='" + wifiSsid + "' style='width:100%;font-size:18px;padding:8px;margin:6px 0 14px'><br>"
               "Passwort<br><input name=pass type=password style='width:100%;font-size:18px;padding:8px;margin:6px 0 18px'><br>"
               "<b>Zweites WLAN</b> (z. B. iPhone-Hotspot, optional)<br>Netzwerk<br><input name=ssid2 value='" + wifiSsid2 + "' style='width:100%;font-size:18px;padding:8px;margin:6px 0 14px'><br>"
               "Passwort<br><input name=pass2 type=password style='width:100%;font-size:18px;padding:8px;margin:6px 0 18px'><br>"
               "<button style='width:100%;font-size:18px;padding:12px'>Speichern &amp; neu starten</button></form>";
    server.send(200, "text/html; charset=utf-8", h);
  });
  server.on("/api/wifi", HTTP_POST, []() {
    prefs.begin("valora", false); prefs.putString("ws", server.arg("ssid"));
    if (server.arg("pass") != "********") prefs.putString("wp", server.arg("pass"));       // ******** = unverändert
    if (server.hasArg("ssid2")) {
      prefs.putString("ws2", server.arg("ssid2"));
      if (server.arg("ssid2").length() == 0) prefs.putString("wp2", "");
      else if (server.arg("pass2") != "********") prefs.putString("wp2", server.arg("pass2"));
    }
    if (server.hasArg("host") && server.arg("host").length()) prefs.putString("hn", clean(server.arg("host"), 20));
    prefs.end();
    cors(); server.send(200, "application/json", "{\"ok\":true,\"restart\":true}"); delay(600); ESP.restart();
  });
  server.on("/api/mqtt", HTTP_POST, []() {
    prefs.begin("valora", false); prefs.putBool("me", server.arg("en") == "1"); prefs.putString("mh", server.arg("host"));
    prefs.putInt("mp", server.hasArg("port") ? server.arg("port").toInt() : 1883); prefs.putString("mu", server.arg("user"));
    if (server.hasArg("pass") && server.arg("pass") != "********") prefs.putString("mw", server.arg("pass"));
    prefs.end(); cors(); server.send(200, "application/json", "{\"ok\":true,\"restart\":true}"); delay(600); ESP.restart();
  });
  server.on("/api/restart", HTTP_POST, []() { savePrefs(); cors(); server.send(200, "application/json", "{\"ok\":true}"); delay(400); ESP.restart(); });
  server.onNotFound([]() {
    if (server.method() == HTTP_OPTIONS) { cors(); server.send(204); return; }
    if (apMode) { server.sendHeader("Location", "http://192.168.4.1/"); server.send(302, "text/plain", ""); return; }
    server.send(404, "text/plain", "not found");
  });
  server.begin();
}

// ---------------------------------------------------------------- MQTT / Home Assistant
String baseT() { return "valora/" + devId; }
String devJson() { return "\"dev\":{\"ids\":[\"" + devId + "\"],\"name\":\"" + jsonEsc(devName) + "\",\"mf\":\"Valora\",\"mdl\":\"Prototyp v0.1\",\"sw\":\"" FW_VERSION "\"},\"avty_t\":\"" + baseT() + "/status\""; }
void pubCfg(const String &comp, const String &obj, const String &body) {
  String topic = "homeassistant/" + comp + "/" + devId + "/" + obj + "/config";
  String p = "{\"uniq_id\":\"" + devId + "_" + obj + "\",\"obj_id\":\"" + devId + "_" + obj + "\"," + body + "," + devJson() + "}";
  mqtt.publish(topic.c_str(), p.c_str(), true);
}
void publishDiscovery() {
  String t = baseT(), st = "\"stat_t\":\"" + t + "/state\"";
  pubCfg("switch", "power", "\"name\":\"Duft\",\"ic\":\"mdi:scent\"," + st + ",\"val_tpl\":\"{{ value_json.power }}\",\"cmd_t\":\"" + t + "/set/power\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"stat_on\":\"ON\",\"stat_off\":\"OFF\"");
  pubCfg("number", "intensity", "\"name\":\"Intensität\",\"ic\":\"mdi:weather-windy\"," + st + ",\"val_tpl\":\"{{ value_json.intensity }}\",\"cmd_t\":\"" + t + "/set/intensity\",\"min\":0,\"max\":100,\"step\":5,\"unit_of_meas\":\"%\",\"mode\":\"slider\"");
  pubCfg("number", "timer", "\"name\":\"Timer\",\"ic\":\"mdi:timer-outline\"," + st + ",\"val_tpl\":\"{{ value_json.timer }}\",\"cmd_t\":\"" + t + "/set/timer\",\"min\":0,\"max\":480,\"step\":5,\"unit_of_meas\":\"min\",\"mode\":\"box\"");
  for (int i = 0; i < 4; i++) {
    String n = String(i + 1);
    pubCfg("number", "mix" + n, "\"name\":\"Anteil " + jsonEsc(ch[i].name) + "\",\"ic\":\"mdi:tune-vertical\"," + st + ",\"val_tpl\":\"{{ value_json.m" + n + " }}\",\"cmd_t\":\"" + t + "/set/m" + n + "\",\"min\":0,\"max\":100,\"step\":5,\"unit_of_meas\":\"%\",\"mode\":\"slider\"");
    pubCfg("sensor", "level" + n, "\"name\":\"Füllstand " + jsonEsc(ch[i].name) + "\",\"ic\":\"mdi:bottle-tonic-outline\"," + st + ",\"val_tpl\":\"{{ value_json.l" + n + " }}\",\"unit_of_meas\":\"%\",\"stat_cla\":\"measurement\"");
  }
  String ops = "["; int n = sceneCount();
  for (int i = 0; i < n; i++) { if (i) ops += ","; ops += "\"" + jsonEsc(sceneName(i)) + "\""; }
  if (n == 0) ops += "\"-\"";
  ops += "]";
  pubCfg("select", "scene", "\"name\":\"Szene\",\"ic\":\"mdi:palette\"," + st + ",\"val_tpl\":\"{{ value_json.scene_name }}\",\"cmd_t\":\"" + t + "/set/scene_name\",\"ops\":" + ops);
  pubCfg("light", "led", "\"name\":\"Ambient-Licht\"," + st + ",\"stat_val_tpl\":\"{{ value_json.led }}\",\"cmd_t\":\"" + t + "/set/led\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"bri_cmd_t\":\"" + t + "/set/ledbri\",\"bri_stat_t\":\"" + t + "/state\",\"bri_val_tpl\":\"{{ value_json.ledbri }}\",\"bri_scl\":100,\"rgb_cmd_t\":\"" + t + "/set/ledrgb\",\"rgb_stat_t\":\"" + t + "/state\",\"rgb_val_tpl\":\"{{ value_json.ledrgb }}\",\"fx_cmd_t\":\"" + t + "/set/ledfxname\",\"fx_stat_t\":\"" + t + "/state\",\"fx_val_tpl\":\"{{ value_json.ledfxname }}\",\"fx_list\":" + fxList());
  pubCfg("light", "logo", "\"name\":\"Logo\",\"ic\":\"mdi:alpha-v-box-outline\"," + st + ",\"stat_val_tpl\":\"{{ value_json.logo }}\",\"cmd_t\":\"" + t + "/set/logo\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"bri_cmd_t\":\"" + t + "/set/logobri\",\"bri_stat_t\":\"" + t + "/state\",\"bri_val_tpl\":\"{{ value_json.logobri }}\",\"bri_scl\":100");
  pubCfg("button", "boost", "\"name\":\"Boost 10 min\",\"ic\":\"mdi:rocket-launch-outline\",\"cmd_t\":\"" + t + "/set/boost\",\"pl_prs\":\"10\"");
  mqttDiscoveryDirty = false;
}
void publishState() {
  String sn = activeScene >= 0 ? sceneName(activeScene) : String("");
  String j = "{\"power\":\"" + String(power ? "ON" : "OFF") + "\",\"intensity\":" + String(intensity) + ",\"timer\":" + String(timerOffAt ? (int)((timerOffAt - millis()) / 60000) : 0);
  for (int i = 0; i < 4; i++) j += ",\"m" + String(i + 1) + "\":" + String((int)roundf(ch[i].mix)) + ",\"l" + String(i + 1) + "\":" + String(levelPct(i), 0);
  j += ",\"scene_name\":\"" + jsonEsc(sn) + "\",\"led\":\"" + String(ledOn ? "ON" : "OFF") + "\",\"ledbri\":" + String(ledBri);
  j += ",\"ledfxname\":\"" + String(FX_NAMES[ledFx]) + "\"";
  j += ",\"ledrgb\":\"" + String((ledColor >> 16) & 255) + "," + String((ledColor >> 8) & 255) + "," + String(ledColor & 255) + "\"";
  j += ",\"logo\":\"" + String(logoOn ? "ON" : "OFF") + "\",\"logobri\":" + String(logoBri) + "}";
  mqtt.publish((baseT() + "/state").c_str(), j.c_str(), true);
  mqttStateDirty = false; lastMqttState = millis();
}
void onMqtt(char *topic, byte *payload, unsigned int len) {
  String tp(topic), v; v.reserve(len); for (unsigned i = 0; i < len; i++) v += (char)payload[i];
  int ap = tp.indexOf("/api/");
  if (ap >= 0) {                                   // valora/<id>/api/<pfad>, Nutzlast "<id>\n<form-daten>" -> Antwort auf valora/<id>/resp
    String path = tp.substring(ap + 5), rid = v, body = "";
    int nl = v.indexOf('\n'); if (nl >= 0) { rid = v.substring(0, nl); body = v.substring(nl + 1); }
    static const char *OK_PATHS[] = {"state", "set", "scenes", "sched", "channel", "refill", "nfc/learn", "test", "fantest", "stopall", "update/check", "update/install"};
    bool allowed = false; for (auto x : OK_PATHS) if (path == x) allowed = true;
    if (path == "set" && body.indexOf("otapw=") >= 0) allowed = false;
    String out; mqttCode = 200;
    if (!allowed) { out = "{\"error\":\"Nur direkt am Gerät (valora.local)\"}"; mqttCode = 400; }
    else {
      mqttResp = &out;
      if (!server.runLocal(path == "state" ? HTTP_GET : HTTP_POST, "/api/" + path, body)) { out = "{\"error\":\"unbekannt\"}"; mqttCode = 404; }
      mqttResp = nullptr;
    }
    rid.replace("\"", "");
    String msg = "{\"id\":\"" + rid.substring(0, 40) + "\",\"code\":" + String(mqttCode) + ",\"body\":" + (out.length() ? out : String("null")) + "}";
    mqtt.publish((baseT() + "/resp").c_str(), msg.c_str(), false);
    return;
  }
  int p = tp.indexOf("/set/"); if (p < 0) return;
  String k = tp.substring(p + 5);
  if (k == "power" || k == "led" || k == "logo") applySetting(k, v == "ON" ? "1" : "0");
  else applySetting(k, v);
  mqttStateDirty = true;
}
void mqttLoop() {
  if (!mqttEn || apMode || mqttHost.length() == 0 || WiFi.status() != WL_CONNECTED) return;
  if (!mqtt.connected()) {
    if (curCh >= 0 || testCh >= 0 || millis() - lastMqttTry < 5000) return;
    lastMqttTry = millis();
    String will = baseT() + "/status";
    bool ok = mqttUser.length() ? mqtt.connect(devId.c_str(), mqttUser.c_str(), mqttPass.c_str(), will.c_str(), 0, true, "offline")
                                : mqtt.connect(devId.c_str(), will.c_str(), 0, true, "offline");
    if (!ok) return;
    mqtt.publish(will.c_str(), "online", true);
    mqtt.subscribe((baseT() + "/set/#").c_str());
    mqtt.subscribe((baseT() + "/api/#").c_str());
    mqttDiscoveryDirty = true; mqttStateDirty = true;
  }
  mqtt.loop();
  if (mqttDiscoveryDirty) publishDiscovery();
  if (mqttStateDirty || millis() - lastMqttState > 60000) publishState();
}

// ---------------------------------------------------------------- WLAN
void startAP() {
  apMode = true;
  WiFi.mode(WIFI_AP_STA);                                   // STA nur zum Suchen nach bekannten WLANs
  String ssid = "Valora-Setup-" + devId.substring(devId.length() - 4);
  WiFi.softAP(ssid.c_str(), AP_PASSWORD);
  dns.start(53, "*", WiFi.softAPIP());
  Serial.printf("AP-Modus: %s / %s -> http://192.168.4.1\n", ssid.c_str(), AP_PASSWORD);
}
// Im Betrieb: Ist das WLAN 45 s weg, abwechselnd das andere probieren (blockiert nicht, Dosierung läuft weiter).
void wifiWatch() {
  if (apMode || wifiSsid2.length() == 0) return;
  if (WiFi.status() == WL_CONNECTED) { wifiLostAt = 0; return; }
  uint32_t now = millis();
  if (wifiLostAt == 0) { wifiLostAt = now; return; }
  if (now - wifiLostAt < 45000UL) return;
  wifiUsed = wifiUsed == 1 ? 2 : 1;
  const String &sid = wifiUsed == 1 ? wifiSsid : wifiSsid2, &pw = wifiUsed == 1 ? wifiPass : wifiPass2;
  Serial.printf("WLAN weg, versuche %d: %s\n", wifiUsed, sid.c_str());
  tryingNetwork = true; tryingSince = now;
  WiFi.disconnect(); WiFi.begin(sid.c_str(), pw.c_str());
  wifiLostAt = now;
}
// Im Setup-Modus: jede Minute nach bekannten WLANs suchen und neu starten, sobald eins da ist.
void apWatch() {
  if (!apMode || (wifiSsid.length() == 0 && wifiSsid2.length() == 0)) return;
  int n = WiFi.scanComplete();
  if (n >= 0) {
    for (int i = 0; i < n; i++) { String f = WiFi.SSID(i); if (f.length() && (f == wifiSsid || f == wifiSsid2)) { Serial.println("Bekanntes WLAN gefunden, Neustart"); delay(200); ESP.restart(); } }
    WiFi.scanDelete();
  }
  if (n != WIFI_SCAN_RUNNING && millis() - apScanAt > 60000UL) { apScanAt = millis(); WiFi.scanNetworks(true); }
}
void setupWifi() {
  WiFi.setHostname(hostName.c_str());
  if (wifiSsid.length() == 0) { startAP(); return; }
  WiFi.mode(WIFI_STA);
  for (int pass = 0; pass < 2 && WiFi.status() != WL_CONNECTED; pass++) {      // erst Heim-WLAN, dann zweites WLAN, zweimal
    for (int n = 1; n <= 2 && WiFi.status() != WL_CONNECTED; n++) {
      const String &sid = n == 1 ? wifiSsid : wifiSsid2, &pw = n == 1 ? wifiPass : wifiPass2;
      if (sid.length() == 0) continue;
      Serial.printf("\nWLAN %d: %s", n, sid.c_str());
      logoInput.store(LogoSignal::SEARCH);
      WiFi.begin(sid.c_str(), pw.c_str());
      uint32_t t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < (wifiSsid2.length() ? 12000UL : 20000UL)) { if (!logoTaskStarted) paintLogo(); delay(250); Serial.print('.'); }
      if (WiFi.status() == WL_CONNECTED) wifiUsed = n; else WiFi.disconnect();
    }
  }
  if (WiFi.status() != WL_CONNECTED) { Serial.println("\nWLAN fehlgeschlagen"); startAP(); return; }
  WiFi.setSleep(false);
  Serial.printf("\nWLAN ok: %s  http://%s.local\n", WiFi.localIP().toString().c_str(), hostName.c_str());
  configTzTime(TZ_INFO, "pool.ntp.org", "time.google.com");
  ArduinoOTA.setHostname(hostName.c_str()); ArduinoOTA.setPassword(otaPw.c_str());
  ArduinoOTA.onStart([]() { allPumpsOff(); savePrefs(); });
  ArduinoOTA.begin();
}

// ---------------------------------------------------------------- Cloud-Update von GitHub
// Der Build auf GitHub legt bei jeder neuen Version firmware.bin + version.json als Release ab.
bool verNewer(const String &a, const String &b) {         // a > b ?  ("0.3.10" > "0.3.9")
  int ia = 0, ib = 0;
  for (int part = 0; part < 3; part++) {
    int ja = a.indexOf('.', ia), jb = b.indexOf('.', ib);
    long va = (ja < 0 ? a.substring(ia) : a.substring(ia, ja)).toInt();
    long vb = (jb < 0 ? b.substring(ib) : b.substring(ib, jb)).toInt();
    if (va != vb) return va > vb;
    if (ja < 0 || jb < 0) return ja >= 0 && jb < 0;
    ia = ja + 1; ib = jb + 1;
  }
  return false;
}
String jsonField(const String &j, const char *key) {
  String k = String("\"") + key + "\""; int p = j.indexOf(k); if (p < 0) return "";
  p = j.indexOf(':', p); if (p < 0) return ""; p = j.indexOf('"', p); if (p < 0) return "";
  String out; for (int i = p + 1; i < (int)j.length(); i++) { char c = j[i]; if (c == '\\' && i + 1 < (int)j.length()) { char n = j[++i]; out += (n == 'n') ? ' ' : n; continue; } if (c == '"') break; out += c; }
  return out;
}
void updCheck() {
  updLastCheck = millis();
  WiFiClientSecure cl; cl.setInsecure();                  // TODO: Zertifikatsprüfung
  HTTPClient http; http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS); http.setTimeout(10000);
  if (!http.begin(cl, UPDATE_BASE_URL "/version.json")) { updState = "error: Verbindung"; return; }
  int code = http.GET();
  if (code == 200) {
    String b = http.getString();
    updLatest = jsonField(b, "version"); updNotes = jsonField(b, "notes");
    updState = updLatest.length() ? (verNewer(updLatest, FW_VERSION) ? "available" : "current") : "error: Antwort";
  } else updState = "error: HTTP " + String(code);
  http.end(); mqttStateDirty = true;
}
void updInstall() {
  allPumpsOff(); savePrefs();
  WiFiClientSecure cl; cl.setInsecure();
  httpUpdate.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  httpUpdate.rebootOnUpdate(true);
  t_httpUpdate_return r = httpUpdate.update(cl, UPDATE_BASE_URL "/firmware.bin");
  if (r == HTTP_UPDATE_FAILED) updState = "error: " + httpUpdate.getLastErrorString();
  else if (r == HTTP_UPDATE_NO_UPDATES) updState = "current";
}
void updLoop() {
  if (apMode || WiFi.status() != WL_CONNECTED) return;
  if (updInstallReq) { updInstallReq = false; updInstall(); return; }
  if (curCh >= 0 || testCh >= 0) return;
  if (updCheckReq || (millis() > 60000UL && (updLastCheck == 0 || millis() - updLastCheck > 6UL * 3600000UL))) { updCheckReq = false; updCheck(); }
}

// ---------------------------------------------------------------- Status-LED auf dem Board
void statusLedUpdate() {
  static uint32_t last = 0; static int lastKey = -1;
  uint32_t now = millis();
  if (now - last < 1000 && lastKey >= 0) return;
  last = now;
  uint8_t r = 0, g = 0, b = 0;
  if (statusLed) {
    if (apMode) b = 12;                                   // blau: Setup-Modus
    else if (WiFi.status() != WL_CONNECTED) r = 12;        // rot: kein WLAN
    else g = 8;                                           // grün: alles ok
  }
  int key = (r << 16) | (g << 8) | b;
  if (key == lastKey) return;
  rgbLedWrite(BOARD_RGB_PIN, r, g, b);
  lastKey = key;
}

// ---------------------------------------------------------------- setup / loop
void setup() {
  Serial.begin(115200);
  delay(200);
  uint64_t mac = ESP.getEfuseMac(); char idb[20]; snprintf(idb, sizeof(idb), "valora_%06x", (unsigned)(mac >> 24) & 0xFFFFFF); devId = idb;
  for (int i = 0; i < 4; i++) { ledcAttach(PUMP_PINS[i], PUMP_PWM_FREQ, 8); ledcWrite(PUMP_PINS[i], 0); }
#if FAN_2PIN
  ledcAttach(FAN_PWR_PIN, fanHz, 8); ledcWrite(FAN_PWR_PIN, 0);
#else
  pinMode(FAN_PWR_PIN, OUTPUT); digitalWrite(FAN_PWR_PIN, LOW);
#endif
  ledcAttach(FAN_PWM_PIN, fanHz, 8); fanWrite(false, 0);
  loadPrefs();
  strip.updateLength(ledN);
  strip.begin(); strip.clear(); strip.show();
  logo.begin(); logo.clear(); logo.show();
  touchInit();
#if NFC_ENABLED
  nfcInit();
#endif
  bool wasOn = power; power = false; if (wasOn) setPower(true);   // Zustand nach Stromausfall wiederherstellen
  logoInput.store(wifiSsid.length() ? LogoSignal::SEARCH : LogoSignal::LOST);
  logoTaskStarted = xTaskCreate(logoTask, "valora-logo", 4096, nullptr, 1, nullptr) == pdPASS;
  setupWifi();
  logoUpdate();
  if (!apMode && MDNS.begin(hostName.c_str())) MDNS.addService("http", "tcp", 80);
  setupHttp();
  mqtt.setServer(mqttHost.c_str(), mqttPort); mqtt.setCallback(onMqtt); mqtt.setBufferSize(8192);
  ledDirty = true;
  Serial.println("VALORA bereit.");
}

void loop() {
  uint32_t now = millis();
  if (apMode) { dns.processNextRequest(); apWatch(); if (wifiSsid.length() && now > 600000UL && WiFi.softAPgetStationNum() == 0) ESP.restart(); }  // spätestens alle 10 min neu versuchen, aber nicht während jemand einrichtet
  else { ArduinoOTA.handle(); wifiWatch(); }
  server.handleClient();
  doseLoop();
  touchLoop();
#if NFC_ENABLED
  nfcLoop();
#endif
  ledUpdate();
  logoUpdate();
  statusLedUpdate();
  updLoop();
  scheduleLoop();
  mqttLoop();
  if (timerOffAt && (int32_t)(now - timerOffAt) >= 0) { timerOffAt = 0; setPower(false); }
  if (boostUntil && (int32_t)(now - boostUntil) >= 0) { boostUntil = 0; if (boostSaved >= 0) { intensity = boostSaved; boostSaved = -1; } markDirty(); }
  if (dirty && now - dirtyAt > 3000) savePrefs();
  if (usageDirty && now - lastUsageSave > 300000UL) saveUsageOnly();
}
