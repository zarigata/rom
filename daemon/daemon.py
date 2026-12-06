#!/usr/bin/env python3
"""zarigata-daemon — pushes AI agent session state to the Zarigata ROM device.

One file, stdlib only. Reads Claude Code + Codex session state from their
local files, builds the compact JSON the device expects, sends it via UDP.

Protocol (see firmware/src/net.h):
  {"p":"<pair>","s":[[agent,task,secs,needsYou],...],
   "l":[pct5h,pctWeek,"window"],"d":"daily summary",
   "pc":[cpu,ram],"c":"BTC 97.4k +2.1%","w":"webhook alert"}

v0.3 sources: Claude, Codex, Cursor, OpenCode, GitHub PRs/CI, Mac CPU/RAM,
BTC/ETH/SOL (CoinGecko), webhook receiver on :7771 (POST {"msg":"..."}).

v0.5 live hooks (Mupli parity): AIs push real events to POST :7771/event
(zarigata-hook.py runs from Claude/Codex/Cursor hooks + OpenCode plugin).
SessionTracker turns them into exact states: perm > question > running >
done > idle — no more mtime heuristics. File polling stays as fallback for
hosts without hooks; hook sessions always win (fresher ts).

Usage:
  ./daemon.py <device-ip> <pair-code>            # live mode
  ./daemon.py --demo <device-ip> <pair-code>     # fake sessions, for testing
  ./daemon.py --selftest                          # print JSON, no network
  ./daemon.py <ip> <pair> --focus 25             # start focus 25/5 x 4 on device
  ./daemon.py <ip> <pair> --focus stop           # stop focus
  ./daemon.py <ip> <pair> --discreet             # toggle discreet mode on device
"""
import json, os, socket, struct, sys, time, glob

PORT = 7770

# ---------------- v0.5 SessionTracker (live hooks, Mupli parity) ----------------
# Session state machine fed by POST :7771/event batches. Priority order = the
# device's sort order; 'perm' (needs you) always floats to the top.
STATE_PRIO = {"perm": 0, "question": 1, "running": 2, "done": 3, "fail": 3, "idle": 4}
SESSION_TTL = 900          # no events for 15 min -> dropped
ALERT_STATES = ("perm", "question", "done", "fail")

TRACKER = {}               # sid -> {"state","ai","task","ts","st"}
ALERT_SENT = {"key": None} # one alert per prompt (device banner isn't spammed)


def tracker_apply(batch, now=None):
    """Pure: batch of NormEvents -> mutates TRACKER. Returns new alert key or
    None. Mupli session-tracker vocabulary, one branch per event."""
    now = now if now is not None else time.time()
    alert = None
    for e in batch:
        sid = (e.get("session_id") or "")[:128]
        if not sid:
            continue
        name = e.get("hook_event_name")
        task = os.path.basename(e.get("cwd") or "")[:56] or "session"
        ai = (e.get("ai") or "claude")[:9]
        row = TRACKER.get(sid) or {"state": "idle", "ai": ai, "task": task,
                                   "ts": now, "st": 5}
        if e.get("ai"):
            row["ai"] = ai[:9]   # only overwrite when the event names its AI
        row["ts"] = now
        if name == "SessionStart" or name == "UserPromptSubmit":
            row.update(state="running", task=task, st=1)
        elif name in ("PreToolUse", "PostToolUse", "PostToolUseFailure"):
            row.update(state="running", st=1)  # task stays the session's cwd tag
        elif name == "PermissionRequest":
            row.update(state="perm", st=3)
            alert = f"{row['ai']}: needs you"
        elif name == "Stop":
            row.update(state="done", st=2)
            alert = alert or f"{row['ai']}: done"
        elif name == "SessionEnd":
            TRACKER.pop(sid, None)
            continue
        TRACKER[sid] = row
    # TTL sweep: silent sessions leave (polling would re-add them if alive)
    for sid in [s for s, r in TRACKER.items() if now - r["ts"] > SESSION_TTL]:
        del TRACKER[sid]
    return alert


