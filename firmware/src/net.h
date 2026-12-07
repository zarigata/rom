#pragma once
#include "boards.h"

// TFT_eSPI needs TFT_WIDTH/TFT_HEIGHT defined before it is included.
// They come from platformio.ini build_flags (-DTFT_WIDTH=240 -DTFT_HEIGHT=240).
#ifndef TFT_WIDTH
#define TFT_WIDTH 240
#endif
#ifndef TFT_HEIGHT
#define TFT_HEIGHT 240
#endif

#include <FS.h>
#include <ArduinoJson.h>
#include <EEPROM.h>
#if defined(ARDUINO_ARCH_ESP8266)
  #include <ESP8266WiFi.h>
  #include <WiFiUdp.h>
#elif defined(ARDUINO_ARCH_ESP32)
  #include <WiFi.h>
#endif
#include <TFT_eSPI.h>
#include "state.h"

extern TFT_eSPI tft;   // defined in main.cpp

// ---------- pairing ----------
static char pairCode[5] = "0000";  // 4 digits + NUL

static void eepromLoad() {
  EEPROM.begin(128);
  EEPROM.get(0, pairCode);
  if (pairCode[0] < '0' || pairCode[0] > '9' || pairCode[4] != 0) {
    // first boot / corrupted: mint a fresh 4-digit code
    for (int i = 0; i < 4; i++)
      pairCode[i] = char('0' + random(0, 10));
    pairCode[4] = 0;
    EEPROM.put(0, pairCode);
    EEPROM.commit();
  }
}

// ---------- discovery broadcast (device -> hermesd) ----------
static WiFiUDP discoverUdp;
static uint32_t lastDiscoverMs = 0;
static void discoveryBroadcast(const char* ip) {
  if (millis() - lastDiscoverMs < 3000) return;  // at most once per 3s
  lastDiscoverMs = millis();
  discoverUdp.beginPacket("255.255.255.255", 7771);
  StaticJsonDocument<128> doc;
  doc["board"] = BOARD_NAME;
  doc["ip"] = ip;
  doc["pair"] = pairCode;
  doc["paired"] = g_state.paired;
  String out;
  serializeJson(doc, out);
  discoverUdp.write((const uint8_t*)out.c_str(), out.length());
  discoverUdp.endPacket();
  discoverUdp.stop();
}

// ---------- config listener (hermesd -> device) ----------
static WiFiUDP configUdp;
static bool configListening = false;
static void configBegin() {
  configUdp.begin(7770);
  configListening = true;
}

static void applyConfig(JsonDocument& doc) {
  const char* p = doc["p"] | nullptr;
  if (!p || strlen(p) != 4 || strcmp(p, pairCode) != 0) return;  // wrong code: ignore

  uint32_t sender = 0;
#if defined(ARDUINO_ARCH_ESP8266)
  sender = configUdp.remoteIP().v4();
#else
  IPAddress rip = configUdp.remoteIP();
  sender = ((uint32_t)rip[0]) | ((uint32_t)rip[1] << 8) |
           ((uint32_t)rip[2] << 16) | ((uint32_t)rip[3] << 24);
#endif

  if (!g_state.paired) {
    g_state.pairedIP = sender;
    g_state.paired = true;
    strncpy(g_state.pair, p, sizeof(g_state.pair));
  } else if (g_state.pairedIP != sender) {
    return;  // paired host only
  }

  if (doc["todos"].is<int>()) g_state.todos = doc["todos"].as<int>();
  const char* t = doc["tasks"] | nullptr;
  if (t && t[0]) strncpy(g_state.tasks, t, sizeof(g_state.tasks) - 1);
  if (doc["tps"].is<float>() || doc["tps"].is<int>())
    g_state.tps = doc["tps"].as<float>();
  const char* u = doc["uptime"] | nullptr;
  if (u && u[0]) strncpy(g_state.uptime, u, sizeof(g_state.uptime) - 1);

  g_state.lastUpdateMs = millis();
}

static void configLoop() {
  if (!configListening) return;
  int sz = configUdp.parsePacket();
  if (sz > 0) {
    static uint8_t buf[512];
    int rd = configUdp.read(buf, sizeof(buf) - 1);
    if (rd > 0) {
      buf[rd] = 0;
      JsonDocument doc;
      if (!deserializeJson(doc, buf, (size_t)rd)) applyConfig(doc);
    }
  }
}

// ---------- Wi-Fi provisioning ----------
static void startProvisionAP() {
#if defined(ARDUINO_ARCH_ESP8266)
  WiFi.mode(WIFI_AP);
  WiFi.softAP("hermes-miniscreen", "hermes123");
#else
  WiFi.mode(WIFI_AP);
  WiFi.softAP("hermes-miniscreen", "hermes123");
#endif
  IPAddress ap = WiFi.softAPIP();
  strncpy(g_state.ipStr, ap.toString().c_str(), sizeof(g_state.ipStr) - 1);
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("hermes-miniscreen", 8, 8);
  tft.drawString("AP: hermes-miniscreen", 8, 32);
  tft.drawString("Pass: hermes123", 8, 56);
  tft.drawString("Open: http://192.168.4.1", 8, 80);
  tft.drawString("pair: " + String(pairCode), 8, 104);
  uint32_t t0 = millis();
  while (millis() - t0 < 60000UL) {
    if (WiFi.softAPgetStationNum() > 0) t0 = millis();
    delay(10);
  }
  ESP.restart();
}

static bool joinWifi() {
#if defined(ARDUINO_ARCH_ESP8266)
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
#else
  WiFi.mode(WIFI_STA);
#endif
  // no stored credentials yet: provision AP instead of STA
  startProvisionAP();
  return false;  // AP path reboots; never reaches here normally
}

// netLoop: discovery broadcast + config listener, called from main loop
static void netLoop() {
  discoveryBroadcast(g_state.ipStr);
  configLoop();
}

// public API
const char* netPairCode() { return pairCode; }
const char* netIP() { return g_state.ipStr; }
bool netPaired() { return g_state.paired; }
