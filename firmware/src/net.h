// JSON listener + Wi-Fi provisioning for Zarigata ROM.
//
// Protocol (daemon -> device, UDP port 7770): a single compact JSON object.
//   {"p":"<pair code>","s":[["claude","Bash · npm test",1234,0],...],
//    "l":[87,42,"3h12m"],"d":"8 tasks · 2h14m"}
//   s: [agent, task, seconds-elapsed, needsYou(0/1)]
//   l: optional limits [pct5h, pctWeek, window]
//   d: optional daily summary string
// Pairing: first datagram with wrong/no "p" is ignored; the correct 4-digit code
// arms the sender IP (stored in EEPROM) and only that IP is accepted after.
#include <FS.h>              // must precede ESP8266WebServer (fs::FS)
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <time.h>            // configTime + SNTP
#include <ESP8266WebServer.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ArduinoOTA.h>
#include <ArduinoJson.h>
#include <EEPROM.h>
#include "state.h"
#include <TFT_eSPI.h>   // /shot readRect: need the full type (net.h is included before ui.h in main.cpp)
extern TFT_eSPI tft;

static WiFiUDP udp;
static ESP8266WebServer server(80);
static ESP8266HTTPUpdateServer httpUpdater;
static char pairCode[5] = "0000";  // current 4-digit code
static uint32_t pairedIP = 0;      // 0 = not paired
static char ipStr[16] = "";
static uint32_t lastRxMs = 0;

// ---------- EEPROM ----------
// ponytail ceiling: EEPROM.put sectors shift when the sketch grows past the
// old layout boundary — a reflash can hand back garbage and mint a new pair
// code (it did: 9242 -> 1497 on the v0.5 flash). Sync ~/.zarigata.json with
// the code shown on the device page after a reflash. Upgrade path: a magic
// byte + crc guard so a moved sector regenerates exactly once, visibly.
static void newPairCode();   // defined below (pairing section)
struct EepromLayout { char wifi[33]; char wifiPass[65]; uint32_t daemonIP; char pair[5]; };
static EepromLayout ee;

static void eepromLoad() {
  EEPROM.begin(128);
  EEPROM.get(0, ee);
  if (ee.wifi[0] < ' ' || ee.wifi[0] > '~') { ee.wifi[0] = 0; ee.wifi[1] = 0; }
  if (ee.wifiPass[0] < ' ' || ee.wifiPass[0] > '~') { ee.wifiPass[0] = 0; ee.wifiPass[1] = 0; }
  // pair code persists across reboots (pairing survives reflashes like mupli);
  // regenerate only if the field is not 4 digits (first boot / corrupted)
  if (ee.pair[0] < '0' || ee.pair[0] > '9' || ee.pair[4] != 0) { newPairCode(); }
  else snprintf(pairCode, sizeof(pairCode), "%s", ee.pair);
  pairedIP = ee.daemonIP;
}
static void eepromSave() {
  EEPROM.put(0, ee);
  EEPROM.commit();
}

// ---------- Wi-Fi provisioning: web setup page (QR displays link) ----------
static void handleRoot() {
  // Minimal captive-portal style page: pick Wi-Fi + set pair code.
  static const char PAGE[] PROGMEM =
    "<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Zarigata ROM</title><style>body{background:#0A0A0A;color:#E9D8FD;font-family:monospace;"
    "margin:0;padding:24px}input{background:#1A365D;color:#E9D8FD;border:1px solid #6B46C1;padding:10px;"
    "width:100%%;box-sizing:border-box;margin:4px 0 16px}button{background:#6B46C1;color:#fff;border:0;"
    "padding:12px 20px;font-weight:bold;cursor:pointer}</style></head><body>"
    "<h1 style='font-family:sans-serif;text-shadow:0 0 10px #6B46C1'>ZARIGATA ROM</h1>"
    "<form action=/save method=post>"
    "Wi-Fi name (SSID)<input name=ssid maxlength=32>"
    "Wi-Fi password<input type=password name=pass maxlength=64>"
    "<button>Connect</button></form>"
    "<p style='color:#9F7AEA'>root@zarigata:~$ waiting...</p>"
    "<p>daemon pair code: <b>%s</b></p>"
    "<p>"
    "<a href=/focus?go=start>focus 25/5</a> &#183; "
    "<a href=/focus?go=stop>stop focus</a> &#183; "
    "<a href=/discreet>discreet: %s</a> &#183; "
    "<a href=/find>find</a> &#183; "
    "<a href=/demo?min=5>demo 5m</a>"
    "</p>"
    "</body></html>";
  char page[1040];  // template ~1000B with find/demo links; measured, not guessed
  snprintf(page, sizeof(page), PAGE, pairCode, g_state.discreet ? "ON" : "OFF");
  server.send(200, "text/html", page);
}

