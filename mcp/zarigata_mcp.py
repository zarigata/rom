#!/usr/bin/env python3
"""Zarigata ROM — MCP server (stdio, JSON-RPC 2.0, zero deps).

Lets Claude Desktop / Claude Code / Cursor / any MCP client drive the
Zarigata desk pet device on your LAN.

Config (either):
  ~/.zarigata.json  {"ip":"192.168.1.x","pair":"1234"}   (written by install.sh)
  env: ZARIGATA_IP, ZARIGATA_PAIR

Tools:
  send_alert(msg)   -> banner on the device screen (5 min)
  start_focus()     -> pomodoro 25/5 x 4, pet gets headphones
  stop_focus()
  toggle_discreet() -> hide/show commands & paths on screen
  device_status()   -> is the device up, what firmware
"""
import json, os, socket, sys, urllib.request

PORT = 7770
CFG = os.path.expanduser("~/.zarigata.json")

def cfg():
    d = {}
    if os.path.exists(CFG):
        try:
            d = json.load(open(CFG))
        except Exception:
            pass
    return {"ip": os.environ.get("ZARIGATA_IP") or d.get("ip"),
            "pair": os.environ.get("ZARIGATA_PAIR") or d.get("pair")}

def send(fields):
    c = cfg()
    if not c["ip"] or not c["pair"]:
        return "no config: run install.sh (or set ZARIGATA_IP/ZARIGATA_PAIR)"
    fields["p"] = c["pair"]
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.sendto(json.dumps(fields, separators=(",", ":")).encode(), (c["ip"], PORT))
    s.close()
    return f"sent to {c['ip']}:{PORT}"

def device_status():
    c = cfg()
    if not c["ip"]:
        return "no config: run install.sh"
    try:
        with urllib.request.urlopen(f"http://{c['ip']}/api", timeout=4) as r:
            j = json.loads(r.read())
    except Exception as e:
        return f"device {c['ip']}: unreachable ({e.__class__.__name__})"
    # v0.5: live hook-tracker states (host-side; device /api has no room)
    states = ""
    try:
        with urllib.request.urlopen("http://127.0.0.1:7771/status", timeout=1.5) as r:
            rows = json.loads(r.read()).get("sessions") or []
        if rows:
            states = " states=[" + ", ".join(
                f"{r['ai']}:{r['state']}" for r in rows[:6]) + "]"
    except Exception:
        pass  # daemon off: device status still answers
    return (f"device {c['ip']}: ONLINE, ROM {j.get('rom')}, "
            f"paired={j.get('paired')}, sessions={j.get('sessions')}, "
            f"petMode={j.get('petMode')}, focus={j.get('focusOn')}, "
            f"pc={j.get('pc')}, crypto={j.get('crypto')!r}, "
            f"webhook={j.get('webhook')!r}{states}")

TOOLS = [
    {"name": "send_alert",
     "description": "Show a banner alert on the Zarigata pet screen (visible 5 min). "
                    "Use for 'build finished', 'kettle done', anything the human should glance at.",
     "inputSchema": {"type": "object", "required": ["msg"],
                     "properties": {"msg": {"type": "string", "maxLength": 60}}}},
    {"name": "start_focus",
     "description": "Start a pomodoro on the device: 25m focus / 5m break x 4. Pet wears headphones.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "stop_focus",
     "description": "Stop the focus timer on the device.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "toggle_discreet",
     "description": "Toggle discreet mode (hide commands/paths on the pet screen).",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "device_status",
     "description": "Check the Zarigata device: reachable, firmware version.",
     "inputSchema": {"type": "object", "properties": {}}},
]

def call(name, args):
    if name == "send_alert":
        return send({"w": str(args.get("msg", ""))[:60]})
    if name == "start_focus":
        return send({"f": 1})
    if name == "stop_focus":
        return send({"f": 0})
    if name == "toggle_discreet":
        return send({"x": 1})
    if name == "device_status":
        return device_status()
    raise ValueError(f"unknown tool {name}")

def rpc(req):
    m, rid = req.get("method"), req.get("id")
    if m == "initialize":
        return {"jsonrpc": "2.0", "id": rid, "result": {
            "protocolVersion": "2024-11-05",
            "capabilities": {"tools": {}},
            "serverInfo": {"name": "zarigata-rom", "version": "0.5.0"}}}
    if m == "tools/list":
        return {"jsonrpc": "2.0", "id": rid, "result": {"tools": TOOLS}}
    if m == "tools/call":
        try:
            out = call(req["params"]["name"], req["params"].get("arguments") or {})
            return {"jsonrpc": "2.0", "id": rid, "result":
                    {"content": [{"type": "text", "text": out}]}}
        except Exception as e:
            return {"jsonrpc": "2.0", "id": rid, "result":
                    {"content": [{"type": "text", "text": f"error: {e}"}],
                     "isError": True}}
    if m == "ping":
        return {"jsonrpc": "2.0", "id": rid, "result": {}}
    if rid is None:            # notification (initialized, cancelled...)
        return None
    return {"jsonrpc": "2.0", "id": rid,
            "error": {"code": -32601, "message": f"unknown: {m}"}}

def main():
    for line in sys.stdin:                     # one JSON-RPC per line
        line = line.strip()
        if not line:
            continue
        try:
            resp = rpc(json.loads(line))
        except Exception as e:
            resp = {"jsonrpc": "2.0", "id": None,
                    "error": {"code": -32700, "message": str(e)}}
        if resp:
            sys.stdout.write(json.dumps(resp, separators=(",", ":")) + "\n")
            sys.stdout.flush()

if __name__ == "__main__":
    if "--selftest" in sys.argv:
        # isolate from any real ~/.zarigata.json (installed hosts have one)
        import tempfile
        os.environ["HOME"] = tempfile.mkdtemp()
        globals()["CFG"] = os.path.join(os.environ["HOME"], ".zarigata.json")
        # tool dispatch over the wire, without a device
        assert rpc({"jsonrpc": "2.0", "id": 1, "method": "initialize"}
                   )["result"]["serverInfo"]["name"] == "zarigata-rom"
        names = [t["name"] for t in rpc({"jsonrpc": "2.0", "id": 2,
                "method": "tools/list"})["result"]["tools"]]
        assert names == ["send_alert", "start_focus", "stop_focus",
                         "toggle_discreet", "device_status"], names
        r = rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                 "params": {"name": "start_focus", "arguments": {}}})
        assert "no config" in r["result"]["content"][0]["text"]  # no cfg here: honest path
        print("mcp selftest OK:", " ".join(names))
    else:
        main()
