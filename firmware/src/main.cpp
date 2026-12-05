// Zarigata ROM — main entry.
// Hardware: GeekMagic SmallTV Ultra / JUZIPi SD PRO (ESP8266, ST7789V 240x240).
// Theme: zarigata.com (dark purple, neon glow, terminal).
// N.B. net.h MUST come before TFT_eSPI/ui.h: TFT_eSPI defines FS_NO_GLOBALS,
// which suppresses the global FS using-decls that ESP8266WebServer.h needs.
#include "theme.h"
#include "state.h"
#include "net.h"
#include <TFT_eSPI.h>
#include "ui.h"

TFT_eSPI tft;
AgentState g_state;

void setup() {
  uiInit();                     // tft.init(): ST7789 init; ends with BL=HIGH (off)
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, LOW);    // smalltv: backlight active-low = ON (after init's HIGH)
  uiDrawBoot("wifi...", "");
  netSetup();
  char pair[24];
  snprintf(pair, sizeof(pair), "pair: %s", netPairCode());
  uiDrawBoot(netIP(), pair);
}

void loop() {
  netLoop();
  uiLoop();
  yield();
}
