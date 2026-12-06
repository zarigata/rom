# Zarigata ROM

Mupli-inspired clone for the same hardware (GeekMagic SmallTV Ultra / JUZIPi SD PRO: ESP-12F ESP8266, 1.54" 240x240 ST7789V IPS) — now a **purple-phosphor 80s CRT terminal** with the [zarigata.com](https://www.zarigata.com) identity: BF1 hooded-avatar pet, scanlines, BIOS boot, inverted status bar.

```
firmware/   PlatformIO project (the ROM itself)
daemon/     Mac-side: agent sessions, PC stats, crypto, webhook -> UDP JSON
mcp/        MCP server (stdio, zero deps) so AI clients drive the pet
tools/      mksprite.py, mkfont.py, simulator.html (web screen tester)
install.sh  one-command: device config + MCP wiring + daemon LaunchAgent
```

![simulator](tools/simulator-preview.png)

> **Warning**: third-party firmware can brick a Mupli device permanently (their own docs warn this). You opted in; if it dies, that's on this repo, not them. Mupli is an independent project — this clone is not affiliated with it.

## 1. Flash

The device has no usable serial port from the Mac (the ATSAM dongle is unrelated). Two paths:

**OTA via the device's web page (recommended, matches Mupli's flow):**
1. First flash only: the device must be in the Zarigata ROM already, or flash once over the SmallTV's stock updater — see the [smalltv-mod flashing docs](https://kittipitch.github.io/smalltv-mod/getting-started/flashing/) for the initial UART method if you're starting from stock firmware.
2. Once Zarigata ROM runs: open `http://<device-ip>/update` and upload `firmware/.pio/build/zarigata_geekmagic/firmware.bin`.

**Serial (if you opened the case and wired a UART header):**
```
cd firmware && pio run -t upload   # uses /dev/cu.usbmodem214201 from platformio.ini
```

Build only: `cd firmware && pio run`

## 2. First boot / Wi-Fi

No stored Wi-Fi → device opens AP `ZarigataROM` (pass `zarigata`) for 60s (restarts until a phone joins).
1. Phone: join `ZarigataROM`, browse to `http://192.168.4.1`.
2. Enter your 2.4 GHz SSID + password → device saves to EEPROM and reboots into it.
3. Screen shows the device IP and the 4-digit pairing code.

## 3. Pair the daemon

```
cd daemon
./daemon.py <device-ip> <pair-code>          # live: all sources below
./daemon.py --demo <device-ip> <pair-code>   # one fake session per source
./daemon.py --selftest                       # no network, prints payload
```

First datagram with the right code pairs the daemon's IP (stored in EEPROM; only that IP is accepted after). Sessions appear on screen; pet goes `working` (typing dots), `NEEDS YOU` (glitch + wide eyes), or idle. Needs-you sessions sort to the top (v0.2).

Run it persistently:
```
nohup ./daemon.py <ip> <code> >/tmp/zarigata.log 2>&1 &
```

## Sources (v0.6)

| Source | What it reads | needs-you |
|---|---|---|
| Claude Code | `~/.claude/projects/*/*.jsonl` (last 15 min) | last role = assistant + idle 20s |
| Codex | `~/.codex/sessions/**/rollout-*.jsonl` + `session_meta` cwd (v0.6: real project names) | same heuristic |
| Cursor | `state.vscdb` `composerHeaders` (last 15 min, not archived) | `hasUnreadMessages` / `hasBlockingPendingActions` — real signals |
| OpenCode | `~/.local/share/opencode/opencode.db` `session_v2` (last 15 min) | — |
| Antigravity | `~/.gemini/antigravity/conversations/*.db` (v0.6, immutable=1 reads) — cwd from the trajectory metadata blob | — (no signal exists) |
| GitHub | `gh api`: your open PRs + latest CI run of `zarigata/RA` (60s cache, `gh` CLI auth required) | PR open >1 day, or CI run not `success` |
| PC usage | `host_processor_info` tick deltas via ctypes (v0.6: real instantaneous CPU%), `vm_stat` + `sysctl` RAM | — |
| Crypto | CoinGecko simple price (BTC/ETH/SOL, 60s cache, no key) | — |
| Webhook | `POST http://<mac>:7771/ {"msg":"kettle done"}` — any device on the LAN | banner 5 min |

