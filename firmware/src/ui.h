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
#include "pet2.h"
#include "zfont.h"     // Menlo 22px AA vlw — legibility on a 1.54" panel

extern TFT_eSPI tft;
extern uint32_t findBlinkUntilMs;   // net.h: /find backlight-blink window (breath yields)

// RGB565 colors — C_BG/C_PUR/C_GLOW become runtime vars (24h drift); the
// rest are static derivatives. Macros keep ALL 50+ call sites untouched.
static uint16_t cBg, cPur, cGlow;
#define C_BG     cBg
#define C_PUR    cPur
#define C_GLOW   cGlow
#define C_LILAC  tft.color565(0xE9, 0xD8, 0xFD)
#define C_WHITE  tft.color565(0xFF, 0xFF, 0xFF)
#define C_NAVY   tft.color565(0x1A, 0x36, 0x5D)
#define C_DIM    tft.color565(0x7A, 0x66, 0xA0)   // 3.9:1 on bg — 13px+ readable
// 80s CRT layer: scanline ink (a hair above bg) + inverted status bar
#define C_SCAN   tft.color565(0x22, 0x14, 0x40)
#define C_BAR_BG tft.color565(RGB888_GLOW)   // phosphor bar
#define C_BAR_FG tft.color565(0x14, 0x0A, 0x28)  // tube-dark text on bar

// pet rect: sprite + glow halo + typing dots
#define PET_X 68
#define PET_Y 32
// pet sprite canvas: bitmap 96x112 + halo 4px + dots row -> 104 x 124
#define SPR_W 104
#define SPR_H 124

static uint32_t lastFrameMs = 0;
static uint32_t nowMs = 0;      // cached millis() for this frame
static uint8_t page = 0;        // 0 home, 1 limits, 2 daily, 3 sys
static uint8_t lastPage = 255;  // page-change detection (NOT "page != 0" — that
                                // strobe-filled the screen at 60fps on pages 1-3)
static uint32_t pageSwitchMs = 0;
static int8_t lastPetMode = -1;
static int8_t lastNSessions = -1;
static char lastDaily[48] = "";
static bool lastDiscreet = false;
static char lastClock[6] = "";
static bool lastFocusOn = false;
static char lastFocusLine[24] = "";
static char lastCrypto[40] = "";      // sys page: crypto line change -> redraw
static bool lastHasWebhook = false;   // sys page: banner appears/disappears
static bool webhookShown = false;     // takeover currently on screen?

// ---------- clock (before primitives: the status bar shows it) ----------
static void clockHHMM(char out[6]) {
  if (!g_state.hasClock) { strcpy(out, "--:--"); return; }
  uint32_t ep = g_state.clockEpoch + (nowMs - g_state.clockSetMs) / 1000UL;
  struct tm t;
  time_t tt = (time_t)ep;
  gmtime_r(&tt, &t);
  int h = (t.tm_hour + 21) % 24;   // UTC-3, kept unsigned-safe
  snprintf(out, 6, "%02d:%02d", h, t.tm_min);
}

// ---------- primitives ----------
// v0.6: any session waiting on the user (drives the status-bar pip)
static bool anyNeedsYou() {
  for (int i = 0; i < g_state.nSessions; i++)
    if (g_state.sessions[i].needsYou) return true;
  return false;
}

// 80s CRT scanlines: 1px every 3 rows, drawn ONCE per page draw. Runs OVER
// content but under text? No — over everything: authentic CRT = dark gaps in
// the phosphor. 22px font keeps ~7px clear per line so text stays readable.
static void drawScanlines() {
  for (int y = 0; y < 240; y += 3) tft.drawFastHLine(0, y, 240, C_SCAN);
}

