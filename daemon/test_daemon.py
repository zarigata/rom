#!/usr/bin/env python3
"""Tests for daemon sources: sqlite fixtures with the real Cursor/OpenCode
schemas, gh JSON fixtures, protocol shape. Stdlib only, no network.

Run: python3 daemon/test_daemon.py
"""
import json, os, sqlite3, sys, tempfile, time

sys.path.insert(0, os.path.dirname(__file__))
import daemon

NOW = float(int(time.time()))

def tmp_db():
    f = tempfile.NamedTemporaryFile(suffix=".db", delete=False)
    f.close()
    return f.name

# ---------------- Cursor ----------------
def make_cursor_db(path):
    con = sqlite3.connect(path)
    con.execute("""CREATE TABLE composerHeaders (composerId TEXT PRIMARY KEY,
        workspaceId TEXT, createdAt INTEGER, lastUpdatedAt INTEGER,
        isArchived INTEGER, isSubagent INTEGER, recency INTEGER,
        checkpointAt INTEGER, value TEXT, subagentTypeName TEXT)""")
    ms = lambda age_s: int((NOW - age_s) * 1000)
    hdr = lambda name, unread=False, blocking=False, subtitle="": json.dumps({
        "name": name, "subtitle": subtitle,
        "hasUnreadMessages": unread, "hasBlockingPendingActions": blocking})
    con.executemany(
        "INSERT INTO composerHeaders (composerId, lastUpdatedAt, isArchived, isSubagent, value)"
        " VALUES (?,?,?,?,?)", [
        ("live-active", ms(60), 0, 0, hdr("Active chat", subtitle="Editing ui.h")),
        ("needs-you",   ms(120), 0, 0, hdr("Waiting", unread=True)),
        ("old",         ms(3600), 0, 0, hdr("Too old, filtered")),
        ("archived",    ms(60), 1, 0, hdr("Archived, filtered")),
        ("subagent",    ms(60), 0, 1, hdr("Subagent, filtered")),
        ("bad-json",    ms(60), 0, 0, "{not json"),
        ("fallback",    ms(60), 0, 0, json.dumps({"subtitle": "Only subtitle"})),
        ("filler-1",    ms(200), 0, 0, hdr("F1")),
        ("filler-2",    ms(300), 0, 0, hdr("F2")),
        ("filler-3",    ms(400), 0, 0, hdr("F3")),
        ("filler-4",    ms(500), 0, 0, hdr("F4")),
    ])
    con.commit(); con.close()

def test_cursor():
    db = tmp_db()
    make_cursor_db(db)
    out = daemon.cursor_sessions(db)
    names = [s[1] for s in out]
    assert "Active chat" in names and "Waiting" in names, out
    assert "Too old, filtered" not in names and "Archived, filtered" not in names
    assert "Subagent, filtered" not in names and "bad-json" not in names
    byname = {s[1]: s for s in out}
    assert byname["Waiting"][3] == 1, "unread -> needsYou"
    assert byname["Active chat"][3] == 0
    assert 55 <= byname["Active chat"][2] <= 65, "age from lastUpdatedAt"
    assert byname["Only subtitle"][1] == "Only subtitle", "name falls back to subtitle"
    assert len(out) == 4, "top-4 cap"
    os.unlink(db)
    print("cursor: OK")

# ---------------- OpenCode ----------------
def make_opencode_db(path):
    con = sqlite3.connect(path)
    con.execute("""CREATE TABLE session_v2 (id TEXT PRIMARY KEY, project_id TEXT,
        directory TEXT, title TEXT, time_created INTEGER, time_updated INTEGER,
        time_archived INTEGER)""")
    ms = lambda age_s: int((NOW - age_s) * 1000)
    con.executemany(
        "INSERT INTO session_v2 (id, directory, title, time_updated, time_archived)"
        " VALUES (?,?,?,?,?)", [
        ("live", "/Users/zari/Documents/RA/RA", "Bench script", ms(120), None),
        ("no-title", "/Users/zari/Documents/RA/RA", None, ms(200), None),
        ("archived", "/x", "Archived one", ms(120), ms(100)),
        ("stale", "/x", "Stale", ms(3600), None),
    ])
    con.commit(); con.close()

