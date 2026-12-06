// Zarigata ROM — state shared between network/UI modules.
#pragma once
#include <Arduino.h>
#include "theme.h"

// Backlight polarity: active-LOW on this board (main.cpp: digitalWrite(LOW)=on).
// analogWrite uses active-high semantics, so invert here — the single place
// that knows the polarity, so night/find/restore never fight over it.
static void setBacklightBrightness(uint8_t pct) {   // 0..100
  int val = 255 - (255 * pct) / 100;                 // active-low: invert
  if (val < 0) val = 0;
  analogWrite(TFT_BL, val);
}

enum PetMode { PET_IDLE, PET_WORKING, PET_ALERT, PET_DONE };

struct ZSession {
  char agent[10];    // "claude", "codex", ...
  char task[64];     // "Bash · npm test"
  uint32_t since;    // seconds since epoch (daemon clock) or millis-based
  bool needsYou;     // agent is waiting for user input
  uint8_t state;     // v0.5 hook state: 0 unknown, 1 running, 2 done,
                     // 3 perm, 4 question, 5 fail (colors in ui.h)
};

struct AgentState {
  static const int MAX_SESSIONS = 6;
  ZSession sessions[MAX_SESSIONS];
  int nSessions = 0;
  bool hasLimits = false;
  uint8_t limitPct5h = 0;    // 0-100
  uint8_t limitPctWeek = 0; // 0-100
  char limitWindow[16];     // "3h12m left" etc, from daemon
  bool hasDaily = false;
  char dailySummary[48];    // "8 tasks · 2h14m"
  uint32_t lastUpdateMs = 0;
  PetMode petMode = PET_IDLE;
  // clock (SNTP, set async in netLoop)
  bool hasClock = false;
  uint32_t clockEpoch = 0;   // epoch seconds captured at clockSetMs
  uint32_t clockSetMs = 0;
  // focus timer (mupli parity: 25/5 x 4, counted on-device with millis)
  bool focusOn = false;
  uint32_t focusStartMs = 0; // start of the CURRENT phase
  uint8_t focusPhase = 0;    // 0..7: even = work 25m, odd = break 5m
  // discreet mode (mupli parity: hide commands/paths from the screen)
  bool discreet = false;
  // v0.3 "apps" (80s edition): PC usage, crypto, webhook alerts
  bool hasPc = false;        // daemon reports Mac CPU/RAM
  uint8_t pcCpu = 0;         // 0-100
  uint8_t pcRam = 0;         // 0-100
  bool hasCrypto = false;
  char cryptoLine[40];       // "BTC 97.4k +2.1%" — one compact line
  char webhookMsg[64];       // last alert from other devices ("kitchen: kettle!")
  uint32_t webhookMs = 0;    // when it arrived (fades after 5 min)
  // v0.4 CRT-care: burn-in orbit + night dimming
  int8_t orbX = 0, orbY = 0; // current pixel offset (Lissajous ±2px, 30s steps)
  bool night = false;        // 22:00-06:00 local (backlight dimmed)
  int8_t bobY = 0;           // v0.5 pipboy bob: ±1px slow vertical drift (700ms/step)
};

extern AgentState g_state;
