#!/usr/bin/env python3
"""Runs a scenario that needs the WebSocket echo server: starts tools/ws_echo_server.py on a port, runs
`gamic --scenario <file>`, and exits with gamic's code.   ws_scenario.py <gamic> <scenario.json> [port]"""
import os, subprocess, sys, threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ws_echo_server  # noqa: E402

gamic, scenario = sys.argv[1], sys.argv[2]
port = int(sys.argv[3]) if len(sys.argv) > 3 else 7781
ready = threading.Event()
threading.Thread(target=ws_echo_server.serve, args=(port, ready), daemon=True).start()
ready.wait(5)
sys.exit(subprocess.call([gamic, "--scenario", scenario]))
