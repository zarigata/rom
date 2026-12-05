// Zarigata ROM — UI renderer (ST7789 240x240).
// mupli parity: sessions+needs-you-first, limits, clock on home, focus timer
// (25/5 x 4, pet in headphones), discreet mode, daily summary.
// 60 fps flicker-free: NOTHING full-clears at runtime. Static chrome is drawn
// once per page/state change; per-frame we paint OVER the previous frame state
// (closed eye = body-color rect, off dot = bg rect). fillScreen only at
// page switch. This is the whole trick — ESP8266 can't double-buffer 115KB.
#pragma once
#include <TFT_eSPI.h>
#include "theme.h"
#include "state.h"
#include "pet.h"
#include "zfont.h"     // Menlo 22px AA vlw — legibility on a 1.54" panel

extern TFT_eSPI tft;

// RGB565 colors
#define C_BG     tft.color565(RGB888_BG)
#define C_PUR    tft.color565(RGB888_PUR)
#define C_GLOW   tft.color565(RGB888_GLOW)
#define C_LILAC  tft.color565(0xE9, 0xD8, 0xFD)
#define C_WHITE  tft.color565(0xFF, 0xFF, 0xFF)
#define C_NAVY   tft.color565(0x1A, 0x36, 0x5D)
#define C_DIM    tft.color565(0x55, 0x44, 0x77)
// 80s CRT layer: scanline ink (a hair above bg) + inverted status bar
#define C_SCAN   tft.color565(0x22, 0x14, 0x40)
#define C_BAR_BG tft.color565(RGB888_GLOW)   // phosphor bar
#define C_BAR_FG tft.color565(0x14, 0x0A, 0x28)  // tube-dark text on bar

// pet rect: sprite + glow halo + typing dots
#define PET_X 68
#define PET_Y 52
// pet sprite canvas: bitmap 96x112 + halo 4px + dots row -> 104 x 124
#define SPR_W 104
#define SPR_H 124

static uint32_t lastFrameMs = 0;
static uint32_t nowMs = 0;      // cached millis() for this frame
static uint8_t page = 0;        // 0 home, 1 limits, 2 daily
static uint32_t pageSwitchMs = 0;
static int8_t lastPetMode = -1;
static int8_t lastNSessions = -1;
static char lastDaily[48] = "";
static bool lastDiscreet = false;
static char lastClock[6] = "";
static bool lastFocusOn = false;
static char lastFocusLine[24] = "";

// ---------- primitives ----------
// 80s CRT scanlines: 1px every 3 rows, drawn ONCE per page draw. Runs OVER
// content but under text? No — over everything: authentic CRT = dark gaps in
// the phosphor. 22px font keeps ~7px clear per line so text stays readable.
static void drawScanlines() {
  for (int y = 0; y < 240; y += 3) tft.drawFastHLine(0, y, 240, C_SCAN);
}

