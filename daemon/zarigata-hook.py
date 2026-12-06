#!/usr/bin/env python3
"""zarigata-hook — one AI hook process, all four AIs (v0.5 live events).

Mupli-style: each AI's hooks/tools run this with one JSON event on stdin.
We normalize to a NormEvent and POST it to the local daemon (127.0.0.1:7771).
Fail-safe: NEVER exits nonzero, NEVER prints to stdout (some AIs parse it),
always < 1s — a slow hook must never slow the agent.

Vocabulary accepted (lib/agents/* of the Mupli extraction):
  Claude Code / Codex: hook_event_name SessionStart|UserPromptSubmit|
    PreToolUse|PostToolUse|PermissionRequest|Stop|SessionEnd (+ session_id,
    cwd, tool_name), Codex nests the payload under "payload".
  Cursor (~/.cursor/hooks.json): hook_event_name sessionStart|sessionEnd|
    beforeSubmitPrompt|postToolUse|postToolUseFailure|stop with
    conversation_id + workspace_roots.
  OpenCode plugin (zarigata-opencode.py): {"batch":[NormEvent,...]}.
"""
import json, os, sys, urllib.request

DAEMON = f"http://127.0.0.1:{os.environ.get('ZARIGATA_PORT', '7771')}/event"

CLAUDE_EVENTS = {"SessionStart", "UserPromptSubmit", "PreToolUse", "PostToolUse",
                 "PermissionRequest", "Stop", "SessionEnd"}
CURSOR_EVENTS = {"sessionStart": "SessionStart", "sessionEnd": "SessionEnd",
                 "beforeSubmitPrompt": "UserPromptSubmit",
                 "postToolUse": "PostToolUse", "postToolUseFailure": "PostToolUseFailure",
                 "stop": "Stop"}
# Only the fields the gadget shows (Mupli common.js rule: prompts never leave).
KEEP = ("session_id", "hook_event_name", "cwd", "tool_name", "ai")


def norm_claude(raw):
    p = raw.get("payload") if isinstance(raw.get("payload"), dict) else raw
    ev = p.get("hook_event_name")
    if ev not in CLAUDE_EVENTS:
        return None
    return {"session_id": (p.get("session_id") or "?")[:128], "hook_event_name": ev,
            "cwd": (p.get("cwd") or "")[:256], "tool_name": (p.get("tool_name") or "")[:64]}


def norm_cursor(raw):
    ev = CURSOR_EVENTS.get(raw.get("hook_event_name") or "")
    cid = raw.get("conversation_id")
    if not ev or not cid:
        return None
    roots = raw.get("workspace_roots") or []
    return {"session_id": ("cursor:" + str(cid))[:128], "hook_event_name": ev,
            "cwd": (roots[0] if roots else "")[:256],
            "tool_name": (raw.get("tool_name") or "")[:64]}


def main():
    try:
        raw = json.load(sys.stdin)
    except Exception:
        return  # bad stdin: hook must never block the agent
    events = raw.get("batch") if isinstance(raw.get("batch"), list) else None
    ai = raw.get("ai") or os.environ.get("ZARIGATA_AI") or ""
    out = []
    if events:  # OpenCode plugin: already-normalized NormEvents
        out = [e for e in events
               if isinstance(e, dict) and e.get("hook_event_name") in CLAUDE_EVENTS]
    elif raw.get("conversation_id") is not None:
        e = norm_cursor(raw)
        if e:
            out = [dict(e, ai="cursor")]
    else:
        e = norm_claude(raw)
        if e:
            name = "codex" if "payload" in raw else (
                os.environ.get("ZARIGATA_AI") or "claude")
            out = [dict(e, ai=name)]
    if not out:
        return
    body = json.dumps({"batch": out[:10]}).encode()
    try:
        req = urllib.request.Request(DAEMON, data=body,
                                     headers={"Content-Type": "application/json"})
        urllib.request.urlopen(req, timeout=0.9).read()
    except Exception:
        pass  # daemon down: hook stays invisible


if __name__ == "__main__":
    sys.exit(main() or 0)
