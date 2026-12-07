#!/usr/bin/env python3
"""hermesd assert-based self-check — no network, no device needed."""
import json, os, sys, tempfile

# import functions from hermesd.py without running main()
sys.path.insert(0, os.path.dirname(__file__))
import importlib.util
spec = importlib.util.spec_from_file_location("hermesd", os.path.join(os.path.dirname(__file__), "hermesd.py"))
hermesd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hermesd)

# 1. build_config wraps state correctly
blob = hermesd.build_config("1234", {"todos": 3, "tasks": "deploy, review", "tps": 47.2, "uptime": "1h12m"})
assert blob["p"] == "1234", blob
assert blob["todos"] == 3, blob
assert blob["tasks"] == "deploy, review", blob
assert blob["tps"] == 47.2, blob
assert blob["uptime"] == "1h12m", blob

# 2. build_config defaults for missing keys
d2 = hermesd.build_config("0000", {})
assert d2 == {"p": "0000", "todos": 0, "tasks": "", "tps": 0.0, "uptime": ""}, d2

# 3. read_hermes_state: missing file -> None
tmp = tempfile.mkdtemp()
hermesd.STATE_FILE = os.path.join(tmp, "missing.json")
assert hermesd.read_hermes_state() is None

# 4. read_hermes_state: valid file
hermesd.STATE_FILE = os.path.join(tmp, "state.json")
with open(hermesd.STATE_FILE, "w") as f:
    json.dump({"todos": 7, "tasks": "test, ship", "tps": 12.5, "uptime": "2h30m"}, f)
st = hermesd.read_hermes_state()
assert st == {"todos": 7, "tasks": "test, ship", "tps": 12.5, "uptime": "2h30m"}, st

# 5. read_hermes_state truncates long fields
with open(hermesd.STATE_FILE, "w") as f:
    json.dump({"todos": 0, "tasks": "x" * 200, "tps": 0.0, "uptime": "y" * 100}, f)
st = hermesd.read_hermes_state()
assert len(st["tasks"]) <= 96, st["tasks"]
assert len(st["uptime"]) <= 32, st["uptime"]

print("selftest OK")