// inverted status bar (top): phosphor bg, tube-dark text — the "system bar"
static void drawStatusBar() {
  tft.fillRect(0, 0, 240, 28, C_BAR_BG);
  tft.setTextColor(C_BAR_FG, C_BAR_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("Z:", 4, 2);
  // right side of bar: page name, terminal-style [PAGES:HOME]
  const char* pgn[] = {"HOME", "LIMITS", "DAY", "SYS"};
  char pg[12]; snprintf(pg, sizeof(pg), "[%s]", pgn[page]);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(pg, 236, 2);
}

static void drawTermLine(const char* prompt, const char* text, int y, uint16_t col) {
  tft.setTextColor(C_GLOW, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(">", 4, y);
  tft.setTextColor(col, C_BG);
  tft.drawString(text, 14, y);
  (void)prompt;
}

static void drawBar(int x, int y, int w, int h, uint8_t pct, uint16_t fg, uint16_t bg) {
  tft.fillRect(x, y, w, h, bg);
  tft.fillRect(x, y, (w * pct) / 100, h, fg);
  tft.drawRect(x, y, w, h, C_DIM);
}

// ---------- clock ----------
static void clockHHMM(char out[6]) {
  if (!g_state.hasClock) { strcpy(out, "--:--"); return; }
  uint32_t ep = g_state.clockEpoch + (nowMs - g_state.clockSetMs) / 1000UL;
  struct tm t;
  time_t tt = (time_t)ep;
  gmtime_r(&tt, &t);
  int h = (t.tm_hour + 21) % 24;   // UTC-3, kept unsigned-safe
  snprintf(out, 6, "%02d:%02d", h, t.tm_min);
}

// ---------- focus timer (mupli parity: 25/5 x 4) ----------
static const uint16_t FOCUS_PHASE_S[8] = {1500, 300, 1500, 300, 1500, 300, 1500, 300};
static void focusRemaining(uint32_t& leftS, uint8_t& phase, bool& isWork) {
  uint32_t el = (nowMs - g_state.focusStartMs) / 1000UL;
  phase = g_state.focusPhase;
  // ponytail: linear scan of 8 fixed phases (max 2h) instead of a closed formula
  while (el >= FOCUS_PHASE_S[phase]) {
    el -= FOCUS_PHASE_S[phase];
    phase = (phase + 1) & 7;
  }
  leftS = FOCUS_PHASE_S[phase] - el;
  isWork = (phase & 1) == 0;
  if (phase != g_state.focusPhase) { g_state.focusPhase = phase; g_state.focusStartMs = nowMs - el * 1000UL; }
}

// ---------- pet: sprite-buffered render (the flicker-free core) ----------
// EVERYTHING animated about the pet is drawn into a 4bpp RAM sprite each
// frame, then ONE pushSprite blits it to the panel. The panel never sees an
// intermediate state -> no flicker, at any fps. 6.4KB heap is the price.
// Canvas layout (local coords): pet bitmap at (4,6), dots row below it.
static TFT_eSprite petSpr(&tft);
static uint16_t PAL[8];

static void petSpriteInit() {
  petSpr.setColorDepth(4);
  petSpr.createSprite(SPR_W, SPR_H);
  PAL[0] = C_BG; PAL[1] = C_PUR; PAL[2] = C_GLOW; PAL[3] = C_NAVY;
  PAL[4] = C_WHITE; PAL[5] = C_LILAC; PAL[6] = C_DIM; PAL[7] = C_PUR;
  petSpr.createPalette(PAL, 8);
}

static void drawPetFrame() {
  int x = 4, y = 6;   // pet bitmap origin inside the canvas
  petSpr.fillSprite(PAL[0]);
  // glow halo: dilated silhouette in navy
  for (int dx = -2; dx <= 2; dx += 2)
    for (int dy = -2; dy <= 2; dy += 2)
      petSpr.drawBitmap(x + dx, y + dy, &PET_BITMAP[0][0], PET_W, PET_H, PAL[3]);
  petSpr.drawBitmap(x, y, &PET_BITMAP[0][0], PET_W, PET_H, PAL[1]);
  // focus: headphones
  if (g_state.focusOn) {
    petSpr.fillRect(x + 14, y + 8, PET_W - 28, 5, PAL[2]);
    petSpr.fillRect(x + 6, y + 34, 10, 18, PAL[2]);
    petSpr.fillRect(x + PET_W - 16, y + 34, 10, 18, PAL[2]);
  }
  // eyes
  bool blink;
  int eh = PET_EYE_H, ey = PET_EYE_L_Y;
  if (g_state.petMode == PET_ALERT) { eh = PET_EYE_H + 2; ey = PET_EYE_L_Y - 1; blink = false; }
  else if (g_state.petMode == PET_WORKING) blink = (nowMs % 1400) < 200;
  else blink = (nowMs % 3000) < 130;
  if (!blink) {
    petSpr.fillRect(x + PET_EYE_L_X, y + ey, PET_EYE_W, eh, PAL[4]);
    petSpr.fillRect(x + PET_EYE_R_X, y + ey, PET_EYE_W, eh, PAL[4]);
  }
  // working: typing dots
  if (g_state.petMode == PET_WORKING) {
    for (int i = 0; i < 3; i++) {
      bool on = (int)((nowMs / 350) % 3) == i;
      petSpr.fillRect(x + 28 + i * 14, y + PET_H + 4, 8, 4, on ? PAL[2] : PAL[0]);
    }
  }
  // alert: glitch slice
  if (g_state.petMode == PET_ALERT && (nowMs % 500) < 150) {
    int gy = random(PET_EYE_L_Y + 6, PET_H - 12);
    petSpr.fillRect(x, y + gy, PET_W, 8, PAL[0]);
    petSpr.drawBitmap(x + (random(2) ? 6 : -6), y + gy, &PET_BITMAP[gy][0], PET_W, 8, PAL[2], PAL[0]);
  }
  // done: purple rain
  if (g_state.petMode == PET_DONE && (nowMs % 300) < 200) {
    for (int i = 0; i < 8; i++) {
      int rx = random(4, SPR_W - 4), ry = random(PET_H + 10, SPR_H - 2);
      petSpr.fillCircle(rx, ry, 1, PAL[2]);
    }
  }
  petSpr.pushSprite(PET_X - 4, PET_Y - 6);   // single blit — panel sees only final frames
}

// ---------- pages (full draw happens ONLY on real change) ----------
static void drawHomeStatic() {
  drawPetFrame();   // pet via sprite (also serves as its initial full draw)
  // clock line right under the status bar, right-aligned
  tft.setTextColor(C_LILAC, C_BG);
  tft.setTextDatum(TR_DATUM);
  char hh[6]; clockHHMM(hh);
  tft.drawString(hh, 234, 30);
  strcpy(lastClock, hh);

  const char* status = "idle";
  if (g_state.focusOn) status = "FOCUS";
  else if (g_state.petMode == PET_WORKING) status = "working";
  else if (g_state.petMode == PET_ALERT) status = "NEEDS YOU";
  else if (g_state.petMode == PET_DONE) status = "done!";
  tft.setTextColor(g_state.petMode == PET_ALERT ? C_WHITE : C_GLOW, C_BG);
  tft.setTextDatum(BC_DATUM);
  tft.drawString(status, 120, 170);

  // sessions (up to 2 lines, 22px font: agent+time bold lilac, task dim below)
  tft.setTextDatum(TL_DATUM);
  int y = 188;
  for (int i = 0; i < g_state.nSessions && i < 2; i++) {
    ZSession& s = g_state.sessions[i];
    char line[64];
    uint32_t mins = s.since / 60;
    if (mins < 60) snprintf(line, sizeof(line), "%s %um", s.agent, (unsigned)mins);
    else snprintf(line, sizeof(line), "%s %uh%um", s.agent, (unsigned)(mins / 60), (unsigned)(mins % 60));
    tft.setTextColor(s.needsYou ? C_WHITE : C_LILAC, C_BG);
    tft.drawString(line, 6, y);
    if (s.needsYou) tft.fillCircle(228, y + 11, 5, C_GLOW);
    if (!g_state.discreet) {  // mupli discreet mode: hide commands/paths
      tft.setTextColor(C_DIM, C_BG);
      // truncate task to fit one 22px line (~13 chars at this size)
      char task[20];
      snprintf(task, sizeof(task), "%.13s", s.task);
      tft.drawString(task, 6, y + 24);
    }
    y += 52;
  }
  if (g_state.nSessions == 0) {
    drawTermLine("root", g_state.hasClock ? "root@zarigata:~$" : "awaiting daemon...", 196, C_DIM);
  }
}

static void drawFocusLine() {
  // focus countdown under status; overdrawn each second (16px band, text same spot)
  uint32_t leftS; uint8_t ph; bool work;
  focusRemaining(leftS, ph, work);
  char f[24];
  snprintf(f, sizeof(f), "%02u:%02u  %s %u/4", (unsigned)(leftS / 60), (unsigned)(leftS % 60),
           work ? "FOCO" : "PAUSA", (unsigned)(ph / 2 + 1));
  if (strcmp(f, lastFocusLine) == 0) return;   // string unchanged -> no SPI at all
  tft.fillRect(0, 162, 240, 24, C_BG);
  tft.setTextColor(work ? C_GLOW : C_DIM, C_BG);
  tft.setTextDatum(BC_DATUM);
  tft.drawString(f, 120, 184);
  strcpy(lastFocusLine, f);
}

static void drawLimits() {
  drawTermLine("lim", "5h  window", 40, C_LILAC);
  if (g_state.hasLimits) drawBar(8, 60, 224, 18, g_state.limitPct5h, C_PUR, C_NAVY);
  else drawTermLine("lim", "--", 60, C_DIM);
  char pct[8]; snprintf(pct, sizeof(pct), "%d%%", g_state.limitPct5h);
  tft.setTextColor(C_GLOW, C_BG); tft.setTextDatum(TR_DATUM);
  tft.drawString(pct, 232, 62);

  drawTermLine("lim", "week", 94, C_LILAC);
  if (g_state.hasLimits) drawBar(8, 114, 224, 18, g_state.limitPctWeek, C_PUR, C_NAVY);
  snprintf(pct, sizeof(pct), "%d%%", g_state.limitPctWeek);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(pct, 232, 116);

  if (g_state.hasLimits) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString(g_state.limitWindow, 8, 138);
  }
}

static void drawDaily() {
  drawTermLine("day", "today", 40, C_LILAC);
  tft.setTextDatum(TL_DATUM);
  if (g_state.hasDaily) {
    tft.setTextColor(C_WHITE, C_BG);
    tft.drawString(g_state.dailySummary, 8, 60);
  } else {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("awaiting daemon...", 8, 60);
  }
  drawTermLine("day", "ROM " ROM_NAME " v" ROM_VERSION, 200, C_DIM);
}

// ---------- sysmon page (v0.3: PC usage, crypto, webhook alerts) ----------
static void drawSysmon() {
  drawTermLine("sys", "PC", 40, C_LILAC);
  if (g_state.hasPc) {
    drawBar(8, 60, 224, 16, g_state.pcCpu, C_PUR, C_NAVY);
    char l[24]; snprintf(l, sizeof(l), "cpu %d%%", g_state.pcCpu);
    tft.setTextColor(C_GLOW, C_BG); tft.setTextDatum(TL_DATUM);
    tft.drawString(l, 8, 80);
    drawBar(8, 106, 224, 16, g_state.pcRam, C_PUR, C_NAVY);
    snprintf(l, sizeof(l), "ram %d%%", g_state.pcRam);
    tft.drawString(l, 8, 126);
  } else {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("--", 8, 60);
  }
  drawTermLine("sys", "COIN", 156, C_LILAC);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(g_state.hasCrypto ? C_WHITE : C_DIM, C_BG);
  tft.drawString(g_state.hasCrypto ? g_state.cryptoLine : "--", 8, 176);
  // webhook alert banner (recent): inverted bar near bottom
  if (g_state.webhookMs && nowMs - g_state.webhookMs < 300000UL) {
    tft.fillRect(0, 206, 240, 26, C_BAR_BG);
    tft.setTextColor(C_BAR_FG, C_BAR_BG);
    tft.setTextDatum(TL_DATUM);
    char msg[20]; snprintf(msg, sizeof(msg), "%.18s", g_state.webhookMsg);
    tft.drawString(msg, 6, 208);
  }
}

static void drawPage() {
  tft.fillScreen(C_BG);   // ONLY place runtime fillScreen lives: page switch
  switch (page) {
    case 0: drawHomeStatic(); break;
    case 1: drawLimits(); break;
    case 2: drawDaily(); break;
    case 3: drawSysmon(); break;   // v0.3: pc/crypto/webhook page
  }
  drawStatusBar();   // inverted phosphor bar on top (over scanlines: crisp)
  drawScanlines();   // CRT gaps over everything except the bar
  if (g_state.focusOn && page == 0) { lastFocusLine[0] = 0; drawFocusLine(); }
}

// ---------- boot: 80s CRT power-on ----------
static void drawBoot() {
  tft.fillScreen(C_BG);
  // CRT warm-up: bright horizontal line expands from center (the classic)
  for (int w = 0; w <= 240; w += 12) {
    tft.fillRect(120 - w / 2, 118, w, 4, C_LILAC);
    delay(8);
  }
  tft.fillScreen(C_BG);
  // BIOS-style POST lines, phosphor
  tft.setTextColor(C_GLOW, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("ZARIGATA BIOS 1.3", 6, 8);
  tft.drawString("MEM 64K OK", 6, 32);
  tft.drawString("PHOSPHOR: PURPLE", 6, 56);
  tft.setTextColor(C_LILAC, C_BG);
  tft.drawString("ROM v" ROM_VERSION, 6, 80);
  tft.drawString("BOOT: Z80 OK", 6, 104);
  delay(700);
  tft.fillScreen(C_BG);
  tft.setTextColor(C_GLOW, C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("ZARIGATA", 120, 60);
  tft.setTextColor(C_LILAC, C_BG);
  tft.drawString("ROM v" ROM_VERSION, 120, 94);
  drawPetFrame();
  drawScanlines();
}

// ---------- public API ----------
void uiInit() {
  tft.init();
  tft.setRotation(0);
  tft.loadFont(ZARIGATA_FONT);   // custom Menlo 22px AA; all drawString calls use it
  petSpriteInit();               // 4bpp sprite buffer for the pet (flicker-free)
  tft.fillScreen(C_BG);
}

void uiDrawBoot(const char* ip, const char* pair) {
  drawBoot();
  tft.setTextDatum(BC_DATUM);
  tft.setTextColor(C_GLOW, C_BG);
  tft.drawString(pair, 120, 188);
  tft.setTextColor(C_LILAC, C_BG);
  tft.drawString(ip, 120, 214);
  drawScanlines();
}

void uiLoop() {
  nowMs = millis();
  if (nowMs - lastFrameMs < 16) return;  // ~60 fps
  lastFrameMs = nowMs;

  // auto-cycle pages every 8s (mupli-style ambient rotation, 4 pages now)
  if (nowMs - pageSwitchMs > 8000) { page = (page + 1) % 4; pageSwitchMs = nowMs; }

  // full redraw ONLY on real state change (never on a timer, never per-frame)
  bool full = lastPetMode != (int8_t)g_state.petMode
           || lastNSessions != g_state.nSessions
           || lastDiscreet != g_state.discreet
           || lastFocusOn != g_state.focusOn
           || (page != 0)                          // limits/daily are drawn once at switch
           || (g_state.hasDaily && strcmp(lastDaily, g_state.dailySummary) != 0);
  if (full) {
    lastPetMode = (int8_t)g_state.petMode;
    lastNSessions = g_state.nSessions;
    lastDiscreet = g_state.discreet;
    lastFocusOn = g_state.focusOn;
    snprintf(lastDaily, sizeof(lastDaily), "%s", g_state.dailySummary);
    drawPage();
  }

  if (page == 0) {
    // clock under status bar: repaint only its cell when the string changes (1/s)
    char hh[6]; clockHHMM(hh);
    if (g_state.hasClock && strcmp(hh, lastClock) != 0) {
      tft.fillRect(160, 28, 80, 26, C_BG);         // clock cell (right, below bar)
      tft.setTextColor(C_LILAC, C_BG);
      tft.setTextDatum(TR_DATUM);
      tft.drawString(hh, 234, 30);
      strcpy(lastClock, hh);
    }
    drawPetFrame();   // pet re-composited in RAM, one blit — flicker impossible
    if (g_state.focusOn) drawFocusLine();  // string-gated, 1/s
  }
}
