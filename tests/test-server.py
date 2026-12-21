"""Exercise the real loopback transport in an isolated, model-free directory."""

import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import build_opener, ProxyHandler
import json

binary = Path(sys.argv[1]).resolve()
smoke = Path(__file__).resolve().parents[1] / "tools/websocket-smoke.py"
env = {k: v for k, v in os.environ.items() if not k.startswith("SURA_")}
with tempfile.TemporaryDirectory() as work:
    for args, message in [
        (["--port", "65536"], "port"),
        (["--talker", "missing"], "--codec"),
        (["--stream-frames", "3"], "stream-frames"),
    ]:
        result = subprocess.run(
            [binary, *args],
            env=env,
            cwd=work,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if result.returncode != 2 or message not in result.stderr:
            raise RuntimeError(result)

    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = str(probe.getsockname()[1])
    process = subprocess.Popen(
        [binary, "--port", port, "--models-dir", "missing"],
        cwd=work,
        env=env,
    )
    try:
        opener = build_opener(ProxyHandler({}))
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError("server exited during startup")
            try:
                with opener.open(
                    f"http://127.0.0.1:{port}/v1/info", timeout=2
                ) as reply:
                    info = json.load(reply)
                break
            except ConnectionRefusedError:
                time.sleep(0.05)
            except OSError as error:
                if not isinstance(
                    getattr(error, "reason", None), ConnectionRefusedError
                ):
                    raise
                time.sleep(0.05)
        else:
            raise RuntimeError("server did not start")
        if info["status"]["state"] != "not_ready":
            raise RuntimeError(info)
        result = subprocess.run(
            [sys.executable, smoke, "--port", port],
            check=True,
            capture_output=True,
            text=True,
            timeout=10,
        )
        if "not_ready" not in result.stdout:
            raise RuntimeError(result)
    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise
    if process.returncode:
        raise RuntimeError(f"shutdown failed with status {process.returncode}")
