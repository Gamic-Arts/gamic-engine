#!/usr/bin/env python3
"""MCP server (stdio, stdlib only) that lets an agent drive the engine as native tools.

Tools:
  gamic_run_scenario  run a scenario headless; returns the JSON summary + screenshots as images
  gamic_serve         start (or reuse) a headless `gamic --serve` instance for live control
  gamic_command       send any debug-server command (status/step/get/set/spawn/input/dump/...)
  gamic_screenshot    capture the running instance and return the PNG as an image

Registered for Claude Code in .mcp.json. Engine binary: $GAMIC_BIN or build/dev/bin/gamic.
"""
import base64
import json
import os
import socket
import subprocess
import sys
import time

# Project root (Claude Code starts MCP servers there): $GAMIC_PROJECT_ROOT or the current directory.
ROOT = os.path.abspath(os.environ.get("GAMIC_PROJECT_ROOT") or os.getcwd())
GAMIC_BIN = os.environ.get("GAMIC_BIN", os.path.join(ROOT, "build", "dev", "bin", "gamic"))
DEFAULT_PORT = int(os.environ.get("GAMIC_PORT", "7777"))
_serve_proc = None

TOOLS = [
    {
        "name": "gamic_run_scenario",
        "description": "Run a scenario JSON headless (deterministic). Returns the engine's summary "
                       "(result, failures, screenshots) and attaches each screenshot as an image.",
        "inputSchema": {"type": "object", "properties": {
            "scenario": {"type": "string", "description": "Path, e.g. assets/scenarios/testbed_character.json"},
            "extra_args": {"type": "array", "items": {"type": "string"},
                           "description": "Extra CLI flags, e.g. [\"--frames\",\"300\",\"--screenshot\",\"300:out/x.png\"]"}},
            "required": ["scenario"]},
    },
    {
        "name": "gamic_serve",
        "description": "Start a headless engine in serve mode (paused, controlled via gamic_command). "
                       "Reuses an engine already listening on the port (e.g. the windowed game).",
        "inputSchema": {"type": "object", "properties": {
            "game": {"type": "string", "description": "game name (default: the build's default game)"},
            "scene": {"type": "string", "description": "Optional scene override, e.g. scenes/test_collect.json"},
            "port": {"type": "integer"}}},
    },
    {
        "name": "gamic_command",
        "description": "Send one debug-server command and return the JSON response. Examples: "
                       "{\"cmd\":\"status\"}, {\"cmd\":\"step\",\"n\":60}, {\"cmd\":\"get\",\"entity\":\"player\"}, "
                       "{\"cmd\":\"set\",\"entity\":\"player\",\"component\":\"Transform\",\"values\":{\"position\":[0,3,0]}}, "
                       "{\"cmd\":\"input\",\"action\":\"jump\",\"down\":true}, {\"cmd\":\"help\"}.",
        "inputSchema": {"type": "object", "properties": {
            "command": {"type": "object"}, "port": {"type": "integer"}}, "required": ["command"]},
    },
    {
        "name": "gamic_screenshot",
        "description": "Capture the running engine's current frame and return it as an image.",
        "inputSchema": {"type": "object", "properties": {
            "path": {"type": "string"}, "port": {"type": "integer"}}},
    },
]


def engine_send(cmd, port, timeout=60.0):
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.sendall((json.dumps(cmd) + "\n").encode())
        buf = b""
        while not buf.endswith(b"\n"):
            chunk = s.recv(1 << 16)
            if not chunk:
                break
            buf += chunk
    return json.loads(buf.decode() or "{}")


def image_content(path):
    full = path if os.path.isabs(path) else os.path.join(ROOT, path)
    with open(full, "rb") as f:
        return {"type": "image", "data": base64.b64encode(f.read()).decode(), "mimeType": "image/png"}


def text(obj):
    return {"type": "text", "text": obj if isinstance(obj, str) else json.dumps(obj, indent=2)}


def call_tool(name, args):
    port = int(args.get("port", DEFAULT_PORT))
    if name == "gamic_run_scenario":
        cmd = [GAMIC_BIN, "--scenario", args["scenario"]] + list(args.get("extra_args", []))
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=600)
        lines = [l for l in p.stdout.strip().splitlines() if l.startswith("{")]
        summary = json.loads(lines[-1]) if lines else {"result": "error"}
        content = [text(summary)]
        if p.returncode != 0:
            content.append(text("stderr (tail):\n" + "\n".join(p.stderr.strip().splitlines()[-25:])))
        for shot in summary.get("screenshots", []):
            try:
                content.append(image_content(shot))
            except OSError:
                pass
        return content, p.returncode != 0
    if name == "gamic_serve":
        global _serve_proc
        try:
            return [text({"reused": True, "status": engine_send({"cmd": "status"}, port, 5)})], False
        except OSError:
            pass
        cmd = [GAMIC_BIN, "--serve", "--port", str(port), ] + (["--game", args["game"]] if args.get("game") else [])
        if args.get("scene"):
            cmd += ["--scene", args["scene"]]
        _serve_proc = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            time.sleep(0.1)
            try:
                return [text({"started": True, "pid": _serve_proc.pid, "status": engine_send({"cmd": "status"}, port, 5)})], False
            except OSError:
                if _serve_proc.poll() is not None:
                    return [text(f"engine exited with {_serve_proc.returncode}; run it in a shell to see errors: {' '.join(cmd)}")], True
        return [text("engine did not start listening within 10s")], True
    if name == "gamic_command":
        resp = engine_send(args["command"], port)
        return [text(resp)], not resp.get("ok", False)
    if name == "gamic_screenshot":
        path = args.get("path", "out/mcp/screenshot.png")
        resp = engine_send({"cmd": "screenshot", "path": path}, port)
        if not resp.get("ok"):
            return [text(resp)], True
        return [text(resp), image_content(path)], False
    return [text(f"unknown tool {name}")], True


def handle(msg):
    method, mid = msg.get("method"), msg.get("id")
    if method == "initialize":
        return {"protocolVersion": msg.get("params", {}).get("protocolVersion", "2025-06-18"),
                "capabilities": {"tools": {}}, "serverInfo": {"name": "gamic", "version": "0.1.0"}}
    if method == "tools/list":
        return {"tools": TOOLS}
    if method == "tools/call":
        params = msg.get("params", {})
        try:
            content, is_error = call_tool(params.get("name"), params.get("arguments", {}) or {})
        except ConnectionRefusedError:
            content, is_error = [text("no engine listening — call gamic_serve first or start the windowed game")], True
        except Exception as e:  # report, don't crash the server
            content, is_error = [text(f"{type(e).__name__}: {e}")], True
        return {"content": content, "isError": is_error}
    if method == "ping":
        return {}
    if mid is None:
        return None  # notification
    raise KeyError(method)


def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        msg = json.loads(line)
        try:
            result = handle(msg)
            if msg.get("id") is None:
                continue
            out = {"jsonrpc": "2.0", "id": msg["id"], "result": result}
        except KeyError as e:
            out = {"jsonrpc": "2.0", "id": msg.get("id"), "error": {"code": -32601, "message": f"method not found: {e}"}}
        sys.stdout.write(json.dumps(out) + "\n")
        sys.stdout.flush()
    if _serve_proc and _serve_proc.poll() is None:
        _serve_proc.terminate()


if __name__ == "__main__":
    main()
