#pragma once
#include <Arduino.h>
#include "boards.h"

// Shared state between net, display, and main.
// One struct, one source of truth — every module reads/writes here.
struct MiniState {
  char pair[PAIR_CODE_LEN + 1] = "0000";  // 4-digit pairing code
  uint32_t pairedIP = 0;                  // 0 = not paired yet
  bool paired = false;
  char ipStr[16] = "";                    // device's own IP (dotted quad)

  // Data pushed by hermesd (Hermes agent output)
  int todos = 0;                          // pending to-do count
  char tasks[96] = "";                    // compact task list string
  float tps = 0.0f;                       // tokens per second
  char uptime[32] = "";                   // Hermes uptime string

  uint32_t lastUpdateMs = 0;              // last config packet received
};

extern MiniState g_state;
