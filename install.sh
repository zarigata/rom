#!/bin/bash
# Zarigata ROM — one-command install: daemon + MCP config for Claude Desktop.
# Usage: curl -fsSL https://raw.githubusercontent.com/zarigata/rom/main/install.sh | bash
# Or run locally: ./install.sh 192.168.1.x 1234
# (args optional if ~/.zarigata.json already exists; the LaunchAgent runs the
# daemon with NO args — it self-configures from ~/.zarigata.json)
set -euo pipefail
IP=${1:-${ZARIGATA_IP:-}}
PAIR=${2:-${ZARIGATA_PAIR:-}}
ROOT="$(cd "$(dirname "$0")" && pwd)"

# 1) device config (shared by daemon + MCP)
if [ -n "$IP" ] && [ -n "$PAIR" ]; then
  printf '{"ip":"%s","pair":"%s"}\n' "$IP" "$PAIR" > ~/.zarigata.json
fi
if [ ! -f ~/.zarigata.json ]; then
  echo "zarigata: no device config."
  echo "  re-run:  ./install.sh <device-ip> <pair-code>"
  exit 1
fi
echo "zarigata: device = $(cat ~/.zarigata.json)"

# 2) MCP server into Claude Desktop + Claude Code + Cursor (any found)
py="$ROOT/mcp/zarigata_mcp.py"
[ -f "$py" ] || py="$(cd "$ROOT" && ls mcp/zarigata_mcp.py 2>/dev/null || echo "$ROOT/../mcp/zarigata_mcp.py")"
py="$(cd "$(dirname "$py")" && pwd)/zarigata_mcp.py"   # resolve absolute

add_mcp() {  # add_mcp <config.json>
  local f=$1
  [ -f "$f" ] || return 0
  python3 - "$f" "$py" <<'EOF'
import json, sys
f, py = sys.argv[1], sys.argv[2]
d = json.load(open(f))
d.setdefault("mcpServers", {})["zarigata"] = {
    "command": sys.executable, "args": [py]}
json.dump(d, open(f, "w"), indent=2)
print(f"  mcp: {f}")
EOF
}

echo "zarigata: wiring MCP clients"
add_mcp ~/Library/Application\ Support/Claude/claude_desktop_config.json
# Claude Code + Cursor take it from the CLI flag (below) or user mcp.json:
for cfg in ~/.claude.json ~/.cursor/mcp.json; do
  [ -f "$cfg" ] && add_mcp "$cfg"
done
command -v claude >/dev/null && claude mcp add zarigata -- "$py" 2>/dev/null || true

# 3) LaunchAgent for the daemon (auto-start, auto-restart)
# Install daemon to ~/.zarigata: macOS TCC blocks LaunchAgents from reading
# ~/Desktop (sandbox "Operation not permitted"), and curl|bash users may not
# keep the repo around. install.sh is the sync point for updates.
mkdir -p ~/.zarigata
cp "$ROOT/daemon/daemon.py" ~/.zarigata/daemon.py
cat > ~/Library/LaunchAgents/com.zarigata.daemon.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>com.zarigata.daemon</string>
  <key>ProgramArguments</key><array>
    <string>python3</string>
    <string>$HOME/.zarigata/daemon.py</string>
  </array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><true/>
  <key>StandardOutPath</key><string>/tmp/zarigata-daemon.log</string>
  <key>StandardErrorPath</key><string>/tmp/zarigata-daemon.err</string>
</dict></plist>
PLIST
launchctl unload ~/Library/LaunchAgents/com.zarigata.daemon.plist 2>/dev/null || true
launchctl load ~/Library/LaunchAgents/com.zarigata.daemon.plist
echo "zarigata: daemon LaunchAgent loaded (log: /tmp/zarigata-daemon.log)"
echo "zarigata: done. Pet is live."
