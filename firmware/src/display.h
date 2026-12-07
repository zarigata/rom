#pragma once
#include <TFT_eSPI.h>
#include "boards.h"
#include "state.h"

extern TFT_eSPI tft;   // defined in main.cpp

// ---------- shared colors ----------
static uint16_t cBg = TFT_BLACK;
static uint16_t cFg = TFT_WHITE;
static uint16_t cAcc = TFT_CYAN;

#define C_BG  cBg
#define C_FG  cFg
#define C_ACC cAcc

// ---------- primitives ----------
static void drawLabel(const char* label, int x, int y, uint16_t col = TFT_LIGHTGREY) {
  tft.setTextColor(col, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(label, x, y);
}

static void drawValue(const char* value, int x, int y, uint16_t col = TFT_WHITE) {
  tft.setTextColor(col, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(value, x, y);
}

// ---------- pages ----------
static uint8_t page = 0;
static const char* pageNames[] = {"HOME", "TASKS", "TPS", "INFO"};

// HOME: board info + pair status + last update
static void drawHome() {
  tft.fillScreen(C_BG);
  drawLabel("hermes-miniscreen", 8, 8, C_ACC);
  drawLabel("board:", 8, 32);
  drawValue(BOARD_NAME, 80, 32);
  drawLabel("ip:", 8, 56);
  drawValue(netIP(), 80, 56);
  drawLabel("pair:", 8, 80);
  drawValue(netPairCode(), 80, 80);
  drawLabel("paired:", 8, 104);
  drawValue(netPaired() ? "yes" : "no", 80, 104, netPaired() ? TFT_GREEN : TFT_RED);
  drawLabel("last update:", 8, 128);
  char age[24];
  if (g_state.lastUpdateMs) {
    uint32_t s = (millis() - g_state.lastUpdateMs) / 1000UL;
    snprintf(age, sizeof(age), "%lus ago", (unsigned)s);
  } else {
    strcpy(age, "never");
  }
  drawValue(age, 80, 128);
}

// TASKS: to-dos + task list
static void drawTasks() {
  tft.fillScreen(C_BG);
  drawLabel("hermes to-dos", 8, 8, C_ACC);
  char buf[32];
  snprintf(buf, sizeof(buf), "%d", g_state.todos);
  drawLabel("count:", 8, 32);
  drawValue(buf, 80, 32);
  drawLabel("tasks:", 8, 56);
  drawValue(g_state.tasks[0] ? g_state.tasks : "—", 80, 56);
}

// TPS: tokens per second gauge
static void drawTps() {
  tft.fillScreen(C_BG);
  drawLabel("tokens / second", 8, 8, C_ACC);
  char buf[32];
  snprintf(buf, sizeof(buf), "%.1f", g_state.tps);
  drawLabel("tps:", 8, 32);
  drawValue(buf, 80, 32);
  // simple bar: 0..100 tps mapped to width
  int barW = 200;
  int fill = (int)((g_state.tps / 100.0f) * barW);
  if (fill > barW) fill = barW;
  if (fill < 0) fill = 0;
  tft.fillRect(8, 70, barW, 16, TFT_NAVY);
  tft.fillRect(8, 70, fill, 16, C_ACC);
  tft.drawRect(8, 70, barW, 16, TFT_WHITE);
}

// INFO: uptime + runtime
static void drawInfo() {
  tft.fillScreen(C_BG);
  drawLabel("hermes info", 8, 8, C_ACC);
  drawLabel("uptime:", 8, 32);
  drawValue(g_state.uptime[0] ? g_state.uptime : "—", 80, 32);
  drawLabel("fps target:", 8, 56);
  drawValue("60", 80, 56);
}

// status bar (top of every page): pair code + paired indicator
static void drawStatusBar() {
  tft.fillRect(0, 0, TFT_WIDTH, 20, TFT_DARKGREY);
  tft.setTextColor(TFT_WHITE, TFT_DARKGREY);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("pair:", 4, 2);
  tft.drawString(netPairCode(), 48, 2);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(netPaired() ? "linked" : "unlinked", TFT_WIDTH - 4, 2,
                 netPaired() ? TFT_GREEN : TFT_RED);
}

static void drawPage() {
  drawStatusBar();
  switch (page) {
    case 0: drawHome(); break;
    case 1: drawTasks(); break;
    case 2: drawTps(); break;
    case 3: drawInfo(); break;
  }
}

// public API
static void displayInit() {
  tft.init();
  tft.setRotation(0);
  tft.fillScreen(C_BG);
  drawPage();
}

static void displayLoop() {
  // redraw only when state actually changes (ponytail: no timer redraws)
  static uint32_t lastUpd = 0;
  static int lastTodos = -1;
  static float lastTps = -1;
  if (g_state.lastUpdateMs != lastUpd || g_state.todos != lastTodos ||
      (int)(g_state.tps * 10) != (int)(lastTps * 10)) {
    lastUpd = g_state.lastUpdateMs;
    lastTodos = g_state.todos;
    lastTps = g_state.tps;
    drawPage();
  }
  // auto-cycle pages every 10s
  static uint32_t lastSwitch = 0;
  if (millis() - lastSwitch > 10000) {
    page = (page + 1) % 4;
    lastSwitch = millis();
    drawPage();
  }
}