static void handleSave() {
  String ssid = server.arg("ssid"), pass = server.arg("pass");
  snprintf(ee.wifi, sizeof(ee.wifi), "%s", ssid.c_str());
  snprintf(ee.wifiPass, sizeof(ee.wifiPass), "%s", pass.c_str());
  eepromSave();
  server.send(200, "text/html", "<html><body style='background:#0A0A0A;color:#E9D8FD;font-family:monospace'>"
    "Saving Wi-Fi and rebooting...</body></html>");
  delay(1500);
  ESP.restart();
}

// ---------- web commands (focus/discreet/find/demo): the terminal is our web page ----------
static uint32_t findBlinkUntilMs = 0;   // /find: backlight blink window
static uint32_t demoUntilMs = 0;        // /demo: fake sessions window
static bool demoSeeded = false;

static void handleFind() {
  // blink the whole screen for 6s so you can find the device (esp-mupli find)
  snprintf(g_state.webhookMsg, sizeof(g_state.webhookMsg), "AQUI!");
  g_state.webhookMs = millis();         // full-screen banner takes over
  findBlinkUntilMs = millis() + 6000;   // netLoop blinks the backlight
  server.sendHeader("Location", "/");
  server.send(303);
}

static void handleDemo() {
  // demo mode (esp-mupli /api/demo): fake sessions so the pet shows life
  // without the daemon — showcase / store-display use
  int mins = server.arg("min").toInt();
  if (mins <= 0) mins = 5;
  if (mins > 60) mins = 60;
  demoUntilMs = millis() + (uint32_t)mins * 60000UL;
  server.sendHeader("Location", "/");
  server.send(303);
}

