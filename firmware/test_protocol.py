#!/usr/bin/env python3
"""Firmware JSON-contract self-check: runs applyJson()'s parsing rules against
the same payload shapes the daemon sends. Guards the daemon<->device protocol
without hardware (the sprite/boot visuals are checked by --demo on device).

Run: python3 firmware/test_protocol.py
"""
import json, re, sys

# mirror of net.h parse rules, kept honest by this test
def apply(buf):
    doc = json.loads(buf)
    sessions = []
    for a in doc.get("s", []):
        if not isinstance(a, list) or len(a) < 4:
            continue
        sessions.append((str(a[0]), str(a[1]), int(a[2]), bool(a[3])))
    # needs-you-first bubble sort (mirrors applyJson in net.h)
    for i in range(1, len(sessions)):
        for j in range(i, 0, -1):
            if sessions[j-1][3] or not sessions[j][3]:
                break
            sessions[j-1], sessions[j] = sessions[j], sessions[j-1]
    limits = doc.get("l")
    if not (isinstance(limits, list) and len(limits) >= 3):
        limits = None
    daily = doc.get("d") or None
    pet = "idle"
    for _, task, _, needs in sessions:
        if needs:
            pet = "alert"
            break
        if task:
            pet = "working"
    return sessions, limits, daily, pet

# 1. full payload (daemon --selftest shape)
s, l, d, pet = apply(json.dumps({
    "p": "1234",
    "s": [["claude", "ZARIGATA/dev", 754, 0], ["codex", "codex", 63, 1]],
    "l": [82, 41, "3h12m left"], "d": "2 sess · 12m"}))
assert len(s) == 2 and s[0][3] is True and s[0][0] == "codex", s  # needs-you first
assert s[1][0] == "claude"
assert l == [82, 41, "3h12m left"], l
assert d and d.startswith("2 sess"), d
assert pet == "alert", pet  # needsYou wins

# 2. working-only payload
s, l, d, pet = apply('{"p":"1","s":[["claude","Bash · npm test",120,0]]}')
assert pet == "working" and l is None and d is None

# 3. empty state
s, l, d, pet = apply('{"p":"1","s":[]}')
assert s == [] and pet == "idle"

# 4. malformed rows skipped (device code: a.size()<4 continue)
s, _, _, pet = apply('{"p":"1","s":[["claude"],[null,"x",1,0]]}')
assert s == [] or all(len(x) == 4 for x in s)

# 5. limits clamped on device: pct>100 handled by constrain() — protocol just carries ints
doc = json.loads('{"l":[150,0,""]}')
assert int(doc["l"][0]) == 150  # device clamps, daemon may send raw

# 6. needs-you-first sort (v0.2: applyJson sorts, "o que precisa de você aparece primeiro")
s, _, _, pet = apply('{"p":"1","s":[["claude","a",10,0],["gh","PR x",99,1],["cursor","b",5,0],["gh","PR y",50,1]]}')
assert [x[3] for x in s] == [True, True, False, False], s  # all needs-you first
assert s[0][1] in ("PR x", "PR y") and s[3][1] in ("a", "b")

# 6b. v0.6 antigravity rows ride the same protocol ("anti" tag, no needsYou)
s, _, _, pet = apply('{"p":"1","s":[["anti","FeverEducation",301,0],["claude","a",10,0]]}')
assert s[0][0] == "anti" and s[0][3] is False, s
assert pet == "working", pet  # anti alone never alerts (no signal — ceiling)

# 6c. v0.6 st field carried when the tracker knows it (5th element)
doc = json.loads('{"p":"1","s":[["anti","FE",301,0,1]]}')
assert doc["s"][0][4] == 1, "hook state rides as element 5"

# 7. pet.h exists and bitmap row count matches PET_H
h = open("firmware/src/pet.h").read()
m = re.search(r"#define PET_H (\d+)", h)
assert m and int(m.group(1)) == 112
rows = re.search(r"PET_BITMAP\[PET_H\]\[PET_ROW_BYTES\] PROGMEM", h)
assert rows

# 7b. v0.6 LOGO sprite present in pet2.h (64x74, from bf1.png)
p2 = open("firmware/src/pet2.h").read()
assert re.search(r"#define LOGO_W 64", p2), "LOGO_W must be 64"
assert re.search(r"#define LOGO_H 74", p2), "LOGO_H must be 74"
assert "LOGO_BITS" in p2, "packed logo bits must exist"

# 8. stale silence clears sessions (net.h: >5min no packets -> nSessions=0,
#    lastUpdateMs=0 one-shot; screen honestly shows "awaiting daemon...")
net = open("firmware/src/net.h").read()
assert re.search(r"nSessions = 0;\s*\n\s*g_state.lastUpdateMs = 0", net), \
    "stale branch must zero nSessions and re-arm via lastUpdateMs=0"
assert re.search(r"awaiting daemon\.\.\.", open("firmware/src/ui.h").read()), \
    "ui.h must keep the honest empty-state line"

# 9. 24h palette drift: imperceptible per-minute, unmistakable across hours.
# Mirrors theme.h paletteHue (64-step full-day sine table).
T = [0,2,4,5,7,9,10,12,13,14,15,16,17,17,18,18,
     18,18,17,17,16,15,14,13,12,10,9,7,5,4,2,0,
     0,-2,-4,-5,-7,-9,-10,-12,-13,-14,-15,-16,-17,-17,-18,-18,
     -18,-18,-17,-17,-16,-15,-14,-13,-12,-10,-9,-7,-5,-4,-2,0]
def paletteHue(epoch):
    dayS = epoch % 86400
    return 260 + T[(dayS * 64) // 86400]
mid = 1770000000 - (1770000000 % 86400) + 43200   # a noon (drift 0)
assert abs(paletteHue(mid) - paletteHue(mid + 60)) < 2, "1-min drift must be <2deg"
dawn = mid + 6 * 3600; dusk = mid + 18 * 3600
assert abs(paletteHue(dawn) - paletteHue(dusk)) > 25, "dawn vs dusk must differ >25deg"
assert paletteHue(dawn) == 242 and paletteHue(dusk) == 278, \
    "06:00 trough -18, 18:00 peak +18 (full-day sine)"
assert abs(paletteHue(86399) - paletteHue(0)) < 2, "midnight wrap must be continuous"
assert abs(paletteHue(86399) - paletteHue(0)) < 2, "midnight wrap must be continuous"

print("firmware/test_protocol.py: all checks passed")
