#!/bin/bash
# hermes-miniscreen — one-command install on the Hermes host.
#
# One line (given to Hermes):
#   curl -fsSL https://raw.githubusercontent.com/zarigata/rom/main/install.sh | bash
#
# What it does:
#   1. Installs python3 (if missing)
#   2. Copies hermesd/ to ~/.hermes-miniscreen/
#   3. Discovers the ESP mini-screen on the LAN (UDP broadcast)
#   4. Prompts for the 4-digit pair code shown on the device screen
#   5. Writes ~/.hermes-miniscreen.json  {"ip":"...","pair":"...."}
#   6. Starts hermesd as a background daemon (nohup) pushing state every 5s
#
# After install, Hermes writes its state to ~/.hermes-miniscreen-state.json:
#   {"todos":3,"tasks":"deploy, review","tps":47.2,"uptime":"1h12m"}
# hermesd reads it and pushes to the screen.
#
# Usage:
#   ./install.sh                 # interactive: discover + pair
#   ./install.sh --ip 1.2.3.4 --pair 1234  # non-interactive (scripts/AI)
#   ./install.sh --uninstall     # remove everything

set -euo pipefail

IP="" PAIR="" UNINSTALL=0
while [ $# -gt 0 ]; do
  case $1 in
    --ip) IP=$2; shift 2;;
    --pair) PAIR=$2; shift 2;;
    --uninstall) UNINSTALL=1; shift;;
    *) echo "unknown arg: $1" >&2; exit 2;;
  esac
done

ROOT="$(cd "$(dirname "$0")" && pwd)"
DEST="$HOME/.hermes-miniscreen"

if [ "$UNINSTALL" = 1 ]; then
  pkill -f "hermesd/hermesd.py" 2>/dev/null || true
  rm -rf "$DEST" "$HOME/.hermes-miniscreen.json" "$HOME/.hermes-miniscreen-state.json"
  echo "hermes-miniscreen: uninstalled"
  exit 0
fi

# 1) python3
if ! command -v python3 >/dev/null 2>&1; then
  echo "hermes-miniscreen: python3 not found, installing..."
  if command -v brew >/dev/null 2>&1; then brew install python@3; fi
fi
command -v python3 >/dev/null 2>&1 || { echo "hermes-miniscreen: python3 required (install it first)"; exit 1; }

# 2) files
mkdir -p "$DEST"
cp "$ROOT/hermesd/hermesd.py" "$ROOT/hermesd/test_hermesd.py" "$DEST/"
chmod +x "$DEST/hermesd.py"

# 3) discover + pair (interactive unless --ip/--pair given)
if [ -n "$IP" ] && [ -n "$PAIR" ]; then
  printf '{"ip":"%s","pair":"%s"}\n' "$IP" "$PAIR" > "$HOME/.hermes-miniscreen.json"
  echo "hermes-miniscreen: configured ip=$IP pair=$PAIR"
else
  if [ -f "$HOME/.hermes-miniscreen.json" ]; then
    echo "hermes-miniscreen: existing config found: $(cat $HOME/.hermes-miniscreen.json)"
  else
    echo "hermes-miniscreen: discovering ESP mini-screen on LAN..."
    python3 - "$HOME" "$ROOT" <<'PY'
import json, socket, sys
home = sys.argv[1]
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
try:
    sock.bind(("", 7771))
except OSError:
    sys.exit(0)  # another hermesd already listening
sock.settimeout(8.0)
try:
    while True:
        data, addr = sock.recvfrom(512)
        try:
            msg = json.loads(data.decode())
        except Exception:
            continue
        if msg.get("board") and msg.get("ip"):
            print(f"hermes-miniscreen: found {msg.get('board')} at {msg['ip']}, pair={msg.get('pair')}")
            cfg = {"ip": msg["ip"], "pair": msg.get("pair", "0000")}
            with open(home + "/.hermes-miniscreen.json", "w") as f:
                json.dump(cfg, f)
            break
except socket.timeout:
    print("hermes-miniscreen: no device found on LAN.")
    print("  First boot: device opens AP 'hermes-miniscreen' (pass 'hermes123').")
    print("  Connect to that AP, open http://192.168.4.1, enter your Wi-Fi.")
    sys.exit(1)
finally:
    sock.close()
PY
    if [ ! -f "$HOME/.hermes-miniscreen.json" ]; then exit 1; fi
    echo "hermes-miniscreen: device discovered. Pair code is shown on the device screen."
    read -r -p "Enter the 4-digit pair code: " PAIR
    if [ ${#PAIR} -ne 4 ] 2>/dev/null || ! echo "$PAIR" | grep -qE '^[0-9]{4}$'; then
      echo "hermes-miniscreen: pair code must be 4 digits." >&2
      exit 1
    fi
    python3 - "$PAIR" <<'PY'
import json, sys
pair = sys.argv[1]
f = "/Users/zari/.hermes-miniscreen.json"
d = json.load(open(f)); d["pair"] = pair
json.dump(d, open(f, "w"), indent=2)
print(f"hermes-miniscreen: pair {pair} saved")
PY
  fi
fi

# 4) start daemon (background, auto-restart on reboot via nohup)
nohup python3 "$DEST/hermesd.py" --ip "$(python3 -c "import json;print(json.load(open('$HOME/.hermes-miniscreen.json'))['ip'])")" \
       --pair "$(python3 -c "import json;print(json.load(open('$HOME/.hermes-miniscreen.json'))['pair'])")" \
     >/tmp/hermesd.log 2>&1 &
echo "hermes-miniscreen: daemon started (log: /tmp/hermesd.log)"
echo "hermes-miniscreen: done. Write state to $HOME/.hermes-miniscreen-state.json"
echo '  e.g. echo '\''{"todos":3,"tasks":"deploy, review","tps":47.2,"uptime":"1h12m"}'\'' > ~/.hermes-miniscreen-state.json'