static void handleFocus() {
  String a = server.arg("go");
  if (a == "start") { g_state.focusOn = true; g_state.focusStartMs = millis(); g_state.focusPhase = 0; }
  else if (a == "stop") { g_state.focusOn = false; }
  else if (a == "skip" && g_state.focusOn) {  // advance phase early
    g_state.focusPhase = (g_state.focusPhase + 1) & 7;
    g_state.focusStartMs = millis();
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

static void handleDiscreet() {
  g_state.discreet = !g_state.discreet;
  server.sendHeader("Location", "/");
  server.send(303);
}

// v0.3: state as JSON — end-to-end observability + MCP device_status
static void handleApi() {
  char out[512];
  int n __attribute__((unused)) = snprintf(out, sizeof(out),
    "{\"rom\":\"%s\",\"paired\":%s,\"sessions\":%d,\"petMode\":%d,"
    "\"focusOn\":%s,\"focusPhase\":%u,\"discreet\":%s,\"hasClock\":%s,"
    "\"pc\":[%d,%d],\"crypto\":\"%.24s\",\"webhook\":\"%.24s\"}",
    ROM_VERSION, pairedIP ? "true" : "false", g_state.nSessions,
    (int)g_state.petMode, g_state.focusOn ? "true" : "false",
    g_state.focusPhase, g_state.discreet ? "true" : "false",
    g_state.hasClock ? "true" : "false",
    g_state.pcCpu, g_state.pcRam,
    g_state.hasCrypto ? g_state.cryptoLine : "",
    g_state.webhookMs ? g_state.webhookMsg : "");
  server.send(200, "application/json", out);
}

// v0.4: GET /shot — screen readback as BMP (the agent's eye on the panel).
// 115KB can't be buffered on ESP8266: chunked stream, 8 readRect rows/chunk.
// RGB565 is read MSB-first by TFT_eSPI; BMP wants little-endian -> byte-swap
// per pixel. CS is hardwired GND on this board, so readRect stays selected.
static void handleShot() {
  // BMP: BITMAPFILEHEADER(14) + BITMAPINFOHEADER(40), BI_BITFIELDS masks
  static const uint8_t BMPH[] PROGMEM = {
    0x42,0x4D,                   // "BM"
    0x00,0xE1,0x02,0x00,         // file size (fixed below: hdr+pixels)
    0,0, 0,0, 66,0,0,0,          // reserved, offset
    40,0,0,0,                    // info size
    240,0,0,0, 240,0,0,0,        // w, h (bottom-up)
    1,0, 16,0,                   // planes, bpp
    3,0,0,0,                     // BI_BITFIELDS
    0x00,0xF0,0x00, 0x00,0xE0,0x00, 0x00,0x1F, 0x00,0x00,  // R/G/B masks (565 in BGR order)
    0,0,0,0, 2,0,0,0, 2,0,0,0, 0,0,0,0, 0,0,0,0 };
  uint8_t hdr[54];
  memcpy_P(hdr, BMPH, 54);
  uint32_t total = 54 + 240 * 240 * 2;
  hdr[2] = total & 0xFF; hdr[3] = (total >> 8) & 0xFF; hdr[4] = (total >> 16) & 0xFF; hdr[5] = (total >> 24) & 0xFF;
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "image/bmp", "");
  server.sendContent((const char*)hdr, 54);
  static uint16_t rows[8 * 240], tmp[8 * 240];
  for (int y = 239; y >= 0; y -= 8) {          // BMP bottom-up
    int n = (y < 7) ? y + 1 : 8;               // top chunk may be partial
    tft.readRect(0, y - n + 1, 240, n, tmp);   // fills tmp[0..n) top-down
    // BMP chunk order: bottom row first -> reverse n rows into rows[]
    for (int i = 0; i < n; i++)
      memcpy(rows + i * 240, tmp + (n - 1 - i) * 240, 480);
    for (int i = 0; i < n * 240; i++) rows[i] = (rows[i] >> 8) | (rows[i] << 8);
    server.sendContent((const char*)rows, n * 480);
  }
  server.sendContent("");  // end chunked
}

static void startProvisionAP() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP("ZarigataROM", "zarigata");  // fixed pass; QR/screen shows the AP name
  IPAddress ap = WiFi.softAPIP();
  snprintf(ipStr, sizeof(ipStr), "%s", ap.toString().c_str());
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  httpUpdater.setup(&server, "/update");
  server.begin();
  uint32_t t0 = millis();
  while (millis() - t0 < 60000UL) {  // AP visible 60s then reboots; loop re-opens on next boot
    server.handleClient();
    if (WiFi.softAPgetStationNum() > 0) t0 = millis(); // hold while a phone is connected
    delay(10);
  }
  ESP.restart();
}

static bool joinWifi() {
  if (!ee.wifi[0]) { startProvisionAP(); }
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ee.wifi, ee.wifiPass);
  for (int i = 0; i < 80 && WiFi.status() != WL_CONNECTED; i++) delay(250);  // 20s
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect();   // clean STA down before AP: mixed mode hides the AP
    WiFi.mode(WIFI_OFF);
    startProvisionAP();
  }
  snprintf(ipStr, sizeof(ipStr), "%s", WiFi.localIP().toString().c_str());
  WiFi.setSleepMode(WIFI_NONE_SLEEP);  // modem sleep DROPS inbound UDP unicast (ping 200ms told on it)
  return true;
}

// ---------- pairing code ----------
static void newPairCode() {
  snprintf(pairCode, sizeof(pairCode), "%04d", (int)random(1000, 9999));
}

const char* netPairCode() { return pairCode; }
const char* netIP() { return ipStr; }
bool netPaired() { return pairedIP != 0; }
uint32_t netLastRxMs() { return lastRxMs; }

