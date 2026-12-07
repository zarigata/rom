// hermes-miniscreen — main entry.
// Multi-board ESP8266/ESP32 WiFi AI mini-screen for the Hermes agent.
// Select board with -DBOARD=<name> (platformio.ini env).
#include "boards.h"
#include "net.h"
#include "state.h"
#include "display.h"

#include <TFT_eSPI.h>
TFT_eSPI tft;

MiniState g_state;

// board_name() — returns the compile-time board string for display/docs.
const char* board_name() { return BOARD_NAME; }

void setup() {
  randomSeed(micros());
  tft.init();
  tft.setRotation(0);
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("hermes-miniscreen", 8, 8);
  tft.drawString("board: " + String(BOARD_NAME), 8, 28);

  eepromLoad();                  // load or mint pair code
  joinWifi();                    // provision AP if no creds, else STA
  configBegin();                 // open UDP config port (7770)

  // start showing the screen immediately
  displayInit();
}

void loop() {
  netLoop();       // discovery broadcast + config listener
  displayLoop();   // redraw on change + auto-cycle pages
  yield();
}
