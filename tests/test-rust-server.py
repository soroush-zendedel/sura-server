#!/usr/bin/env python3
"""Model-free loopback checks for the optional Rust WebSocket experiment."""
import base64
import os
from pathlib import Path
import runpy
import socket
import subprocess
import sys
import tempfile
import time

api = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools/websocket-acceptance.py"))
with socket.socket() as probe:
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
with tempfile.TemporaryFile() as log:
    p = subprocess.Popen([sys.argv[1], "serve", f"127.0.0.1:{port}",
                          "missing", "missing", "missing", "1", "1"],
                         env={k: v for k, v in os.environ.items() if not k.startswith("SURA_")},
                         stdout=log, stderr=log)
    try:
        for _ in range(100):
            try:
                connection = socket.create_connection(("127.0.0.1", port), timeout=1)
                connection.close()
                break
            except ConnectionRefusedError:
                if p.poll() is not None:
                    raise RuntimeError("Rust server exited during startup")
                time.sleep(.05)
        else:
            raise RuntimeError("Rust server failed to listen")
        for path, protocol, expected in (("/wrong", "sura.tts.v1", b"400"),
                                          ("/v1/tts", "wrong", b"400"),
                                          ("/v1/tts", "sura.tts.v1", b"101")):
            with socket.create_connection(("127.0.0.1", port), timeout=3) as s:
                key = base64.b64encode(os.urandom(16)).decode()
                s.sendall((f"GET {path} HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                           f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                           f"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: {protocol}\r\n\r\n").encode())
                headers = bytearray()
                while not headers.endswith(b"\r\n\r\n"):
                    headers.extend(api["exact"](s, 1))
                assert expected in headers.split(b"\r\n")[0], headers
                if expected == b"101":
                    assert api["event"](s)["type"] == "not_ready"
                    api["send_json"](s, {"type": "start", "turn_id": "test", "delivery_mode": "realtime"})
                    assert api["event"](s)["code"] == "not_ready"
    finally:
        p.terminate()
        p.wait(timeout=5)
