#!/usr/bin/env python3
"""v0.5 integration: zarigata-hook.py stdin -> POST :7771/event -> tracker ->
sessions rows. Starts the real events_loop on a test port, runs the real hook
script as a subprocess with each AI's vocabulary. Stdlib only.

Run: python3 daemon/test_hooks.py
"""
import json, os, subprocess, sys, threading, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import daemon

daemon.ALERT_SENT["key"] = None
PORT = 7931
os.environ["ZARIGATA_PORT"] = str(PORT)
# patch the module constant the hook env var feeds at import time of the hook
# script (not of daemon) — daemon.events_loop binds 7771 literal-free via
# events_loop(); rebind its server port by monkeypatching HTTPServer args.
# ponytail: simplest honest path = run events_loop in-process on the test port
# by patching the only literal inside it.
import http.server
orig = http.server.HTTPServer
class P(orig):
    def __init__(self, addr, handler):
        super().__init__(("127.0.0.1", PORT), handler)
http.server.HTTPServer = P
t = threading.Thread(target=daemon.events_loop, daemon=True)
t.start()
time.sleep(0.3)

def hook(stdin_obj, ai_env=None):
    env = dict(os.environ, ZARIGATA_PORT=str(PORT))
    if ai_env:
        env["ZARIGATA_AI"] = ai_env
    p = subprocess.run([sys.executable, os.path.join(HERE, "zarigata-hook.py")],
                       input=json.dumps(stdin_obj).encode(), capture_output=True, env=env)
    assert p.returncode == 0, p.stderr
    assert not p.stdout, f"hook must be silent, got {p.stdout!r}"

def tracker_snapshot():
    return {(r["ai"], r["state"]) for r in daemon.TRACKER.values()}

# 1) Claude Code vocabulary
hook({"session_id": "cc1", "hook_event_name": "UserPromptSubmit", "cwd": "/w/proj"})
hook({"session_id": "cc1", "hook_event_name": "PreToolUse", "cwd": "/w/proj",
      "tool_name": "Bash"})
assert ("claude", "running") in tracker_snapshot(), daemon.TRACKER
# 2) PermissionRequest -> alert banner queued once
hook({"session_id": "cc1", "hook_event_name": "PermissionRequest", "cwd": "/w/proj"})
assert daemon.WEBHOOK_MSG["text"] == "claude: needs you", daemon.WEBHOOK_MSG
# 3) Codex vocabulary (payload-nested)
hook({"payload": {"session_id": "cx9", "hook_event_name": "SessionStart",
                  "cwd": "/w/cx"}})
assert ("codex", "running") in tracker_snapshot(), daemon.TRACKER
# 4) Cursor vocabulary
hook({"hook_event_name": "beforeSubmitPrompt", "conversation_id": "gen-1",
      "workspace_roots": ["/w/RA"]})
assert ("cursor", "running") in tracker_snapshot(), daemon.TRACKER
# 5) OpenCode batch (pre-normalized)
hook({"batch": [{"session_id": "oc7", "hook_event_name": "Stop", "ai": "opencode"}]})
assert ("opencode", "done") in tracker_snapshot(), daemon.TRACKER
# 6) garbage stdin: exit 0, silent, no crash
p = subprocess.run([sys.executable, os.path.join(HERE, "zarigata-hook.py")],
                   input=b"{not json", capture_output=True, env=os.environ)
assert p.returncode == 0 and not p.stdout
# 7) device rows: perm first, needs-you flags exact, st carried through
rows = daemon.tracker_sessions()
assert rows[0] == ("claude", "proj", rows[0][2], 1, 3), rows
assert any(r[0] == "codex" and r[4] == 1 for r in rows), rows
assert any(r[0] == "cursor" for r in rows)
# 8) alert doesn't repeat for the same waiting prompt (perm -> perm, gated)
hook({"session_id": "cc1", "hook_event_name": "PermissionRequest", "cwd": "/w/proj"})
first = daemon.WEBHOOK_MSG["text"]
assert first, "first perm must alert"
daemon.WEBHOOK_MSG["text"] = None  # simulate banner already shown/faded
hook({"session_id": "cc1", "hook_event_name": "PermissionRequest", "cwd": "/w/proj"})
assert daemon.WEBHOOK_MSG["text"] is None, daemon.WEBHOOK_MSG  # same key, gated
print("daemon/test_hooks.py: all passed")
