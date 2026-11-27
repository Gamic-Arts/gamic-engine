#!/usr/bin/env python3
"""gamicctl — talk to a running engine's debug server (windowed `gamic`, or `gamic --serve`).

Examples:
  tools/gamicctl.py status
  tools/gamicctl.py step 60
  tools/gamicctl.py entities RigidBody
  tools/gamicctl.py get player
  tools/gamicctl.py set player Transform '{"position": [0, 3, 0]}'
  tools/gamicctl.py state
  tools/gamicctl.py input jump down        # hold;  `input jump up` to release
  tools/gamicctl.py screenshot out/now.png
  tools/gamicctl.py raw '{"cmd": "raycast", "origin": [0, 5, 0], "direction": [0, -1, 0]}'
Options: --port N (default $GAMIC_PORT or 7777). Exit code 1 if the engine answers ok=false.
"""
import json
import os
import socket
import sys


def send(cmd, port, timeout=30.0):
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.sendall((json.dumps(cmd) + "\n").encode())
        buf = b""
        while not buf.endswith(b"\n"):
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
    return json.loads(buf.decode() or "{}")


def build(argv):
    if not argv:
        raise SystemExit(__doc__)
    c, a = argv[0], argv[1:]
    if c == "raw":
        return json.loads(a[0])
    if c == "step":
        return {"cmd": "step", "n": int(a[0]) if a else 1}
    if c in ("get", "destroy"):
        return {"cmd": c, "entity": a[0]}
    if c == "entities":
        return {"cmd": "entities", **({"component": a[0]} if a else {})}
    if c == "set":
        return {"cmd": "set", "entity": a[0], "component": a[1], "values": json.loads(a[2])}
    if c == "set_state":
        return {"cmd": "set_state", "values": json.loads(a[0])}
    if c == "input":
        return {"cmd": "input", "action": a[0], "down": (a[1] if len(a) > 1 else "down") != "up"}
    if c == "screenshot":
        return {"cmd": "screenshot", **({"path": a[0]} if a else {})}
    if c == "spawn":
        return {"cmd": "spawn", "prefab": a[0], **({"name": a[1]} if len(a) > 1 else {})}
    if c in ("load_scene",):
        return {"cmd": c, "path": a[0]}
    if c == "reset":
        return {"cmd": "reset", **({"seed": int(a[0])} if a else {})}
    return {"cmd": c}


def main():
    argv = sys.argv[1:]
    port = int(os.environ.get("GAMIC_PORT", "7777"))
    if len(argv) >= 2 and argv[0] == "--port":
        port, argv = int(argv[1]), argv[2:]
    try:
        resp = send(build(argv), port)
    except ConnectionRefusedError:
        sys.exit(f"no engine on 127.0.0.1:{port} — start `build/dev/bin/gamic` or `gamic --serve`")
    if "help" in resp:
        print(resp["help"])
    else:
        print(json.dumps(resp, indent=2))
    sys.exit(0 if resp.get("ok") else 1)


if __name__ == "__main__":
    main()
