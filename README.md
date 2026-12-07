# hermes-miniscreen

Generic WiFi AI mini-screen for the **Hermes agent**. One-line install on the
Hermes host discovers the ESP device on your LAN, pairs via a 4-digit code,
and streams to-dos, tasks, tokens-per-second (TPS), uptime and more to the
mini screen.

```
Hermes agent (any device)
  └─ writes state JSON to ~/.hermes-miniscreen-state.json
hermesd (Python stdlib daemon)
  ├─ discovers the ESP on the LAN (UDP broadcast)
  ├─ pairs via 4-digit code shown on the device screen
  └─ pushes state to the device every 5s (UDP port 7770)
ESP8266 / ESP32 + SPI TFT
  ├─ Wi-Fi provisioning (AP captive portal)
  ├─ pairs via code (persisted across reboots)
  └─ renders to-dos, tasks, TPS, uptime on rotating pages
```

## Supported hardware

| Board env | MCU | Display | Resolution |
|-----------|-----|---------|------------|
| `smalltv_st7789` | ESP-12F (ESP8266) | ST7789 | 240×240 |
| `esp32_st7789`   | ESP32   | ST7789 | 240×240 |
| `esp32_ili9341`  | ESP32   | ILI9341| 240×320 |

Add a new board: one entry in `firmware/src/boards.h` + one env in
`firmware/platformio.ini`. No other changes needed.

## Data contract

Hermes writes its state to `~/.hermes-miniscreen-state.json` (any shape,
hermesd reads the keys it knows):

```json
{"todos": 3, "tasks": "deploy, review, test", "tps": 47.2, "uptime": "1h12m"}
```

hermesd wraps it and sends to the device:

```json
{"p":"<pair>","todos":3,"tasks":"deploy, review, test","tps":47.2,"uptime":"1h12m"}
```

Keys: `todos` (int), `tasks` (string, ≤96 chars), `tps` (float), `uptime`
(string, ≤32 chars). Missing keys default to zero/empty.

## Install (one line)

Given to Hermes:

```bash
curl -fsSL https://raw.githubusercontent.com/zarigata/rom/main/install.sh | bash
```

Or locally:

```bash
./install.sh                  # interactive: discover + pair
./install.sh --ip 1.2.3.4 --pair 1234  # non-interactive (scripts/AI)
./install.sh --uninstall      # remove everything
```

What install does:

1. Ensures python3 is installed
2. Copies `hermesd/` to `~/.hermes-miniscreen/`
3. Discovers the ESP mini-screen on the LAN (UDP broadcast, port 7771)
4. Prompts for the 4-digit pair code shown on the device screen
5. Writes `~/.hermes-miniscreen.json` `{"ip":"...","pair":"...."}`
6. Starts `hermesd` in the background (`nohup`, log at `/tmp/hermesd.log`)

After install, the device screen shows the pair code until paired. Once
paired, hermesd pushes Hermes state every 5s and the screen rotates through
HOME / TASKS / TPS / INFO pages every 10s.

## First boot (device)

No stored Wi-Fi → the ESP opens AP `hermes-miniscreen` (pass `hermes123`) for
60s:

1. Phone/laptop: join `hermes-miniscreen`, open `http://192.168.4.1`.
2. Enter your 2.4 GHz SSID + password → device saves and reboots into it.
3. Screen shows the device IP and the 4-digit pairing code.
4. Run `install.sh` on the Hermes host, enter the pair code when prompted.

## Firmware build & flash

```bash
cd firmware
pio run -e smalltv_st7789        # build (default)
pio run -e esp32_st7789          # ESP32 + ST7789
pio run -e esp32_ili9341         # ESP32 + ILI9341
pio run -t upload -e smalltv_st7789  # build + flash (primary board)
```

ESP32 builds: `pio run -e esp32_st7789` and `pio run -e esp32_ili9341` hit a known TFT_eSPI library compatibility issue with the newer ESP32 Arduino core (`VSPI_HOST` renamed to `SPI3_HOST`). Fix when ESP32 hardware is actually targeted: add a `User_Setup.h` or pin-compatible driver. The ESP8266/SmallTV path is fully functional.

OTA: once the device is on your Wi-Fi, open `http://<device-ip>/update` and
upload `firmware/.pio/build/<env>/firmware.bin`.

## Files

- `firmware/src/boards.h` — board/display pin configs (`smalltv_st7789`,
  `esp32_st7789`, `esp32_ili9341`)
- `firmware/platformio.ini` — PlatformIO build envs (one per board)
- `firmware/src/main.cpp` — setup/loop, Wi-Fi, UDP, display init
- `firmware/src/net.h` — Wi-Fi provisioning, pairing (EEPROM), UDP discovery +
  config listener
- `firmware/src/state.h` — shared state struct (pair, todos, tasks, tps, uptime)
- `firmware/src/display.h` — screen rendering (HOME/TASKS/TPS/INFO pages)
- `hermesd/hermesd.py` — Python stdlib daemon: discover, pair, read Hermes
  state, push config every 5s
- `hermesd/test_hermesd.py` — assert-based self-check (no network/device)
- `install.sh` — one-line installer (deps, discover, pair, launch)
- `README.md` — this file

## Ponytail notes

- Stdlib-only Python daemon (no new deps).
- UDP broadcast discovery (no mDNS/zeroconf) — upgrade path: add `zeroconf`
  if broadcast fails on some networks.
- Pairing is a 4-digit code over UDP with no lockout — fine on a home LAN.
- Plain EEPROM/NVS for the pair code (no magic+crc) — add if a reflash ever
  returns garbage codes.
- Screen redraws only on state change (no timer redraws); pages auto-cycle
  every 10s.

## Tests

```bash
python3 hermesd/test_hermesd.py   # assert self-check, no device needed
cd firmware && pio run             # firmware compiles for all envs
```