def test_opencode():
    db = tmp_db()
    make_opencode_db(db)
    out = daemon.opencode_sessions(db)
    assert out[0][0] == "opencode" and out[0][1] == "Bench script", out
    assert any(s[1] == "RA" for s in out), "title None -> dir basename"
    assert not any("Archived" in s[1] or "Stale" in s[1] for s in out)
    assert all(s[3] == 0 for s in out)
    os.unlink(db)
    print("opencode: OK")

# ---------------- GitHub (pure parse) ----------------
# ---------------- GitHub (pure parse) ----------------
import datetime
def _iso(days_ago):
    t = time.time() - days_ago * 86400
    return datetime.datetime.fromtimestamp(t, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
# relative dates: PR#1 old (needsYou), PR#2 fresh, CI runs ~2h old — never rots
PR_JSON = {"items": [
    {"repository_url": "https://api.github.com/repos/zarigata/RA",
     "title": "Add local controller routing",
     "updated_at": _iso(4)},
    {"repository_url": "https://api.github.com/repos/zarigata/zen-os",
     "title": "Fix live boot",
     "updated_at": None, "created_at": _iso(0.08)},
]}
RUNS_OK = {"workflow_runs": [{"name": "CI", "conclusion": "success",
                              "created_at": _iso(0.08)}]}
RUNS_FAIL = {"workflow_runs": [{"name": "CI", "conclusion": "failure",
                                "created_at": _iso(0.08)}]}
RUNS_EMPTY = {}

def test_gh_parse():
    out = daemon.parse_gh_payloads(PR_JSON, [RUNS_FAIL, RUNS_OK, RUNS_EMPTY],
                                   ("zarigata/RA", "zarigata/zen-os", "zarigata/other"))
    bytask = {s[1]: s for s in out}
    ra_pr = bytask["PR RA: Add local controller routing"]
    assert ra_pr[0] == "gh" and ra_pr[3] == 1, "PR older than 1 day -> needsYou"
    assert bytask["PR zen-os: Fix live boot"][3] == 0, "fresh PR -> not needsYou"
    assert bytask["CI zarigata/RA: CI"][3] == 1, "failed CI -> needsYou"
    assert bytask["CI zarigata/zen-os: CI"][3] == 0, "green CI -> not needsYou"
    assert not any("other" in t for t in bytask), "empty runs skipped"
    print("gh parse: OK")

def test_gh_offline():
    # gh_items with a broken gh binary returns [] without raising
    out = daemon.gh_items(gh_path="/nonexistent/gh")
    assert out == [], out
    print("gh offline: OK")

# ---------------- protocol ----------------
def test_build_mixed():
    blob = daemon.build("4321", [("claude", "x", 5, 0), ("gh", "PR RA: y", 99, 1)])
    d = json.loads(blob)
    assert d["s"][1] == ["gh", "PR RA: y", 99, 1]
    assert "l" not in d and "d" not in d
    assert "f" not in d and "x" not in d, "steady state must not carry commands"
    # focus/discreet commands round-trip
    blob = daemon.build("4321", [], focus=1, discreet=1)
    d = json.loads(blob)
    assert d["f"] == 1 and d["x"] == 1
    print("build mixed: OK")

def test_daily():
    assert daemon.daily_summary([]) is None
    assert daemon.daily_summary([("a", "t", 3720, 0)]) == "1 sess · 1h02m"
    print("daily: OK")

def test_focus_phases():
    # mirror of firmware FOCUS_PHASE_S + focusRemaining walk (25/5 x 4)
    phases = [1500, 300, 1500, 300, 1500, 300, 1500, 300]
    assert sum(phases) == 7200, "4 x (25+5) min = 2h total"
    # 40 min in: phase 1 (first break), 20s left of it? 40m=2400s: 1500+300=1800 (phases 0,1), then 600 into phase 2 (work)
    el = 2400
    ph = 0
    while el >= phases[ph]:
        el -= phases[ph]
        ph = (ph + 1) & 7
    assert ph == 2 and phases[ph] - el == 900, (ph, phases[ph] - el)  # halfway in work 2
    print("focus phases: OK")

# ---------------- Antigravity (v0.6) ----------------
def make_antigravity_db(path, cwd="file:///Users/zari/Desktop/ROBOTOARIGATO"):
    # real layout: trajectory_metadata_blob holds ':' + 0x00 + len + file:// URL
    # (+ protobuf \x1a field markers trailing) — mirrored from the actual dbs
    con = sqlite3.connect(path)
    con.execute("CREATE TABLE trajectory_metadata_blob"
                " (id TEXT, data BLOB, PRIMARY KEY (id))")
    blob = (":\x00" + chr(len(cwd)) + cwd + "\x1a\x08something").encode("latin-1")
    con.execute("INSERT INTO trajectory_metadata_blob VALUES ('main', ?)", (blob,))
    con.commit(); con.close()
    os.utime(path, None)   # fresh

def test_antigravity():
    d = tempfile.mkdtemp()
    make_antigravity_db(d + "/a.db")
    make_antigravity_db(d + "/b.db",
                        cwd="file:///Users/zari/Documents/FeverEducation")
    out = daemon.antigravity_sessions(d)
    assert len(out) == 2 and all(s[0] == "anti" for s in out), out
    tasks = {s[1] for s in out}
    assert tasks == {"ROBOTOARIGATO", "FeverEducation"}, out
    assert all(s[3] == 0 for s in out), "no needsYou signal (ceiling)"
    assert all(s[2] < 5 for s in out), "age from mtime"
    # stale db is filtered
    os.utime(d + "/b.db", (NOW - 3600, NOW - 3600))
    out = daemon.antigravity_sessions(d)
    assert len(out) == 1, out
    # pure parse: control bytes, empty, no-url
    assert daemon.parse_antigravity_cwd(":\x006file:///a/B\x1a\x08x") == "B"
    assert daemon.parse_antigravity_cwd("") is None
    assert daemon.parse_antigravity_cwd("no urls") is None
    import shutil; shutil.rmtree(d)
    print("antigravity: OK")

# ---------------- Codex cwd (v0.6) ----------------
def test_codex_task():
    import tempfile
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False) as tf:
        tf.write('{"type":"session_meta","payload":{"cwd":"/Users/zari/w/RA"}}\n'
                 '{"type":"x"}\n')
        tf.flush()
        assert daemon.codex_task(tf.name) == "RA"
    os.unlink(tf.name)
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False) as tf:
        tf.write("garbage")   # no session_meta -> honest fallback
        tf.flush()
        assert daemon.codex_task(tf.name) == "codex"
    os.unlink(tf.name)
    print("codex task: OK")

# ---------------- CPU tick delta (v0.6) ----------------
def test_cpu_pct():
    assert daemon.cpu_pct((1000, 100), (1100, 150)) == 50
    assert daemon.cpu_pct((100, 10), (100, 10)) == 0, "no delta"
    assert daemon.cpu_pct((100, 0), (90, 0)) == 0, "counters wrapped: clamp"
    assert 0 <= daemon.cpu_pct((0, 0), (10**9, 10**9)) <= 100, "idle clamp"
    # read_cpu_ticks on this Mac: shape only (values vary)
    t = daemon.read_cpu_ticks()
    if t is not None:   # mac: real syscall; other hosts: None, fine
        assert t[0] >= t[1] >= 0 and t[0] > 0, t
        import time as _t; _t.sleep(0.05)
        t2 = daemon.read_cpu_ticks()
        assert t2[0] > t[0], "ticks advance"
    print("cpu pct: OK")

if __name__ == "__main__":
    test_cursor(); test_opencode(); test_gh_parse(); test_gh_offline()
    test_build_mixed(); test_daily(); test_focus_phases()
    test_antigravity(); test_codex_task(); test_cpu_pct()
    print("daemon/test_daemon.py: all passed")
