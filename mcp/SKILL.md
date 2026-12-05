# Zarigata pet control (AI skill)

Drive the Zarigata desk-pet device (240x240 ESP8266 screen) on the user's LAN.
Device config lives in `~/.zarigata.json` (written by `install.sh`):
`{"ip":"192.168.1.x","pair":"1234"}`. Read it first; if missing, ask the user
for the IP + the 4-digit code shown on the device screen (or its web page `http://<ip>/`).

## Actions

UDP JSON to port 7770 (python one-liner or the MCP tools if installed):

- Alert / notify (`send_alert`): `{"p":"<pair>","w":"<msg <=60ch>"}` — fullscreen
  "!" banner on the pet screen for 8s, then returns to normal. Use for build
  results, reminders, anything the human should glance at.
- Focus (`start_focus` / `stop_focus`): `{"p":"<pair>","f":1}` starts pomodoro
  25m/5m x4 (pet wears headphones); `"f":0` stops.
- Discreet (`toggle_discreet`): `{"p":"<pair>","x":1}` toggles hiding of
  commands/paths on screen.
- Sessions/status feed comes from the daemon (`daemon/daemon.py <ip> <pair>`),
  which streams Claude/Codex/Cursor/OpenCode/GitHub/PC/crypto state every 5s.

Read-only status: `GET http://<ip>/api` → JSON with `rom, paired, sessions,
petMode, focusOn, discreet, pc, crypto, webhook`.

## Etiquette

- Send alerts only when something is truly done or needs the human — the pet
  interrupts whatever screen is showing.
- One-shot flags (`f`, `x`) ride a single datagram; the daemon's steady loop
  never repeats them.
- If `/api` is unreachable, the device is offline — say so, don't retry spam.

Verify after acting: fetch `/api` and confirm the field you set (`webhook`,
`focusOn`, `discreet`) flipped. If it didn't, the pair code is wrong (it
regenerates on every device reboot — re-read it from the screen or `http://<ip>/`).

Self-test (no device needed): `python3 mcp/zarigata_mcp.py --selftest`.