What Mupli can't do that this does: Cursor needs-you detection (their compat table says "sem 'precisa de você'" for Cursor), any OpenCode DB read, GitHub PR/CI on device, PC hardware stats, crypto ticker, inbound webhook, and a zero-dependency MCP server.

## 5. MCP (AI drives the pet)

`mcp/zarigata_mcp.py` speaks stdio JSON-RPC with 5 tools: `send_alert`, `start_focus`, `stop_focus`, `toggle_discreet`, `device_status`. Zero pip deps — pure stdlib.

```
./install.sh <device-ip> <pair-code>   # writes ~/.zarigata.json, wires Claude
                                        # Desktop/Claude Code/Cursor, loads daemon
python3 mcp/zarigata_mcp.py --selftest # no device needed
```

Then in any MCP client: *"start a focus session"* / *"tell the pet the build is green"* — the pet shows it.

Webhook from other devices (no MCP needed):
```
curl -X POST http://<mac-ip>:7771/ -d '{"msg":"kitchen: kettle!"}'
curl "http://<mac-ip>:7771/?msg=laundry+done"
```

## Tests

```
python3 daemon/test_daemon.py        # sqlite fixtures (real schemas) + gh payloads + protocol
python3 firmware/test_protocol.py   # device parse rules + needs-you-first sort
cd firmware && pio run               # firmware builds
```

## 4. Pet & theme (80s edition)

- Screen: purple-phosphor CRT — tube `#140A28` (faint glow floor, not LCD-black), scanlines every 3px, inverted phosphor status bar, BIOS-style POST boot ("MEM 64K OK", "DEGAUSS OK") — `firmware/src/theme.h`, `firmware/src/ui.h`.
- Pet: BF1 avatar from zarigata.com, 96x112 sprite composited in a 4bpp RAM buffer and blitted once per frame (zero flicker at 60fps). Regenerate: `python3 tools/mksprite.py bf1.png`.
- Font: Menlo 22px antialiased (4x supersampled), custom-built: `python3 tools/mkfont.py`.
- Pages rotate every 8s: HOME (pet+sessions+clock), LIMITS, DAY, SYS (PC bars + 3-line crypto + webhook banner), ZARI (BF1 avatar logo page — v0.6).
- CRT pack (v0.6): stepped bezel corners + vignette ring (square corners read as LCD), rolling sheen band (18px hops on the 700ms bob redraw — residue-free, period ~9s), backlight breathing 95-100% PWM over 12s, degauss flash at boot.
- Screen: ST7789V pins per SmallTV (MOSI=13, SCLK=14, DC=0, RST=2, BL=5 active-low, CS tied low) — `firmware/platformio.ini`.

## Known ceilings (ponytail notes)

- Antigravity has no needs-you signal (no hook system, blob carries no state) — poller is mtime + cwd only.
- Antigravity needs-you is read-only polling every 5s; the metadata blob is protobuf-scanned by string match (upgrade = real protobuf decode if Google changes the layout).
- Sheen hops in 18px steps, not smooth scroll — a per-frame band would tear over the pet sprite; upgrade = full framebuffer (impossible on ESP8266 at 240x240x16bpp).
- zarigata.com serves HTTP only (GitHub Pages CNAME/cert mismatch — HTTPS cert is for `*.github.io`); the repo `bf1.png` is byte-identical to the site avatar, so the asset is canonical.
- No Claude Code limits support yet (no stable local source) — `daemon/daemon.py:claude_limits()` returns None; upgrade by parsing the status line.
- Cursor/OpenCode needs-you is read-only polling every 5s (not event hooks); fine at this scale.
- `gh` polls every 60s, capped at 6 items — no notifications API, no review-comment detail.
- CPU% first call falls back to the loadavg proxy (needs two probes for a delta) — corrects itself from the second 5s cycle.
- Pairing is 4 digits over UDP with no lockout — fine on a home LAN.
- Webhook on :7771 is cleartext LAN-only, no token — upgrade = shared token if ever exposed beyond home.
- Crypto feed = 1 request/60s; CoinGecko public rate limits are fine at that.

## Self-checks

```
python3 daemon/daemon.py --selftest      # payload contract
cd firmware && pio run                   # firmware compiles
# on-device demo: boot with no daemon, daemon --demo shows the animated pet
```
