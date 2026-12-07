#!/usr/bin/env python3
"""hermesd — Hermes agent mini-screen daemon.

Discovers the ESP mini-screen on the LAN (UDP broadcast), pairs via the
4-digit code shown on the device, reads Hermes agent state, and pushes it
to the device every 5s over UDP (port 7770).

Stdlib only — no new dependencies.

Data contract (Hermes -> hermesd -> device):
  Hermes writes state JSON: {"todos":3,"tasks":"deploy, review","tps":47.2,"uptime":"1h12m"}
  hermesd wraps + signs it:  {"p":"<pair>","todos":3,"tasks":"...","tps":47.2,"uptime":"..."}

Usage:
  ./hermesd.py                    # discover, pair, push (interactive first run)
  ./hermesd.py --ip 192.168.1.50 --pair 1234  # skip discovery, pair directly
  ./hermesd.py --selftest         # assert-based self-check, no network
"""
import argparse, json, os, socket, sys, time, glob

CONFIG = os.path.expanduser("~/.hermes-miniscreen.json")
STATE_FILE = os.path.expanduser("~/.hermes-miniscreen-state.json")
UDP_PORT = 7770
DISCOVER_PORT = 7771
DISCOVER_TIMEOUT = 5.0   # seconds to listen for device broadcast
PUSH_INTERVAL = 5.0      # seconds between config pushes


# ---------------- config ----------------
def load_config():
    if os.path.exists(CONFIG):
        try:
            return json.load(open(CONFIG))
        except Exception:
            pass
    return {}

def save_config(cfg):
    with open(CONFIG, "w") as f:
        json.dump(cfg, f, indent=2)


# ---------------- Hermes state reader ----------------
def read_hermes_state():
    """Read Hermes agent state JSON from STATE_FILE.
    Returns dict with todos, tasks, tps, uptime — or None if unavailable."""
    if not os.path.exists(STATE_FILE):
        return None
    try:
        d = json.load(open(STATE_FILE))
        return {
            "todos": int(d.get("todos", 0)),
            "tasks": str(d.get("tasks", ""))[:96],
            "tps": float(d.get("tps", 0.0)),
            "uptime": str(d.get("uptime", ""))[:32],
        }
    except Exception:
        return None


# ---------------- UDP discovery (device -> hermesd broadcast) ----------------
def discover_device(timeout=DISCOVER_TIMEOUT):
    """Listen for device discovery broadcast. Returns (ip, board, pair, paired) or None."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        sock.bind(("", DISCOVER_PORT))
    except OSError:
        sock.close()
        return None
    sock.settimeout(timeout)
    try:
        while True:
            data, addr = sock.recvfrom(512)
            try:
                msg = json.loads(data.decode())
            except Exception:
                continue
            if msg.get("board") and msg.get("ip"):
                return (msg["ip"], msg.get("board", "?"), msg.get("pair", "0000"),
                        msg.get("paired", False))
    except socket.timeout:
        return None
    finally:
        sock.close()


# ---------------- config pusher (hermesd -> device unicast) ----------------
def build_config(pair, state):
    return {"p": pair, "todos": state.get("todos", 0),
            "tasks": state.get("tasks", ""),
            "tps": state.get("tps", 0.0),
            "uptime": state.get("uptime", "")}

def push_config(ip, pair, state):
    blob = json.dumps(build_config(pair, state), separators=(",", ":"))
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.sendto(blob.encode(), (ip, UDP_PORT))
        s.close()
        return True
    except OSError:
        return False


# ---------------- main ----------------
def main():
    ap = argparse.ArgumentParser(description="hermesd — Hermes mini-screen daemon")
    ap.add_argument("--ip", help="device IP (skip discovery)")
    ap.add_argument("--pair", help="pair code (skip pairing prompt)")
    ap.add_argument("--selftest", action="store_true", help="assert self-check, no network")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    cfg = load_config()
    ip = args.ip or cfg.get("ip")
    pair = args.pair or cfg.get("pair")

    # ---- discovery ----
    if not ip:
        print("hermesd: discovering ESP mini-screen on LAN...")
        found = discover_device()
        if not found:
            print("hermesd: no device found. Make sure the ESP is powered on and on the same LAN.")
            print("         First boot: device opens AP 'hermes-miniscreen' (pass 'hermes123')")
            print("         Connect to that AP, browse http://192.168.4.1, enter your Wi-Fi.")
            return 1
        ip, board, pair, paired = found
        print(f"hermesd: found {board} at {ip}, pair={pair}, paired={paired}")

    # ---- pairing ----
    if not pair:
        print(f"hermesd: device {ip} shows pair code on screen.")
        pair = input("Enter the 4-digit pair code from the device: ").strip()
        if len(pair) != 4 or not pair.isdigit():
            print("hermesd: pair code must be 4 digits.")
            return 1

    save_config({"ip": ip, "pair": pair})
    print(f"hermesd: linked to {ip} (pair {pair}). Pushing state every {PUSH_INTERVAL}s.")
    print("         Ctrl-c to stop.")

    # ---- push loop ----
    try:
        while True:
            state = read_hermes_state() or {"todos": 0, "tasks": "", "tps": 0.0, "uptime": ""}
            ok = push_config(ip, pair, state)
            if ok:
                print(f"  pushed: todos={state['todos']} tps={state['tps']} tasks={state['tasks'][:40]}")
            else:
                print("  push failed (device unreachable), retrying...")
            time.sleep(PUSH_INTERVAL)
    except KeyboardInterrupt:
        print("\nhermesd: stopped.")
    return 0


# ---------------- selftest ----------------
def selftest():
    # build_config wraps state correctly
    blob = build_config("1234", {"todos": 3, "tasks": "deploy, review", "tps": 47.2, "uptime": "1h12m"})
    d = json.loads(blob)
    assert d["p"] == "1234"
    assert d["todos"] == 3
    assert d["tasks"] == "deploy, review"
    assert d["tps"] == 47.2
    assert d["uptime"] == "1h12m"

    # read_hermes_state: missing file -> None
    import tempfile
    tmp = tempfile.mkdtemp()
    global STATE_FILE
    STATE_FILE = os.path.join(tmp, "does-not-exist.json")
    assert read_hermes_state() is None

    # read_hermes_state: valid file
    STATE_FILE = os.path.join(tmp, "state.json")
    with open(STATE_FILE, "w") as f:
        json.dump({"todos": 7, "tasks": "test, ship", "tps": 12.5, "uptime": "2h30m"}, f)
    st = read_hermes_state()
    assert st == {"todos": 7, "tasks": "test, ship", "tps": 12.5, "uptime": "2h30m"}, st

    # read_hermes_state: truncates long fields
    with open(STATE_FILE, "w") as f:
        json.dump({"todos": 0, "tasks": "x" * 200, "tps": 0.0, "uptime": "y" * 100}, f)
    st = read_hermes_state()
    assert len(st["tasks"]) <= 96, st["tasks"]
    assert len(st["uptime"]) <= 32, st["uptime"]

    # build_config: missing keys -> defaults
    d2 = json.loads(build_config("0000", {}))
    assert d2 == {"p": "0000", "todos": 0, "tasks": "", "tps": 0.0, "uptime": ""}, d2

    print("selftest OK")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\nhermesd: stopped.")
        sys.exit(0)