// ---------- JSON apply ----------
static void applyJson(JsonDocument& doc) {
  AgentState& st = g_state;
  st.nSessions = 0;
  JsonArray s = doc["s"].as<JsonArray>();
  if (!s.isNull()) {
    for (JsonVariant v : s) {
      if (st.nSessions >= AgentState::MAX_SESSIONS) break;
      JsonArray a = v.as<JsonArray>();
      if (a.isNull() || a.size() < 4) continue;
      ZSession& se = st.sessions[st.nSessions++];
      snprintf(se.agent, sizeof(se.agent), "%s", a[0] | "?");
      snprintf(se.task, sizeof(se.task), "%s", a[1] | "");
      se.since = (uint32_t)(a[2] | 0);
      se.needsYou = a[3] | 0;
      se.state = a.size() >= 5 ? constrain((uint8_t)((int)a[4] | 0), 0, 5) : 0;
    }
  }
  st.hasLimits = false;
  JsonArray l = doc["l"].as<JsonArray>();
  if (!l.isNull() && l.size() >= 3) {
    st.hasLimits = true;
    st.limitPct5h = constrain((uint8_t)((int)l[0] | 0), 0, 100);
    st.limitPctWeek = constrain((uint8_t)((int)l[1] | 0), 0, 100);
    snprintf(st.limitWindow, sizeof(st.limitWindow), "%s", l[2] | "");
  }
  st.hasDaily = false;
  const char* d = doc["d"] | (const char*)nullptr;
  if (d && d[0]) { st.hasDaily = true; snprintf(st.dailySummary, sizeof(st.dailySummary), "%s", d); }
  st.lastUpdateMs = millis();

  // remote commands from daemon: focus on/off, discreet toggle-once (daemon sends only on change)
  if (doc["f"].is<int>()) {  // 1 = start, 0 = stop
    bool on = doc["f"].as<int>() != 0;
    if (on != g_state.focusOn) {
      g_state.focusOn = on;
      if (on) { g_state.focusStartMs = millis(); g_state.focusPhase = 0; }
    }
  }
  if (doc["x"].is<int>() && doc["x"].as<int>() != 0) g_state.discreet = !g_state.discreet;

  // v0.3 app feeds
  JsonArray pc = doc["pc"].as<JsonArray>();
  if (!pc.isNull() && pc.size() >= 2) {
    st.hasPc = true;
    st.pcCpu = constrain((uint8_t)((int)pc[0] | 0), 0, 100);
    st.pcRam = constrain((uint8_t)((int)pc[1] | 0), 0, 100);
  }
  const char* c = doc["c"] | (const char*)nullptr;
  if (c && c[0]) { st.hasCrypto = true; snprintf(st.cryptoLine, sizeof(st.cryptoLine), "%s", c); }
  const char* w = doc["w"] | (const char*)nullptr;
  if (w && w[0]) { snprintf(st.webhookMsg, sizeof(st.webhookMsg), "%s", w); st.webhookMs = millis(); }

  // needs-you first (Mupli parity: "o que precisa de você aparece primeiro")
  for (int i = 1; i < st.nSessions; i++)
    for (int j = i; j > 0 && !st.sessions[j-1].needsYou && st.sessions[j].needsYou; j--) {
      ZSession t = st.sessions[j-1]; st.sessions[j-1] = st.sessions[j]; st.sessions[j] = t;
    }

  // pet mode: any needsYou -> ALERT; any session -> WORKING; else idle
  // v0.5: exact hook states drive it — perm/question beat running
  st.petMode = PET_IDLE;
  for (int i = 0; i < st.nSessions; i++) {
    if (st.sessions[i].state == 3 || st.sessions[i].state == 4 ||
        (st.sessions[i].state == 0 && st.sessions[i].needsYou)) {
      st.petMode = PET_ALERT; break;
    }
    if (st.sessions[i].state == 5 && st.nSessions == 1) { st.petMode = PET_IDLE; break; }
    if (st.sessions[i].task[0]) st.petMode = PET_WORKING;
  }
}

static void parsePacket(const uint8_t* buf, size_t len, IPAddress from) {
  if (len < 2) return;
  JsonDocument doc;  // ArduinoJson 7
  if (deserializeJson(doc, buf, len)) return;

  const char* p = doc["p"] | (const char*)nullptr;
  if (pairedIP == 0) {
    if (p && strlen(p) == 4 && strcmp(p, pairCode) == 0) {
      pairedIP = from.v4();  // from is uint32 when compiled with LWIP...
      ee.daemonIP = pairedIP;
      snprintf(ee.pair, sizeof(ee.pair), "%s", pairCode);   // lock the pair code in
      eepromSave();
      applyJson(doc);
    }
    // wrong code: ignored (brute-force of 4 digits over UDP is noisy but possible;
    // ponytail: acceptable ceiling, add lockout if it ever matters)
  } else {
    // paired host may send from any local interface (Mac with en0+en1 to same
    // LAN): accept pair code OR sender IP; pair code gates strangers either way
    IPAddress me = WiFi.localIP();
    bool sameLan = (from[0] == me[0] && from[1] == me[1] && from[2] == me[2]);
    if (from.v4() == pairedIP || (sameLan && p && strlen(p) == 4 && strcmp(p, pairCode) == 0))
      applyJson(doc);
  }
}

