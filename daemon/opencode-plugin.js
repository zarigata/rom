// zarigata-opencode — OpenCode plugin (v0.5 live events).
// Mupli's opencode-plugin pattern: OpenCode's `event` hook is fire-and-forget,
// so nothing here can slow the agent. Stateful translation of OpenCode events
// into NormEvents (Claude vocabulary), batched to zarigata-hook.py.
// Only node:* — OpenCode cannot load packages without its own package.json.

import { spawn } from "node:child_process";
import os from "node:os";
import path from "node:path";

const HOOK = path.join(os.homedir(), ".zarigata", "zarigata-hook.py");
const seen = new Set(); // announced session ids

const ev = (sid, name) => ({ session_id: sid, hook_event_name: name, ai: "opencode" });

function translate(event) {
  const e = event && typeof event === "object" ? event : {};
  const info = e.info || {};
  const type = e.type || "";
  const sid = String(info.id || "").slice(0, 128);
  const out = [];
  if (type === "session.created") {
    if (sid) { seen.add(sid); out.push(ev(sid, "SessionStart")); }
  } else if (type === "session.updated" && sid && !seen.has(sid)) {
    seen.add(sid); out.push(ev(sid, "SessionStart")); // resumed session
  } else if (type === "session.idle" && sid) {
    out.push(ev(sid, "Stop")); // turn done
  } else if (type === "session.deleted" && sid && seen.has(sid)) {
    seen.delete(sid); out.push(ev(sid, "SessionEnd"));
  }
  return out;
}

export async function event({ event }) {
  const out = [];
  const list = Array.isArray(event) ? event : [event];
  for (const e of list) out.push(...translate(e));
  if (!out.length) return;
  const p = spawn("python3", [HOOK], { stdio: ["pipe", "ignore", "ignore"] });
  p.stdin.end(JSON.stringify({ batch: out.slice(0, 10) }));
}
