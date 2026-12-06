#!/bin/bash
# Zarigata ROM — one-command install: daemon + live hooks + MCP (v0.5).
# Usage: curl -fsSL https://raw.githubusercontent.com/zarigata/rom/main/install.sh | bash
# Or locally: ./install.sh 192.168.1.101 9242
#   --code NNNN     pair code, no questions (scripts/AI)
#   --uninstall     remove daemon, hooks, backups restored
#   --no-pair       install only; keep existing ~/.zarigata.json
#
# The LaunchAgent runs the daemon with NO args — it self-configures from
# ~/.zarigata.json. v0.5 wires LIVE HOOKS into all four AIs (Mupli parity):
#   Claude Code  ~/.claude/settings.json       (hook events -> zarigata-hook.py)
#   Codex        ~/.codex/hooks/hooks.json     (plugin-style dir, v0.147+)
#   Cursor       ~/.cursor/hooks.json          (sessionStart..stop)
#   OpenCode     ~/.config/opencode/plugins/   (event plugin, fire-and-forget)
# Every touched config gets a .zarigata-backup copy (first install only).
set -euo pipefail
IP="" PAIR="" UNINSTALL=0 NO_PAIR=0
while [ $# -gt 0 ]; do
  case $1 in
    --code) PAIR=$2; shift 2;;
    --ip) IP=$2; shift 2;;
    --uninstall) UNINSTALL=1; shift;;
    --no-pair) NO_PAIR=1; shift;;
    *) IP=${1:-}; [ $# -gt 1 ] && PAIR=$2 && shift; shift;;
  esac
done
ROOT="$(cd "$(dirname "$0")" && pwd)"

if [ "$UNINSTALL" = 1 ]; then
  launchctl unload ~/Library/LaunchAgents/com.zarigata.daemon.plist 2>/dev/null || true
  rm -f ~/Library/LaunchAgents/com.zarigata.daemon.plist ~/.zarigata/daemon.py \
        ~/.zarigata/zarigata-hook.py ~/.zarigata/opencode-plugin.js
  rm -rf ~/.codex/hooks/zarigata ~/.config/opencode/plugins/zarigata-opencode.js
  python3 - <<'EOF'
import json, os
for f, key in ((os.path.expanduser("~/.claude/settings.json"), "hooks"),
               (os.path.expanduser("~/.cursor/hooks.json"), "hooks")):
    if os.path.exists(f):
        d = json.load(open(f))
        h = d.get("hooks") or {}
        for ev in list(h):
            h[ev] = [g for g in h[ev] if "zarigata" not in json.dumps(g)]
            if not h[ev]: del h[ev]
        json.dump(d, open(f, "w"), indent=2)
        print(f"  unhooked: {f}")
EOF
  echo "zarigata: uninstalled (configs' .zarigata-backup kept)"
  exit 0
fi

# 1) device config
if [ -n "$IP" ] && [ -n "$PAIR" ]; then
  printf '{"ip":"%s","pair":"%s"}\n' "$IP" "$PAIR" > ~/.zarigata.json
elif [ "$NO_PAIR" != 1 ] && [ -f ~/.zarigata.json ] && [ -n "$PAIR" ]; then
  python3 -c "import json;d=json.load(open('$HOME/.zarigata.json'));d['pair']='$PAIR';json.dump(d,open('$HOME/.zarigata.json','w'))"
fi
[ -f ~/.zarigata.json ] || { echo "zarigata: no device config. re-run: $0 <ip> <pair>"; exit 1; }
echo "zarigata: device = $(cat ~/.zarigata.json)"

backup() { [ -f "$1" ] && [ ! -f "$1.zarigata-backup" ] && cp "$1" "$1.zarigata-backup" && echo "  backup: $1.zarigata-backup"; }

# 2) files into ~/.zarigata (TCC: LaunchAgents can't read ~/Desktop)
mkdir -p ~/.zarigata
cp "$ROOT/daemon/daemon.py" "$ROOT/daemon/zarigata-hook.py" "$ROOT/daemon/opencode-plugin.js" ~/.zarigata/
chmod +x ~/.zarigata/zarigata-hook.py

# 3) v0.5 live hooks — one wiring per AI, all pointing at the same script
HOOK="$HOME/.zarigata/zarigata-hook.py"
CLAUDE_EVENTS='SessionStart UserPromptSubmit PreToolUse PostToolUse PermissionRequest Stop SessionEnd'
wire_claude() {
  f=~/.claude/settings.json; [ -f "$f" ] || return 0; backup "$f"
  python3 - "$f" "$HOOK" $CLAUDE_EVENTS <<'EOF'
import json, sys
f, hook = sys.argv[1], sys.argv[2]
d = json.load(open(open(f).name))
h = d.setdefault("hooks", {})
for ev in sys.argv[3:]:
    entry = {"hooks": [{"type": "command", "command": f"python3 {hook}", "async": True}]}
    lst = h.setdefault(ev, [])
    if not any("zarigata" in json.dumps(g) for g in lst):
        lst.append(entry)
json.dump(d, open(f, "w"), indent=2)
print(f"  hooks: {f} ({' '.join(sys.argv[3:])})")
EOF
}
wire_cursor() {
  f=~/.cursor/hooks.json
  mkdir -p ~/.cursor; [ -f "$f" ] || echo '{}' > "$f"; backup "$f"
  python3 - "$f" "$HOOK" <<'EOF'
import json, sys
f, hook = sys.argv[1], sys.argv[2]
d = json.load(open(f))
h = d.setdefault("hooks", {})
for ev in ["sessionStart", "sessionEnd", "beforeSubmitPrompt",
           "postToolUse", "postToolUseFailure", "stop"]:
    entry = {"command": f"python3 {hook}"}
    lst = h.setdefault(ev, [])
    if not any("zarigata" in json.dumps(g) for g in lst):
        lst.append(entry)
json.dump(d, open(f, "w"), indent=2)
print(f"  hooks: {f} (cursor events)")
EOF
}
wire_codex() {
  d=~/.codex/hooks/zarigata
  mkdir -p "$d" && cat > "$d/hooks.json" <<HJ
{ "hooks": { "SessionStart": [{ "hooks": [{ "type": "command", "command": "python3 $HOOK" }] }],
  "UserPromptSubmit": [{ "hooks": [{ "type": "command", "command": "python3 $HOOK" }] }],
  "PreToolUse": [{ "hooks": [{ "type": "command", "command": "python3 $HOOK" }] }],
  "PostToolUse": [{ "hooks": [{ "type": "command", "command": "python3 $HOOK" }] }],
  "Stop": [{ "hooks": [{ "type": "command", "command": "python3 $HOOK" }] }] } }
HJ
  echo "  hooks: $d (trust them in Codex /hooks)"
}
wire_opencode() {
  d=~/.config/opencode/plugins
  mkdir -p "$d" && cp ~/.zarigata/opencode-plugin.js "$d/zarigata-opencode.js"
  echo "  hooks: $d/zarigata-opencode.js (event plugin)"
}
echo "zarigata: wiring live hooks"
wire_claude; wire_cursor; wire_codex; wire_opencode

# 4) MCP servers (Claude Desktop/Code/Cursor), as before
py="$ROOT/mcp/zarigata_mcp.py"
py="$(cd "$(dirname "$py")" && pwd)/zarigata_mcp.py"
add_mcp() {
  [ -f "$1" ] || return 0
  python3 - "$1" "$py" <<'EOF'
import json, sys
f, py = sys.argv[1], sys.argv[2]
d = json.load(open(f))
d.setdefault("mcpServers", {})["zarigata"] = {"command": sys.executable, "args": [py]}
json.dump(d, open(f, "w"), indent=2)
print(f"  mcp: {f}")
EOF
}
add_mcp ~/Library/Application\ Support/Claude/claude_desktop_config.json
for cfg in ~/.claude.json ~/.cursor/mcp.json; do [ -f "$cfg" ] && add_mcp "$cfg"; done
command -v claude >/dev/null && claude mcp add zarigata -- "$py" 2>/dev/null || true

# 5) LaunchAgent (auto-start, auto-restart)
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
echo "zarigata: done. Hooks live: Claude Code, Cursor, Codex (if trusted), OpenCode."