// inverted status bar (top): phosphor bg, tube-dark text — the "system bar".
// Clock LIVES here (right side) — it's the chrome a CRT would always show.
static void drawStatusBar() {
  tft.fillRect(0, 0, 240, 28, C_BAR_BG);
  tft.setTextColor(C_BAR_FG, C_BAR_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("Z:", 4, 2);
  // focus pip: little filled square when focus session is running
  if (g_state.focusOn) tft.fillRect(40, 8, 12, 12, C_BAR_FG);
  // v0.6: needs-you pip on ALL pages — blink right of "Z:" so a waiting
  // agent is visible even when HOME isn't on screen
  if (anyNeedsYou()) {
    bool on = ((nowMs / 500) & 1) != 0;
    tft.fillRect(30, 8, 8, 12, on ? C_BAR_FG : C_BAR_BG);
  }
  // page name, terminal-style [HOME]
  const char* pgn[] = {"HOME", "LIMITS", "DAY", "SYS", "ZARI"};
  char pg[12]; snprintf(pg, sizeof(pg), "[%s]", pgn[page]);
  tft.setTextDatum(TC_DATUM);
  tft.drawString(pg, 130, 2);
  // clock right-aligned in the bar (repaint cell = x168..238, y0..26)
  char hh[6]; clockHHMM(hh);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(hh, 236, 2);
  strcpy(lastClock, hh);
}

// CRT tube frame: glow border + v0.6 stepped corner masks + vignette ring.
// Drawn LAST per page so content sits "inside the tube" — the 9/6/3px
// steps at each corner are the bezel: square corners read as LCD.
static void drawTubeFrame() {
  tft.drawFastHLine(0, 239, 240, C_PUR);
  tft.drawFastVLine(239, 28, 212, C_PUR);
  tft.drawFastVLine(0, 28, 212, C_PUR);
  tft.drawFastHLine(0, 238, 240, C_SCAN);
  // stepped corners: 3 rows (9/6/3px) of bg over EVERYTHING (bar included)
  for (int i = 0; i < 3; i++) {
    int w = 9 - i * 3;
    int yT = i * 3, yB = 239 - i * 3 - 2;
    tft.drawFastHLine(0, yT, w, C_BG);
    tft.drawFastHLine(240 - w, yT, w, C_BG);
    tft.drawFastHLine(0, yB, w, C_BG);
    tft.drawFastHLine(240 - w, yB, w, C_BG);
  }
  // vignette: dim ring inset 2px — phosphor falls off at the tube edge
  tft.drawRect(2, 30, 236, 208, C_SCAN);
}

static void drawTermLine(const char* prompt, const char* text, int y, uint16_t col) {
  tft.setTextColor(C_GLOW, C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(">", 4, y);
  tft.setTextColor(col, C_BG);
  tft.drawString(text, 14, y);
  (void)prompt;
}

// 80s level bar with tick marks (like a tape counter / VU meter)
static void drawBar(int x, int y, int w, int h, uint8_t pct, uint16_t fg, uint16_t bg) {
  tft.fillRect(x, y, w, h, bg);
  int fw = (w * pct) / 100;
  tft.fillRect(x, y, fw, h, fg);
  for (int tx = x + w / 10; tx < x + w; tx += w / 10)   // 9 ticks, over fill
    tft.drawFastVLine(tx, y, h, C_SCAN);
  if (fw == w) {                      // 100%: alert ring, terminal "MAX"
    tft.drawRect(x, y, w, h, C_GLOW);
  } else {
    tft.drawRect(x, y, w, h, C_DIM);
  }
}

// VU-style segmented gauge (8 segments, lit = filled): 80s synth
static void drawGauge(int x, int y, uint8_t pct) {
  const int SEG = 12, GAP = 3, N = 8;
  int lit = (pct * N + 50) / 100;
  for (int i = 0; i < N; i++) {
    uint16_t c = i < lit ? (i >= N - 2 ? C_GLOW : C_PUR) : C_NAVY;
    tft.fillRect(x + i * (SEG + GAP), y, SEG, 8, c);
  }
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
#include "pet2.h"
static TFT_eSprite petSpr(&tft);
static uint16_t PAL[16];

static void petSpriteInit() {
  petSpr.setColorDepth(4);
  petSpr.createSprite(SPR_W, SPR_H);
  // 4bpp sprite palette: map PET2 indices to RGB565 (theme-derived)
  for (int i = 0; i < 12; i++) {
    uint32_t v = PET2_PAL[i];
    PAL[i] = tft.color565((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
  }
  PAL[12] = C_GLOW; PAL[13] = C_LILAC; PAL[14] = C_DIM; PAL[15] = C_PUR;
  petSpr.createPalette(PAL, 16);
}

// blit the 4bpp indexed pet: ~10.7K pixel reads from PROGMEM, ~2.5ms budget
// ponytail: drawPixel loop; if fps ever drops, pack rows into pushImage
static void drawPet2(int x, int y, int remap = -1) {
  for (int py = 0; py < PET2_H; py++)
    for (int px_ = 0; px_ < PET2_W; px_++) {
      int idx = (py * PET2_W + px_) >> 1;
      uint8_t b = pgm_read_byte(&PET2_BITS[idx]);
      uint8_t v = (px_ & 1) ? (b & 0x0F) : (b >> 4);
      if (v) petSpr.drawPixel(x + px_, y + py, remap >= 0 ? remap : v);
    }
}
// one horizontal band, remapped color (glitch slice)
static void drawPet2Band(int x, int y, int srcY, int h, int remap) {
  for (int py = 0; py < h; py++)
    for (int px_ = 0; px_ < PET2_W; px_++) {
      int idx = ((srcY + py) * PET2_W + px_) >> 1;
      uint8_t b = pgm_read_byte(&PET2_BITS[idx]);
      uint8_t v = (px_ & 1) ? (b & 0x0F) : (b >> 4);
      if (v) petSpr.drawPixel(x + px_, y + py, remap);
    }
}
#define drawPet2At(x, y, remap) drawPet2(x, y, remap)

static void drawPetFrame() {
  int x = 4, y = 6;   // pet bitmap origin inside the canvas
  petSpr.fillSprite(PAL[0]);
  // glow halo: same pet offset by 1px diagonals, in halo color (idx 9)
  for (int dx = -2; dx <= 2; dx += 2)
    for (int dy = -2; dy <= 2; dy += 2)
      drawPet2At(x + dx, y + dy, 9);
  drawPet2(x, y);
  // focus: headphones
  if (g_state.focusOn) {
    petSpr.fillRect(x + 14, y + 8, PET2_W - 28, 5, 12);
    petSpr.fillRect(x + 6, y + 34, 10, 18, 12);
    petSpr.fillRect(x + PET2_W - 16, y + 34, 10, 18, 12);
  }
  // eyes: paint over with void on blink (eyes live in the art at y~44-56)
  bool blink;
  if (g_state.petMode == PET_ALERT) blink = false;
  else if (g_state.petMode == PET_WORKING) blink = (nowMs % 1400) < 200;
  else blink = (nowMs % 3000) < 130;
  if (blink) {
    petSpr.fillRect(x + 34, y + 46, 13, 10, PAL[6]);
    petSpr.fillRect(x + 52, y + 46, 13, 10, PAL[6]);
  } else if (g_state.petMode == PET_ALERT) {  // wide eyes: white sparkle
    petSpr.fillRect(x + 39, y + 48, 3, 5, 7);
    petSpr.fillRect(x + 57, y + 48, 3, 5, 7);
  }
  // working: typing dots
  if (g_state.petMode == PET_WORKING) {
    for (int i = 0; i < 3; i++) {
      bool on = (int)((nowMs / 350) % 3) == i;
      petSpr.fillRect(x + 28 + i * 14, y + PET2_H + 4, 8, 4, on ? 12 : 0);
    }
  }
  // alert: glitch slice (shift one 8px band sideways)
  if (g_state.petMode == PET_ALERT && (nowMs % 500) < 150) {
    int gy = random(52, 100);
    petSpr.fillRect(x, y + gy, PET2_W, 8, 0);
    drawPet2Band(x + (random(2) ? 6 : -6), y + gy, gy, 8, 2);
  }
  // done: purple rain
  if (g_state.petMode == PET_DONE && (nowMs % 300) < 200) {
    for (int i = 0; i < 8; i++) {
      int rx = random(4, SPR_W - 4), ry = random(PET2_H + 10, SPR_H - 2);
      petSpr.fillCircle(rx, ry, 1, 13);
    }
  }
  petSpr.pushSprite(PET_X - 4 + g_state.orbX, PET_Y - 6 + g_state.orbY + g_state.bobY);   // single blit — panel sees only final frames
}

// ---------- pages (full draw happens ONLY on real change) ----------
// ---------- v0.4 CRT-care: burn-in orbit + night dim + 24h palette ----------
// Orbit: Lissajous ±2px, new point every 30s, triggers a full page redraw
// (chrome + scanlines + pet move together; even the scanline dark rows
// shift = no static pattern ever etches the panel).
// ponytail: 8-point Lissajous table, period 4min — expand if burn-in shows
static const int8_t ORBIT[8][2] = {{2,0},{1,2},{-1,2},{-2,0},{-2,-1},{-1,-2},{1,-2},{2,-1}};
static uint32_t lastOrbitMs = 0;
static void forceRedraw() {   // any CRT-care change repaints the page
  lastPage = 255;             // != page -> full redraw on next uiLoop pass
}
static void orbitStep() {
  uint32_t t = nowMs / 30000UL;
  if (t == lastOrbitMs / 30000UL) return;   // same orbit slot: nothing to do
  lastOrbitMs = nowMs;
  const int8_t* o = ORBIT[t & 7];
  if (o[0] == g_state.orbX && o[1] == g_state.orbY) return;
  g_state.orbX = o[0]; g_state.orbY = o[1];
  forceRedraw();                              // content + scanlines all shift
}

// v0.5 pipboy bob: gentle tube drift, ±1px vertical, 700ms per step — slow
// enough to read, fast enough that no row of phosphor is ever static. Sits
// ON TOP of the 30s orbit (total range ±3px Y). A full redraw shifts text,
// scanlines and frame together: crisp text, zero torn frames.
static const int8_t BOB[8] = {0, 1, 1, 0, 0, -1, -1, 0};
static void bobStep() {
  int8_t b = BOB[(nowMs / 700UL) & 7];
  if (b != g_state.bobY) {
    g_state.bobY = b;
    forceRedraw();
  }
}

// v0.6 rolling sheen: a faint glow band drifting down the tube, 18px hops
// synced to the 700ms bob cadence (every full repaint is residue-free —
// the band is drawn with the page, never over it). Period ~9.3s.
// ponytail: hop cadence, not smooth scroll — a per-frame band would need
// readRect save/restore and would tear over the pet sprite blits; upgrade
// path = full framebuffer (not possible on ESP8266 at 240x240x16bpp).
static uint8_t sheenSlot() {
  return (uint8_t)((nowMs / 700UL) % 13);   // 13 hops x 18px = 234px
}
static void drawSheen() {
  int y = 34 + (int)sheenSlot() * 18;
  if (y >= 226) return;
  // sparse: every 4th row a 1px glow line, 40% duty of C_GLOW's dimmer kin
  for (int r = 0; r < 12; r += 4)
    for (int x = 4; x < 236; x += 2)   // dotted: CRT sheen is not solid
      tft.drawPixel(x, y + r, C_PUR);
}

// Night: 22:00-06:00 local (UTC-3): backlight to ~40% (active-low: 60 duty).
// Checked once a minute from the SNTP clock; skip when clock is absent.
static uint32_t lastNightChkMs = 0;
static void nightCheck() {
  if (!g_state.hasClock || nowMs - lastNightChkMs < 60000UL) return;
  lastNightChkMs = nowMs;
  uint32_t ep = g_state.clockEpoch + (nowMs - g_state.clockSetMs) / 1000UL;
  uint8_t h = (uint8_t)(((ep / 3600UL) + 21) % 24);   // UTC-3 local hour
  bool night = (h >= 22 || h < 6);
  if (night != g_state.night) {
    g_state.night = night;
    setBacklightBrightness(night ? 40 : 100);   // 40% night / full day
  }
}

// v0.6 backlight breathing: 95-100% PWM sine over 12s — the tube "alive"
// without touching a single pixel. Zero cost on the SPI bus. Skipped while
// night-dim (stay quiet) or find-blink is running (net.h owns the backlight
// during those windows). int8 sine table, same trick as paletteHue.
// ponytail: 32-step table; finer only if the step is ever visible.
static const int8_t BREATH[32] = {0,2,4,6,8,10,11,12,13,14,14,15,15,15,14,14,
                                  13,12,11,10,8,6,4,2,0,-2,-4,-6,-8,-10,-11,-12};
static uint32_t lastBreathMs = 0;
static void breathStep() {
  if (g_state.night || findBlinkUntilMs != 0) return;   // owned elsewhere
  if (nowMs - lastBreathMs < 200UL) return;             // 5Hz update, plenty
  lastBreathMs = nowMs;
  int v = BREATH[(nowMs / 375UL) & 31];                 // 12s period
  setBacklightBrightness(95 + (v > 0 ? v / 3 : 0));     // 95..100%
}

// 24h palette: hue drift ±18° around 260°, refreshed at each drawPage.
// (cBg/cPur/cGlow declared with the color macros at the top)
static uint32_t lastPalEpoch = 0xFFFFFFFF;
static void paletteRefresh() {
  if (!g_state.hasClock) return;             // no clock: keep boot palette
  uint32_t ep = g_state.clockEpoch + (nowMs - g_state.clockSetMs) / 1000UL;
  if (ep / 60 == lastPalEpoch / 60) return;  // 1-min resolution is plenty
  lastPalEpoch = ep;
  int16_t h = paletteHue(ep);
  uint8_t r, g, b;
  hue2rgb(h, 90, 26, r, g, b);    cBg  = tft.color565(r, g, b);   // faint floor
  hue2rgb(h, 121, 132, r, g, b);  cPur = tft.color565(r, g, b);   // body brand
  hue2rgb(h, 121, 194, r, g, b);  cGlow = tft.color565(r, g, b);  // hero glow
  forceRedraw();                  // let the new palette hit the panel
}

// agent chip colors: 80s terminal palette per tool (cyan/blue/green/amber)
static uint16_t agentColor(const char* a) {
  if (!strcmp(a, "claude"))  return tft.color565(0xD9, 0x77, 0x06); // amber
  if (!strcmp(a, "cursor"))  return tft.color565(0x0E, 0xA5, 0xE9); // cyan
  if (!strcmp(a, "codex"))   return tft.color565(0x22, 0xC5, 0x5E); // green
  if (!strcmp(a, "opencode"))return tft.color565(0x9F, 0x7A, 0xEA); // lilac
  if (!strcmp(a, "anti"))    return tft.color565(0xFB, 0xB8, 0x0D); // warm gold (gemini)
  if (!strcmp(a, "gh"))      return tft.color565(0xF9, 0xFA, 0xFB); // white
  return C_LILAC;
}

// v0.5 hook-state colors (daemon st field): the task text tells the truth.
// 1 running -> phosphor green (work light on), 2 done -> lilac (calm),
// 3 perm/4 question -> amber + blink (needs you), 5 fail -> red. 0 unknown
// -> the old dim/glow behavior (polling fallback rows).
static uint16_t stateColor(uint8_t s) {
  switch (s) {
    case 1: return tft.color565(0x22, 0xC5, 0x5E);  // running: green
    case 2: return tft.color565(0xE9, 0xD8, 0xFD);  // done: lilac
    case 3: case 4: return tft.color565(0xD9, 0x77, 0x06);  // needs you: amber
    case 5: return tft.color565(0xEF, 0x44, 0x44);  // fail: red
    default: return C_DIM;
  }
}
static bool stateBlinks(uint8_t s) { return s == 3 || s == 4; }

static void drawSessionRow(int y, ZSession& s) {
  // compact row: colored 4-char chip + elapsed right + blink pip if needsYou.
  // 22px font: ONE line per session (Mupli-style density without clipping).
  uint16_t ac = agentColor(s.agent);
  char tag[6]; snprintf(tag, sizeof(tag), "%4.4s", s.agent);
  tft.fillRect(6, y, 62, 24, ac);
  tft.setTextColor(C_BAR_FG, ac);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(tag, 10, y);
  char line[28];
  uint32_t mins = s.since / 60;
  if (mins < 60) snprintf(line, sizeof(line), "%um", (unsigned)mins);
  else snprintf(line, sizeof(line), "%uh%02um", (unsigned)(mins / 60), (unsigned)(mins % 60));
  // task (discreet hides) + elapsed, one 22px line: task left dim, time right
  tft.setTextColor(C_LILAC, C_BG);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(line, 232, y);
  if (!g_state.discreet && s.task[0]) {
    // v0.5: state color wins over the old needs-you glow; perm blinks
    uint16_t col = s.state ? stateColor(s.state) : (s.needsYou ? C_GLOW : C_DIM);
    bool blinkOff = stateBlinks(s.state) && ((nowMs / 500) & 1);
    tft.setTextColor(blinkOff ? C_DIM : col, C_BG);
    tft.setTextDatum(TL_DATUM);
    char task[10]; snprintf(task, sizeof(task), "%.9s", s.task);
    tft.drawString(task, 76, y);
  }
  if (s.needsYou) {   // blinking pip at the far right edge
    bool on = ((nowMs / 500) & 1) != 0;
    tft.fillRect(234, y + 4, 6, 16, on ? C_GLOW : C_BG);
  }
}

static void drawHomeStatic() {
  drawPetFrame();   // pet y=32..156 (sprite 124 tall incl. halo+dots)
  const char* status = "idle";
  if (g_state.focusOn) status = "FOCUS";
  else if (g_state.petMode == PET_WORKING) status = "working";
  else if (g_state.petMode == PET_ALERT) status = "NEEDS YOU";
  else if (g_state.petMode == PET_DONE) status = "done!";
  tft.setTextColor(g_state.petMode == PET_ALERT ? C_WHITE : C_GLOW, C_BG);
  tft.setTextDatum(BC_DATUM);
  tft.drawString(status, 120, 178);   // baseline 178: below pet ink (156), above rows

  // sessions: compact rows y=186 and y=214 (chip 24px + 4px gap)
  int y = 186;
  for (int i = 0; i < g_state.nSessions && i < 2; i++, y += 28)
    drawSessionRow(y, g_state.sessions[i]);
  if (g_state.nSessions == 0) {
    // honest empty state: daemon silent >5min cleared the rows
    drawTermLine("root", "awaiting daemon...", 196, C_DIM);
  }
}

static void drawFocusLine() {
  // focus countdown replaces the status pill zone (y band 158..180)
  uint32_t leftS; uint8_t ph; bool work;
  focusRemaining(leftS, ph, work);
  char f[24];
  snprintf(f, sizeof(f), "%02u:%02u  %s %u/4", (unsigned)(leftS / 60), (unsigned)(leftS % 60),
           work ? "FOCO" : "PAUSA", (unsigned)(ph / 2 + 1));
  if (strcmp(f, lastFocusLine) == 0) return;   // string unchanged -> no SPI at all
  tft.fillRect(0, 158, 240, 24, C_BG);
  tft.setTextColor(work ? C_GLOW : C_DIM, C_BG);
  tft.setTextDatum(BC_DATUM);
  tft.drawString(f, 120, 180);
  strcpy(lastFocusLine, f);
}

static void drawLimits() {
  drawTermLine("lim", "5h  window", 40, C_LILAC);
  char pct[8]; snprintf(pct, sizeof(pct), "%d%%", g_state.limitPct5h);
  tft.setTextColor(C_GLOW, C_BG); tft.setTextDatum(TR_DATUM);
  tft.drawString(pct, 232, 58);                    // label above bar, own band
  if (g_state.hasLimits) drawBar(8, 60, 224, 18, g_state.limitPct5h, C_PUR, C_NAVY);
  else drawTermLine("lim", "--", 64, C_DIM);

  drawTermLine("lim", "week", 108, C_LILAC);
  snprintf(pct, sizeof(pct), "%d%%", g_state.limitPctWeek);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(pct, 232, 126);                   // label above bar
  if (g_state.hasLimits) drawBar(8, 128, 224, 18, g_state.limitPctWeek, C_PUR, C_NAVY);

  if (g_state.hasLimits) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString(g_state.limitWindow, 8, 158);
  }
}

static void drawDaily() {
  drawTermLine("day", "today", 40, C_LILAC);
  tft.setTextDatum(TL_DATUM);
  if (g_state.hasDaily) {
    tft.setTextColor(C_WHITE, C_BG);
    tft.drawString(g_state.dailySummary, 8, 64);
  } else {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("awaiting daemon...", 8, 64);
  }
  // per-agent breakdown: chip row + time bar per agent (fills the page)
  // cap 3: chip 4 colidiria com o rodapé (audit D1)
  int y = 104;
  for (int i = 0; i < g_state.nSessions && i < 3; i++, y += 32) {
    ZSession& s = g_state.sessions[i];
    uint16_t ac = agentColor(s.agent);
    char tag[6]; snprintf(tag, sizeof(tag), "%4.4s", s.agent);
    tft.fillRect(8, y, 62, 24, ac);
    tft.setTextColor(C_BAR_FG, ac);
    tft.drawString(tag, 12, y);
    uint32_t mins = s.since / 60;
    char t[16];
    if (mins < 60) snprintf(t, sizeof(t), "%um", (unsigned)mins);
    else snprintf(t, sizeof(t), "%uh%02um", (unsigned)(mins / 60), (unsigned)(mins % 60));
    tft.setTextColor(C_LILAC, C_BG);
    tft.setTextDatum(TR_DATUM);
    tft.drawString(t, 232, y);
    tft.setTextDatum(TL_DATUM);
  }
  drawTermLine("day", "ROM v" ROM_VERSION, 212, C_DIM);
}

// ---------- sysmon page (v0.3: PC usage, crypto, webhook alerts) ----------
static void drawSysmon() {
  drawTermLine("sys", "PC", 40, C_LILAC);
  if (g_state.hasPc) {
    drawGauge(14, 58, g_state.pcCpu);
    char l[24]; snprintf(l, sizeof(l), "cpu %d%%", g_state.pcCpu);
    tft.setTextColor(C_GLOW, C_BG); tft.setTextDatum(TL_DATUM);
    tft.drawString(l, 8, 74);
    drawGauge(14, 96, g_state.pcRam);
    snprintf(l, sizeof(l), "ram %d%%", g_state.pcRam);
    tft.drawString(l, 8, 112);
  } else {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("--", 8, 58);
  }
  drawTermLine("sys", "COIN", 146, C_LILAC);
  tft.setTextDatum(TL_DATUM);
  if (g_state.hasCrypto) {
    // v0.6: one line per coin (BTC/ETH/SOL) — split on the daemon's middots.
    // delta color: green up, red down (terminal convention). 3 lines max
    // (y 170/192/214): the panel ends at 239, 22px pitch fits exactly.
    uint16_t cUp = tft.color565(0x22, 0xC5, 0x5E), cDn = tft.color565(0xEF, 0x44, 0x44);
    const char* q = g_state.cryptoLine;
    int y = 170;
    for (int li = 0; li < 3 && q && q[0]; li++, y += 22) {
      const char* mid = strstr(q, "\xC2\xB7");
      size_t n = mid ? (size_t)(mid - q) : strlen(q);
      char c18[18];
      snprintf(c18, sizeof(c18), "%.*s", (int)((n < 17) ? n : 17), q);
      bool up = strstr(c18, "+");
      tft.setTextColor(up ? cUp : (strstr(c18, "-") ? cDn : C_WHITE), C_BG);
      tft.drawString(c18, 8, y);
      q = mid ? mid + 2 : nullptr;   // skip the middot, next coin
    }
  } else {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("--", 8, 170);
  }
}

// webhook alert: full-screen takeover while fresh (5 min) — the ONE interrupt UI
static void drawWebhook() {
  tft.fillScreen(C_BAR_BG);
  // big inverted "!" badge, terminal style
  tft.fillRect(102, 52, 36, 60, C_BAR_FG);
  tft.setTextColor(C_BAR_BG, C_BAR_FG);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("!", 120, 76);
  tft.setTextColor(C_BAR_FG, C_BAR_BG);
  tft.setTextDatum(MC_DATUM);
  // 22px ~17ch/line: split message on spaces into up to 3 centered lines
  const char* m = g_state.webhookMsg;
  char l1[18] = "", l2[18] = "", l3[18] = "";
  int cut = -1;   // message length capped at 64 (state.h), i<16 fits
  for (int i = 16; i > 8; i--) if (m[i] == ' ') { cut = i; break; }   // line 1
  snprintf(l1, sizeof(l1), "%.*s", cut > 0 ? cut : 17, m);
  if (cut > 0) {
    m += cut + 1;
    for (int i = 16; i > 8; i--) if (m[i] == ' ') { cut = i; break; } // line 2
    snprintf(l2, sizeof(l2), "%.*s", cut > 0 ? cut : 17, m);
    if (cut > 0) snprintf(l3, sizeof(l3), "%.17s", m + cut + 1);
  }
  tft.drawString(l1, 120, 148);
  if (l2[0]) tft.drawString(l2, 120, 176);
  if (l3[0]) tft.drawString(l3, 120, 204);
  drawScanlines();
}

// ---------- LOGO page (v0.6: BF1 avatar from zarigata.com) ----------
// Static chrome: 4bpp sprite drawn direct to the panel once per page draw —
// no RAM sprite buffer needed (nothing animates here). ~2.4ms at boot cadence.
static void drawLogoSprite(int x, int y) {
  for (int ly = 0; ly < LOGO_H; ly++)
    for (int lx = 0; lx < LOGO_W; lx++) {
      int idx = (ly * LOGO_W + lx) >> 1;
      uint8_t b = pgm_read_byte(&LOGO_BITS[idx]);
      uint8_t v = (lx & 1) ? (b & 0x0F) : (b >> 4);
      if (v) tft.drawPixel(x + lx, y + ly, PAL[v]);
    }
}

static void drawLogo() {
  drawLogoSprite(88, 44);   // centered: (240-64)/2
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_GLOW, C_BG);
  tft.drawString("ZARIGATA", 120, 140);
  tft.setTextColor(C_LILAC, C_BG);
  tft.drawString("zarigata.com", 120, 166);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString("ROM v" ROM_VERSION, 120, 192);
  drawTermLine("sys", "AI · agents · phonk", 216, C_DIM);
}

static void drawPage() {
  tft.fillScreen(C_BG);   // ONLY place runtime fillScreen lives: page switch
  // CRT-care orbit + pipboy bob: whole composition shifts (content+scanlines)
  int ox = g_state.orbX, oy = g_state.orbY + g_state.bobY;
  tft.setViewport(ox, oy, 240, 240, false);   // false: coords relative to vp
  switch (page) {
    case 0: drawHomeStatic(); break;
    case 1: drawLimits(); break;
    case 2: drawDaily(); break;
    case 3: drawSysmon(); break;   // v0.3: pc/crypto/webhook page
    case 4: drawLogo(); break;     // v0.6: BF1 avatar brand page
  }
  drawStatusBar();   // inverted phosphor bar on top (over scanlines: crisp)
  drawScanlines();   // CRT gaps over everything except the bar
  drawTubeFrame();   // tube edge: purple glow border + v0.6 bezel corners
  drawSheen();       // v0.6: rolling glow band (dotted, residue-free hops)
  tft.resetViewport();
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
  // v0.6 degauss flash: 400ms of bright interference bars (random horizontal
  // bands over a glow frame) — the "wobble and settle" a real tube does
  for (int i = 0; i < 8; i++) {          // ~400ms at 50ms/hop
    if (i == 0) tft.fillScreen(C_GLOW);
    for (int b = 0; b < 3; b++) {        // degauss interference lines
      int y = random(0, 230);
      tft.drawFastHLine(0, y, 240, C_LILAC);
      tft.drawFastHLine(0, y + 1, 240, C_WHITE);
    }
    delay(50);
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
  tft.drawString("DEGAUSS OK", 6, 104);
  delay(700);
  tft.fillScreen(C_BG);
  // title banner: double-box, 80s computer nameplate
  tft.drawRect(20, 40, 200, 60, C_GLOW);
  tft.drawRect(24, 44, 192, 52, C_PUR);
  tft.setTextColor(C_GLOW, C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("ZARIGATA", 120, 60);
  tft.setTextColor(C_LILAC, C_BG);
  tft.drawString("ROM v" ROM_VERSION, 120, 84);
  drawPetFrame();
  drawScanlines();
}

// ---------- public API ----------
void uiInit() {
  tft.init();
  tft.setRotation(0);
  tft.loadFont(ZARIGATA_FONT);   // custom Menlo 22px AA; all drawString calls use it
  petSpriteInit();               // 4bpp sprite buffer for the pet (flicker-free)
  // static boot palette (24h drift re-tunes once SNTP lands)
  cBg = tft.color565(RGB888_BG); cPur = tft.color565(RGB888_PUR); cGlow = tft.color565(RGB888_GLOW);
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
  if (pageSwitchMs == 0) pageSwitchMs = nowMs;  // arm on first frame, not boot

  // v0.4 CRT-care: orbit steps, pipboy bob, night dimming, palette drift
  orbitStep();
  bobStep();
  nightCheck();
  paletteRefresh();
  breathStep();   // v0.6: tube breathing (backlight PWM, zero pixels)

  // auto-cycle pages every 8s (mupli-style ambient rotation, 5 pages in v0.6)
  if (nowMs - pageSwitchMs > 8000) { page = (page + 1) % 5; pageSwitchMs = nowMs; }

  // webhook takeover: fresh alert (<8s) interrupts ANY page; resumes after.
  bool whFresh = g_state.webhookMs && nowMs - g_state.webhookMs < 8000UL;
  if (whFresh != webhookShown) {
    webhookShown = whFresh;
    if (whFresh) { drawWebhook(); return; }
    drawPage();                       // leave takeover: restore the page fully
    lastPage = page;
  }
  if (webhookShown) { drawPetFrame(); return; }   // takeover holds: pet idle anim only

  // full redraw ONLY on real state change (never on a timer, never per-frame)
  bool full = page != lastPage
           || lastPetMode != (int8_t)g_state.petMode
           || lastNSessions != g_state.nSessions
           || lastDiscreet != g_state.discreet
           || lastFocusOn != g_state.focusOn
           || (g_state.hasDaily && strcmp(lastDaily, g_state.dailySummary) != 0)
           || (g_state.hasCrypto && strcmp(lastCrypto, g_state.cryptoLine) != 0)
           || ((g_state.webhookMs != 0) != lastHasWebhook);
  if (full) {
    lastPage = page;
    lastPetMode = (int8_t)g_state.petMode;
    lastNSessions = g_state.nSessions;
    lastDiscreet = g_state.discreet;
    lastFocusOn = g_state.focusOn;
    snprintf(lastDaily, sizeof(lastDaily), "%s", g_state.dailySummary);
    snprintf(lastCrypto, sizeof(lastCrypto), "%s", g_state.cryptoLine);
    lastHasWebhook = g_state.webhookMs != 0;
    drawPage();
  }

  // clock lives in the status bar: repaint its cell (all pages) when it changes
  {
    char hh[6]; clockHHMM(hh);
    if (strcmp(hh, lastClock) != 0) {
      tft.fillRect(168, 0, 70, 26, C_BAR_BG);      // clock cell in the bar
      tft.setTextColor(C_BAR_FG, C_BAR_BG);
      tft.setTextDatum(TR_DATUM);
      tft.drawString(hh, 236, 2);
      strcpy(lastClock, hh);
    }
  }

  if (page == 0) {
    drawPetFrame();   // pet re-composited in RAM, one blit — flicker impossible
    if (g_state.focusOn) drawFocusLine();  // string-gated, 1/s
  }
}