void netSetup() {
  randomSeed(micros());
  eepromLoad();   // loads wifi + persisted pair code (or generates a fresh one)
  joinWifi();
  // SNTP: fire-and-forget; hasClock flips true in netLoop once time() is valid
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  udp.begin(7770);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/focus", HTTP_GET, handleFocus);
  server.on("/discreet", HTTP_GET, handleDiscreet);
  server.on("/find", HTTP_GET, handleFind);
  server.on("/demo", HTTP_GET, handleDemo);
  server.on("/api", HTTP_GET, handleApi);
  server.on("/shot", HTTP_GET, handleShot);
  httpUpdater.setup(&server, "/update");  // stock form + .bin upload at /update
  server.begin();
  ArduinoOTA.setHostname("zarigata");
  ArduinoOTA.begin();
}

void netLoop() {
  ArduinoOTA.handle();
  server.handleClient();
  int sz = udp.parsePacket();
  if (sz > 0) {
    static uint8_t buf[1024];
    int rd = udp.read(buf, sizeof(buf) - 1);
    if (rd > 0) { buf[rd] = 0; parsePacket(buf, rd, udp.remoteIP()); }
    lastRxMs = millis();
  }
  // stale: petMode falls back to idle AND sessions clear after 5 min of
  // silence, so the screen honestly shows "awaiting daemon..." instead of
  // frozen rows. limits/daily/crypto/pc stay (history, not presence).
  if (g_state.lastUpdateMs && millis() - g_state.lastUpdateMs > 300000UL) {
    g_state.petMode = PET_IDLE;
    g_state.nSessions = 0;
    g_state.lastUpdateMs = 0;  // one-shot; await next packet to re-arm
  }

  // /demo window: seed showcase sessions when no daemon data is live
  if (demoUntilMs && millis() > demoUntilMs) { demoUntilMs = 0; demoSeeded = false; }
  if (demoUntilMs && !g_state.lastUpdateMs && !demoSeeded) {
    demoSeeded = true;
    const char* names[3] = {"claude", "cursor", "gh"};
    const char* tasks[3] = {"demo", "demo", "PR demo"};
    g_state.nSessions = 3;
    for (int i = 0; i < 3; i++) {
      snprintf(g_state.sessions[i].agent, 10, "%s", names[i]);
      snprintf(g_state.sessions[i].task, 64, "%s", tasks[i]);
      g_state.sessions[i].since = 60 * (i + 1);
      g_state.sessions[i].needsYou = (i == 0);
    }
    g_state.petMode = PET_ALERT;  // needs-you demo: eyes wide
  }
  if (!demoUntilMs && demoSeeded) {  // demo ended: clear the seeds
    demoSeeded = false;
    if (g_state.nSessions == 3 && !strcmp(g_state.sessions[0].task, "demo")) {
      g_state.nSessions = 0;
      g_state.petMode = PET_IDLE;
    }
  }

  // /find window: blink backlight ~1Hz (active-low: LOW=on)
  if (findBlinkUntilMs) {
    if (millis() > findBlinkUntilMs) {
      findBlinkUntilMs = 0;
      setBacklightBrightness(g_state.night ? 40 : 100);   // restore current level
    } else {
      setBacklightBrightness(((millis() / 600) & 1) ? 0 : 100);
    }
  }

  // SNTP: capture epoch once valid (time() returns >0 after first sync)
  if (!g_state.hasClock) {
    time_t now = time(nullptr);
    if (now > 1600000000) {  // sanity: post-2020
      g_state.clockEpoch = (uint32_t)now;
      g_state.clockSetMs = millis();
      g_state.hasClock = true;
    }
  }
}
