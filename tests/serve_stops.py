#!/usr/bin/env python3
"""`gamic --serve` answers a command and stops on Ctrl-C and on a plain `kill` (ctest: serve.stops).

  tests/serve_stops.py <gamic executable>
"""
import json
import signal
import socket
import subprocess
import sys
import time


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def main():
    for sent in (signal.SIGINT, signal.SIGTERM):
        port = free_port()
        engine = subprocess.Popen([sys.argv[1], "--serve", "--game", "orbs", "--port", str(port)],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            for _ in range(200):
                try:
                    connection = socket.create_connection(("127.0.0.1", port), timeout=10)
                    break
                except OSError:
                    time.sleep(0.05)
            else:
                sys.exit("the engine did not start listening within 10 s")
            with connection:
                connection.sendall(b'{"cmd": "status"}\n')
                if not json.loads(connection.makefile().readline())["ok"]:
                    sys.exit("status failed")
            engine.send_signal(sent)
            engine.wait(timeout=5)
        except subprocess.TimeoutExpired:
            sys.exit(f"still running 5 s after {sent.name}")
        finally:
            if engine.poll() is None:
                engine.kill()
    print("stopped on SIGINT and SIGTERM")


if __name__ == "__main__":
    main()