def tracker_sessions(now=None):
    """TRACKER -> device rows [(agent, task, age, needsYou, st)], priority
    order. Needs-you maps from exact hook states; st: 1=running 2=done
    3=perm 4=question 5=fail (0 = unknown, polling fallback)."""
    now = now if now is not None else time.time()
    rows = []
    for r in sorted(TRACKER.values(),
                    key=lambda r: (STATE_PRIO[r["state"]], -r["ts"])):
        rows.append((r["ai"], r["task"], int(now - r["ts"]),
                     1 if r["state"] in ALERT_STATES else 0, r["st"]))
    return rows[:6]  # device has MAX_SESSIONS=6


def events_loop():
    """HTTP receiver for hook batches: POST /event {"batch":[NormEvent...]}."""
    from http.server import BaseHTTPRequestHandler, HTTPServer
    class H(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path == "/status":   # host-side truth: live tracker rows
                rows = [{"ai": r["ai"], "task": r["task"], "state": r["state"]}
                        for r in TRACKER.values()]
                body = json.dumps({"sessions": rows}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            self.send_response(404); self.end_headers()
        def do_POST(self):
            n = int(self.headers.get("Content-Length") or 0)
            try:
                batch = json.loads(self.rfile.read(n)).get("batch") or []
            except Exception:
                batch = []
            try:
                alert = tracker_apply(batch[:20])
                if alert and ALERT_SENT["key"] != alert:
                    ALERT_SENT["key"] = alert
                    WEBHOOK_MSG.update(text=alert[:60], t=time.time())
            except Exception:
                pass
            self.send_response(200); self.end_headers(); self.wfile.write(b'{"ok":1}')
        def log_message(self, *a): pass
    try:
        HTTPServer(("127.0.0.1", 7771), H).serve_forever()
    except OSError as e:
        print(f"events: off ({e})")

# ---------------- Claude Code ----------------
def claude_sessions():
    """~/.claude/projects/<proj>/<uuid>.jsonl — last line with 'session_id'
    active within the last 90s = a live session. needsYou: last entry ends
    with a user-turn... ponytail: simple heuristic — session touched < 30s
    ago and last role == 'assistant' means the ball is in our court."""
    out = []
    base = os.path.expanduser("~/.claude/projects")
    files = glob.glob(base + "/*/*.jsonl")
    now = time.time()
    for f in files:
        try:
            if now - os.path.getmtime(f) > 900:  # idle 15 min -> not a session
                continue
            # read last ~2KB to find the last message role
            with open(f, "rb") as fh:
                fh.seek(0, 2)
                sz = fh.tell()
                fh.seek(max(0, sz - 4096))
                tail = fh.read().decode("utf-8", "replace").splitlines()
            role = None
            for line in reversed(tail):
                try:
                    d = json.loads(line)
                except Exception:
                    continue
                r = d.get("role") or d.get("message", {}).get("role")
                if r:
                    role = r
                    break
            if role is None:
                continue
            age = int(now - os.path.getmtime(f))
            # needsYou: waiting on user = last role is assistant (agent replied)
            needs = 1 if role == "assistant" and age > 20 else 0
            proj = os.path.basename(os.path.dirname(f))[:24]
            out.append(("claude", proj, age, needs))
        except OSError:
            continue
    return out

# ---------------- Codex ----------------
def codex_sessions():
    """~/.codex/sessions/<yyyy/mm/dd>/rollout-*.jsonl — same heuristic."""
    out = []
    base = os.path.expanduser("~/.codex/sessions")
    files = glob.glob(base + "/*/*/*/rollout-*.jsonl")
    now = time.time()
    for f in files:
        try:
            if now - os.path.getmtime(f) > 900:
                continue
            with open(f, "rb") as fh:
                fh.seek(0, 2)
                sz = fh.tell()
                fh.seek(max(0, sz - 4096))
                tail = fh.read().decode("utf-8", "replace").splitlines()
            role = None
            for line in reversed(tail):
                try:
                    d = json.loads(line)
                except Exception:
                    continue
                pl = d.get("payload") or {}
                r = pl.get("role") or pl.get("message", {}).get("role")
                if r:
                    role = r
                    break
            if role is None:
                continue
            age = int(now - os.path.getmtime(f))
            needs = 1 if role == "assistant" and age > 20 else 0
            out.append(("codex", "codex", age, needs))
        except OSError:
            continue
    return out

# ---------------- Cursor ----------------
CURSOR_DB = "~/Library/Application Support/Cursor/User/globalStorage/state.vscdb"

def parse_cursor_rows(rows, now):
    """Pure: (lastUpdatedAt, value-json) rows -> sessions. needsYou from
    hasUnreadMessages / hasBlockingPendingActions (Mupli can't do this)."""
    out = []
    for lastUpdated, value in rows:
        try:
            d = json.loads(value)
        except Exception:
            continue
        task = (d.get("name") or d.get("subtitle") or "cursor")[:60]
        needs = 1 if (d.get("hasUnreadMessages") or
                      d.get("hasBlockingPendingActions")) else 0
        age = max(0, int(now - lastUpdated / 1000))
        out.append(("cursor", task, age, needs))
    return out

def cursor_sessions(db_path=None):
    db = os.path.expanduser(db_path or CURSOR_DB)
    if not os.path.exists(db):
        return []
    now = time.time()
    try:
        import sqlite3
        con = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
        rows = con.execute(
            "SELECT lastUpdatedAt, value FROM composerHeaders"
            " WHERE isArchived=0 AND isSubagent=0 AND lastUpdatedAt > ?"
            " ORDER BY lastUpdatedAt DESC",
            (int((now - 900) * 1000),)).fetchall()  # last 15 min
        con.close()
    except Exception:  # locked / schema drift: skip, don't crash the loop
        return []
    return parse_cursor_rows(rows, now)[:4]  # ponytail: top-4 valid, cap when noisy

# ---------------- OpenCode ----------------
OPENCODE_DB = "~/.local/share/opencode/opencode.db"

def parse_opencode_rows(rows, now):
    """Pure: session_v2 rows -> sessions."""
    out = []
    for title, directory, updated, archived in rows:
        age = max(0, int((now - updated / 1000)))
        task = (title or os.path.basename(directory) or "opencode")[:60]
        out.append(("opencode", task, age, 0))
    return out

def opencode_sessions(db_path=None):
    db = os.path.expanduser(db_path or OPENCODE_DB)
    if not os.path.exists(db):
        return []
    now = time.time()
    try:
        import sqlite3
        con = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
        rows = con.execute(
            "SELECT title, directory, time_updated, time_archived"
            " FROM session_v2 WHERE time_updated > ?"
            "   AND time_archived IS NULL"
            " ORDER BY time_updated DESC",
            (int((now - 900) * 1000),)).fetchall()
        con.close()
    except Exception:
        return []
    return parse_opencode_rows(rows[:4], now)

# ---------------- GitHub (PRs + CI) ----------------
GH_CACHE = {"t": 0.0, "items": []}

def parse_gh_payloads(pr_json, runs_jsons, repos):
    """Pure: gh api payloads -> sessions. agent="gh".
    PR session: task "PR <repo>: <title>", needsYou if PR is older than 1 day
    (author = you: awaiting review/merge). CI session: needsYou when the
    latest run isn't a success; age from created_at."""
    out = []
    import datetime
    for it in pr_json.get("items", []):
        repo = it.get("repository_url", "").rsplit("/", 1)[-1]
        title = (it.get("title") or "")[:52]
        updated = it.get("updated_at") or it.get("created_at")
        try:
            dt = datetime.datetime.strptime(updated, "%Y-%m-%dT%H:%M:%SZ")
            age = max(0, int(time.time() - dt.replace(
                tzinfo=datetime.timezone.utc).timestamp()))
        except Exception:
            age = 0
        needs = 1 if age > 86400 else 0
        out.append(("gh", f"PR {repo}: {title}", age, needs))
    for repo, runs in zip(repos, runs_jsons):
        rs = runs.get("workflow_runs") or []
        if not rs:
            continue
        r = rs[0]
        name = f"CI {repo}: {r.get('name', 'run')}"
        ok = r.get("conclusion") == "success"
        created = r.get("created_at")
        try:
            dt = datetime.datetime.strptime(created, "%Y-%m-%dT%H:%M:%SZ")
            age = max(0, int(time.time() - dt.replace(
                tzinfo=datetime.timezone.utc).timestamp()))
        except Exception:
            age = 0
        out.append(("gh", name, age, 0 if ok else 1))
    return out[:6]  # cap: PR spam would eat the whole screen

def gh_items(user="zarigata", repos=("zarigata/RA",), gh_path="gh"):
    if time.time() - GH_CACHE["t"] < 60:
        return GH_CACHE["items"]
    try:
        import subprocess
        pr = json.loads(subprocess.run(
            [gh_path, "api", f"search/issues?q=author:{user}+is:pr+is:open&per_page=10"],
            capture_output=True, timeout=15).stdout or b"{}")
        runs = []
        for r in repos:
            runs.append(json.loads(subprocess.run(
                [gh_path, "api", f"/repos/{r}/actions/runs?per_page=1"],
                capture_output=True, timeout=15).stdout or b"{}"))
        items = parse_gh_payloads(pr, runs, repos)
    except Exception:  # offline / gh missing: no gh sessions, not a crash
        return GH_CACHE["items"]
    GH_CACHE.update(t=time.time(), items=items)
    return items

# ---------------- limits (Claude Code status line) ----------------
def claude_limits():
    """Claude Code writes usage to ~/.claude/stats-cache or prints in statusline;
    ponytail: we read ~/.claude/__store.db if present? No — keep it honest:
    Claude Code 2.1.287+ exposes limits via `claude --status-json`? Not stable.
    Ceiling: no limits support in v0.1; upgrade path = parse the status line
    output the user pipes here. Return None."""
    return None

# ---------------- v0.3: PC usage (Mac, stdlib) ----------------
def parse_vm_stat(out, total_bytes, page_size=16384):
    """Pure: `vm_stat` text -> (cpu_pct, ram_pct). RAM = active+wired+compressed.
    ponytail: loadavg-as-cpu is a proxy (1-min average, not instantaneous);
    upgrade path = host_processor_info via ctypes if real-time % matters."""
    try:
        pages = {}
        for line in out.splitlines():
            if ":" in line and line.startswith("Pages"):
                k, v = line.split(":", 1)
                pages[k.strip()] = int(v.strip().rstrip(".")) * page_size
        used = pages.get("Pages active", 0) + pages.get("Pages wired down", 0) \
             + pages.get("Pages occupied by compressor", 0)
        ram = min(100, used * 100 // max(1, total_bytes))
        cpu = min(100, int(os.getloadavg()[0] * 100 / max(1, os.cpu_count() or 4)))
        return (cpu, ram)
    except Exception:
        return None

def pc_stats():
    import subprocess
    try:
        total = int(subprocess.run(["sysctl", "-n", "hw.memsize"],
                    capture_output=True, timeout=5).stdout.strip() or 0)
        ps = os.sysconf("SC_PAGE_SIZE")
        out = subprocess.run(["vm_stat"], capture_output=True, timeout=5
                             ).stdout.decode("utf-8", "replace")
        return parse_vm_stat(out, total, ps)
    except Exception:
        return None

# ---------------- v0.3: crypto ticker (CoinGecko, no key) ----------------
CRYPTO_CACHE = {"t": 0.0, "line": None}

def format_crypto(prices):
    """Pure: {'bitcoin': {'usd': 97432.1, 'usd_24h_change': 2.13}, ...}
    -> 'BTC 97.4k +2.1% · ETH 3.1k -0.4%'"""
    parts = []
    for sym, coin in (("BTC", "bitcoin"), ("ETH", "ethereum"), ("SOL", "solana")):
        d = prices.get(coin) or {}
        usd = d.get("usd")
        if usd is None:
            continue
        ch = d.get("usd_24h_change") or 0.0
        v = f"{usd/1000:.1f}k" if usd >= 1000 else f"{usd:.0f}"
        parts.append(f"{sym} {v} {ch:+.1f}%")
    return " · ".join(parts) or None

def crypto_line():
    if time.time() - CRYPTO_CACHE["t"] < 60:
        return CRYPTO_CACHE["line"]
    import urllib.request
    url = ("https://api.coingecko.com/api/v3/simple/price"
           "?ids=bitcoin,ethereum,solana&vs_currencies=usd&include_24hr_change=true")
    try:
        with urllib.request.urlopen(url, timeout=8) as r:
            line = format_crypto(json.loads(r.read()))
    except Exception:  # offline / rate-limited: keep last known
        line = CRYPTO_CACHE["line"]
    CRYPTO_CACHE.update(t=time.time(), line=line)
    return line

# ---------------- v0.3: webhook receiver (HTTP -> UDP bridge) ----------------
WEBHOOK_MSG = {"text": None, "t": 0.0}   # other devices POST/GET an alert here
# (127.0.0.1:7771 is the v0.5 events_loop; the webhook keeps :7772 to itself)

def webhook_loop(device_ip, pair):
    """POST/GET /<msg or ?msg=) on :7772 -> banner on the device screen.
    Bearer/token check: none — LAN-only, same trust as the UDP pair code.
    ponytail: cleartext LAN webhook; upgrade path = shared token in query."""
    from http.server import BaseHTTPRequestHandler, HTTPServer
    class H(BaseHTTPRequestHandler):
        def _alert(self, msg):
            msg = (msg or "").strip()[:60]
            if msg:
                WEBHOOK_MSG.update(text=msg, t=time.time())
            self.send_response(200); self.end_headers()
            self.wfile.write(b'{"ok":1}')
        def do_POST(self):
            n = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(n).decode("utf-8", "replace") if n else ""
            try:
                msg = json.loads(body).get("msg", body) if body else ""
            except Exception:
                msg = body
            self._alert(msg or self.path.strip("/"))
        def do_GET(self):
            from urllib.parse import urlparse, parse_qs
            q = parse_qs(urlparse(self.path).query)
            self._alert((q.get("msg") or [self.path.strip("/")])[0])
        def log_message(self, *a): pass
    try:
        HTTPServer(("0.0.0.0", 7772), H).serve_forever()
    except OSError as e:
        print(f"webhook: off ({e})")

# ---------------- build payload ----------------
FOCUS_STATE = {"on": False}   # set by --focus flag; sent only on change

def build(pair, sessions, limits=None, daily=None, focus=None, discreet=None,
          pc=None, crypto=None, webhook=None):
    # s row: [agent, task, secs, needsYou] (+ [st] when the tracker knows it)
    # st: 1=running 2=done 3=perm 4=question 5=fail — v0.5 state colors
    p = {"p": pair, "s": [list(t[:4]) + ([t[4]] if len(t) > 4 else [])
                          for t in sessions]}
    if limits:
        p["l"] = limits
    if daily:
        p["d"] = daily
    if focus is not None:      # device: 1 = start, 0 = stop
        p["f"] = 1 if focus else 0
    if discreet is not None:   # device toggles once on 1
        p["x"] = 1 if discreet else 0
    if pc:                     # v0.3: [cpu, ram]
        p["pc"] = list(pc)
    if crypto:                 # v0.3: "BTC 97.4k +2.1% ..."
        p["c"] = crypto
    if webhook:                # v0.3: alert banner (5 min TTL on device)
        p["w"] = webhook
    return json.dumps(p, separators=(",", ":"))

def send(ip, pair, blob):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.sendto(blob.encode(), (ip, PORT))
    s.close()

def daily_summary(sessions):
    n = len(sessions)
    if n == 0:
        return None
    total = sum(x[2] for x in sessions)
    h, m = total // 3600, (total % 3600) // 60
    return f"{n} sess" + (f" · {h}h{m:02d}m" if h or m else "")

# ---------------- main ----------------
def main():
    args = sys.argv[1:]
    if "--selftest" in args:
        blob = build("1234", [("claude", "ZARIGATA/dev", 754, 0),
                              ("codex", "codex", 63, 1),
                              ("cursor", "needs you", 42, 1),
                              ("gh", "PR zarigata/RA: x", 90000, 0)],
                     limits=[82, 41, "3h12m left"], daily="4 sess · 12m",
                     focus=1, discreet=1, pc=(23, 47),
                     crypto="BTC 97.4k +2.1%", webhook="kettle done")
        d = json.loads(blob)
        assert d["p"] == "1234" and len(d["s"]) == 4 and d["s"][1][3] == 1
        assert d["s"][2][0] == "cursor" and d["s"][3][0] == "gh"
        assert d["l"][0] == 82 and d["d"].startswith("4 sess")
        assert d["f"] == 1 and d["x"] == 1, (d.get("f"), d.get("x"))
        assert d["pc"] == [23, 47] and d["c"] == "BTC 97.4k +2.1%"
        assert d["w"] == "kettle done"
        # v0.3 pure fns
        assert format_crypto({"bitcoin": {"usd": 97432.1, "usd_24h_change": 2.13},
                              "ethereum": {"usd": 3101.0, "usd_24h_change": -0.4}
                              }) == "BTC 97.4k +2.1% · ETH 3.1k -0.4%", format_crypto({})
        assert format_crypto({}) is None
        vm = "Pages free: 100.\nPages active: 400000.\nPages wired down: 200000.\n" \
             "Pages occupied by compressor: 100000.\n"
        st = parse_vm_stat(vm, 8 * 2**30, 4096)
        assert st and 0 <= st[0] <= 100 and st[1] == 33, st
        # v0.5 SessionTracker: full lifecycle, priority, alert-once
        TRACKER.clear()
        assert tracker_apply([{"session_id": "a", "hook_event_name": "SessionStart",
                               "cwd": "/tmp/proj", "ai": "claude"}], now=100) is None
        assert tracker_apply([{"session_id": "a", "hook_event_name": "PreToolUse",
                               "tool_name": "Bash"}], now=110) is None
        r = TRACKER["a"]
        assert r["state"] == "running" and r["st"] == 1 and r["task"] == "proj", r
        assert tracker_apply([{"session_id": "b", "hook_event_name": "PermissionRequest",
                               "ai": "cursor"}], now=120) == "cursor: needs you"
        assert tracker_apply([{"session_id": "a", "hook_event_name": "Stop"}],
                             now=130) == "claude: done"
        rows = tracker_sessions(now=140)
        assert rows[0][:2] == ("cursor", "session"), rows  # perm floats first
        assert rows[0][3] == 1 and rows[0][4] == 3, rows   # needsYou + st=perm
        assert rows[1][3] == 1 and rows[1][4] == 2, rows   # done alerts too, st=done
        # build() carries st as 5th element only when known
        blob = build("1234", rows)
        d = json.loads(blob)
        assert d["s"][0] == ["cursor", "session", rows[0][2], 1, 3], d["s"][0]
        # alert repeats only when state changes (no banner spam on every event)
        assert tracker_apply([{"session_id": "b", "hook_event_name": "PermissionRequest"}],
                             now=150) == "cursor: needs you"  # tracker is pure; daemon gates
        # SessionEnd drops; TTL drops
        tracker_apply([{"session_id": "b", "hook_event_name": "SessionEnd"}], now=160)
        assert "b" not in TRACKER
        tracker_apply([{"session_id": "c", "hook_event_name": "UserPromptSubmit"}], now=1000)
        tracker_apply([], now=1000 + SESSION_TTL + 1)
        assert "c" not in TRACKER
        # cursor-vocabulary event through the same tracker (normalized upstream)
        TRACKER.clear()
        tracker_apply([{"session_id": "cursor:x", "hook_event_name": "UserPromptSubmit",
                        "cwd": "/w/RA", "ai": "cursor"}], now=10)
        assert TRACKER["cursor:x"]["task"] == "RA"
        # steady state (no commands) must NOT carry f/x
        steady = build("1234", [], daily=None)
        assert "f" not in steady and "x" not in steady
        print("selftest OK:", blob)
        return
    demo = "--demo" in args
    positional = [a for a in args if not a.startswith("--")]
    if len(positional) < 2:
        # self-config: install.sh's LaunchAgent runs us with no args
        try:
            cfg = json.load(open(os.path.expanduser("~/.zarigata.json")))
            positional = [cfg["ip"], cfg["pair"]]
        except Exception:
            print(__doc__)
            sys.exit(2)
    ip, pair = positional[0], positional[1]
    # optional focus command: --focus 25 | --focus stop | --discreet (one-shot flags)
    focus_cmd = discreet_cmd = None
    for i, a in enumerate(args):
        if a == "--focus":
            focus_cmd = 0 if args[i+1:i+2] == ["stop"] else 1
        elif a == "--discreet":
            discreet_cmd = 1
    print(f"zarigata-daemon -> {ip}:{PORT} pair={pair} (ctrl-c to stop)")
    import threading
    threading.Thread(target=webhook_loop, args=(ip, pair), daemon=True).start()
    threading.Thread(target=events_loop, daemon=True).start()
    sent_focus = sent_discreet = False
    while True:
        if demo:
            sessions = [("claude", "demo · zarigata", int(time.time() % 1200), 0),
                        ("cursor", "demo · needs you", 42, 1),
                        ("opencode", "demo · RA bench", 300, 0),
                        ("gh", "PR zarigata/RA: demo", 90000, 0)]
        else:
            # v0.5: hook-fed sessions win (exact states); polling fills the
            # gaps for AIs without hooks. Merge, dedupe by agent+task.
            live = tracker_sessions()
            polled = [r for r in (claude_sessions() + codex_sessions() +
                                  cursor_sessions() + opencode_sessions() + gh_items())
                      if r[3]]  # polling keeps only needs-you rows: no ghost "running"
            sessions = live + [p for p in polled if all(
                p[0] != l[0] or p[1][:20] != l[1][:20] for l in live)][:6 - len(live)]
        # one-shot commands ride the first packet, then revert to steady state
        f = focus_cmd if not sent_focus else None
        x = discreet_cmd if not sent_discreet else None
        sent_focus = sent_discreet = True
        # v0.3 feeds: PC + crypto always; webhook only while fresh (< 5 min)
        pc = pc_stats() if not demo else (23, 47)
        c = crypto_line() if not demo else "BTC 97.4k +2.1% · ETH 3.1k -0.4%"
        w = WEBHOOK_MSG["text"] if time.time() - WEBHOOK_MSG["t"] < 300 else None
        blob = build(pair, sessions, claude_limits(), daily_summary(sessions),
                     focus=f, discreet=x, pc=pc, crypto=c, webhook=w)
        send(ip, pair, blob)
        if demo:
            print("sent:", blob)
        time.sleep(5)

if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
