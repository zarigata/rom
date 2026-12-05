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
#define ROM_VERSION "0.3.0"
