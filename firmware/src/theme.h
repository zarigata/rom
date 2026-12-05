#pragma once
// Zaragata ROM — theme: 80s CRT phosphor terminal, Zarigata purple brand.
// Screen is a "purple phosphor monitor": near-black tube, glowing lilac text,
// scanlines burned in, inverted amber-free status bar (inverted = phosphor bg).
#include <Arduino.h>

// Brand anchors (web) — screen uses phosphor derivatives below
#define Z_PURPLE    0x6B46C1
#define Z_GLOW      0x9F7AEA
#define Z_LILAC     0xE9D8FD

// 8-bit RGB forms (ui.h builds RGB565 from these)
// CRT tube: not pure black — a faint purple glow floor (#140A28), the
// "phosphor afterglow" of an 80s tube. True black looked LCD-flat.
#define RGB888_BG   0x14, 0x0A, 0x28
#define RGB888_PUR  0x6B, 0x46, 0xC1
#define RGB888_GLOW 0x9F, 0x7A, 0xEA

// Device identity
#define ROM_NAME    "Zarigata ROM"
#define ROM_VERSION "0.4.0"

// ---------- 24h palette drift ----------
// CRT phosphor hue drifts ±18° around purple (260°) over a full day:
// 0.0025°/min — invisible in real time, unmistakable in a long time-lapse.
// Reapplied when drawPage runs (pages rotate every 8s, so it's free).
// Integer degree math: no float, no sin; hue->RGB via the classic 60°-sector
// piecewise-linear approximation. Values: 0-359 hue, S/V fixed per color.
static inline void hue2rgb(int16_t hue, uint8_t s, uint8_t v,
                            uint8_t& r, uint8_t& g, uint8_t& b) {
  int16_t h = ((hue % 360) + 360) % 360;
  uint8_t c = (v * s) / 255;             // chroma
  int16_t hp = (h * 6) / 60;             // sector 0..5
  int16_t rem = (h * 6) % 60;            // 0..59 within sector
  uint8_t x = (c * rem) / 60;            // intermediate
  uint8_t m = v - c;                     // value floor
  int8_t rp, gp, bp;
  switch (hp) {
    case 0:  rp = c; gp = x; bp = 0; break;
    case 1:  rp = x; gp = c; bp = 0; break;
    case 2:  rp = 0; gp = c; bp = x; break;
    case 3:  rp = 0; gp = x; bp = c; break;
    case 4:  rp = x; gp = 0; bp = c; break;
    default: rp = c; gp = 0; bp = x; break;
  }
  r = rp + m; g = gp + m; b = bp + m;
}

// epoch seconds -> hue (260 + drift); pure, host-testable
static inline int16_t paletteHue(uint32_t epoch) {
  // full-day sine: 0 at midnight, +18 at 06:00, 0 at noon, -18 at 18:00.
  // Smooth (no sign-flip jump), 64 phase steps — continuity is the contract.
  // ponytail: 64-entry int table; finer if a timelapse ever shows banding
  static const int8_t T[64] = {0,2,4,5,7,9,10,12,13,14,15,16,17,17,18,18,
                               18,18,17,17,16,15,14,13,12,10,9,7,5,4,2,0,
                               0,-2,-4,-5,-7,-9,-10,-12,-13,-14,-15,-16,-17,-17,-18,-18,
                               -18,-18,-17,-17,-16,-15,-14,-13,-12,-10,-9,-7,-5,-4,-2,0};
  uint32_t dayS = epoch % 86400UL;
  return 260 + T[(dayS * 64UL) / 86400UL];
}
