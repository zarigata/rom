#pragma once
// hermes-miniscreen — multi-board pin configs.
// Select a board with -DBOARD=<name> in platformio.ini build_flags.
// Supported: smalltv_st7789 (ESP-12F + ST7789 240x240),
//            esp32_st7789   (ESP32   + ST7789  240x240),
//            esp32_ili9341  (ESP32   + ILI9341 240x320).
#if !defined(smalltv_st7789) && !defined(esp32_st7789) && !defined(esp32_ili9341)
#error "Define -D<board> in platformio.ini (smalltv_st7789 | esp32_st7789 | esp32_ili9341)"
#endif

#if defined(smalltv_st7789)
  #if !defined(ARDUINO_ARCH_ESP8266)
  #error "smalltv_st7789 requires the esp8266 platform"
  #endif
  #define TFT_CS   -1
  #define TFT_DC    0
  #define TFT_RST   2
  #define TFT_BL    5     // active-low on SmallTV
  #define TFT_SCLK  14
  #define TFT_MOSI  13
  #define BL_ACTIVE_LOW 1
  #define BOARD_NAME "smalltv_st7789"
#elif defined(esp32_st7789)
  #if !defined(ARDUINO_ARCH_ESP32)
  #error "esp32_st7789 requires the esp32 platform"
  #endif
  #define TFT_CS    5
  #define TFT_DC   16
  #define TFT_RST  17
  #define TFT_BL   21     // active-high on most ESP32 TFT shields
  #define TFT_SCLC 18     // SPI clock
  #define TFT_MOSI 23
  #define BL_ACTIVE_LOW 0
  #define BOARD_NAME "esp32_st7789"
#elif defined(esp32_ili9341)
  #if !defined(ARDUINO_ARCH_ESP32)
  #error "esp32_ili9341 requires the esp32 platform"
  #endif
  #define TFT_CS    5
  #define TFT_DC   16
  #define TFT_RST  17
  #define TFT_BL   21
  #define TFT_SCLC 18
  #define TFT_MOSI 23
  #define BL_ACTIVE_LOW 0
  #define BOARD_NAME "esp32_ili9341"
#endif

// ---------- screen geometry ----------
#if defined(esp32_ili9341)
  #define TFT_WIDTH  240
  #define TFT_HEIGHT 320
#else
  #define TFT_WIDTH  240
  #define TFT_HEIGHT 240
#endif

// ---------- network ----------
#define UDP_PORT 7770        // hermesd -> device JSON
#define DISCOVER_PORT 7771   // device -> hermesd broadcast discovery
#define PAIR_CODE_LEN 4

// ---------- pairing state (persisted) ----------
// ponytail: plain EEPROM/NVS, no magic+crc yet — add when a reflash
// ever hand back garbage pair codes (same ceiling as the old Zarigata ROM).
#define EEPROM_ADDR_PAIR 0
#define EEPROM_SIZE 128

// shared across modules
extern const char* board_name();
