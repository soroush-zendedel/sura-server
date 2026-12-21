"""Exercise the real loopback transport in an isolated, model-free directory."""

import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import ProxyHandler, Request, build_opener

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

    for invalid_seed in ("-2", "1.5", "41x", "9223372036854775808"):
        result = subprocess.run(
            [binary, "--models-dir", "missing"],
            env={**env, "SURA_SEED": invalid_seed},
            cwd=work,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if result.returncode != 2 or "SURA_SEED" not in result.stderr:
            raise RuntimeError(result)

    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = str(probe.getsockname()[1])
    Path(work, ".env").write_text(
        "SURA_THREADS=1\nSURA_STREAM_FRAMES=2\nSURA_CODEC_THREADS=1\nSURA_SEED=41\n",
        encoding="utf-8",
    )
    env.update(SURA_THREADS="2", SURA_CODEC_THREADS="2", SURA_API_KEY="test-only-secret")
    process = subprocess.Popen(
        [binary, "--port", port, "--models-dir", "missing", "--threads", "3"],
        cwd=work,
        env=env,
    )
    try:
        opener = build_opener(ProxyHandler({}))
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError("server exited during startup")
            try:
                with opener.open(f"http://127.0.0.1:{port}/v1/info", timeout=2) as reply:
                    info = json.load(reply)
                break
            except ConnectionRefusedError:
                time.sleep(0.05)
            except OSError as error:
                if not isinstance(getattr(error, "reason", None), ConnectionRefusedError):
                    raise
                time.sleep(0.05)
        else:
            raise RuntimeError("server did not start")
        options = info["turn_options"]
        if options["default_seed"] != 41 or "seed" not in options["start_fields"]:
            raise RuntimeError(options)
        if info["status"]["state"] != "not_ready":
            raise RuntimeError(info)

        def request(path, status=200, method="GET"):
            req = Request(f"http://127.0.0.1:{port}{path}", method=method)
            try:
                response = opener.open(req, timeout=3)
            except HTTPError as error:
                response = error
            with response:
                if response.status != status:
                    raise RuntimeError(f"{path} returned {response.status}, expected {status}")
                return json.load(response)

        settings = request("/v1/settings")
        if (settings["talker_threads"], settings["codec_threads"], settings["stream_frames"]) != (
            3,
            2,
            2,
        ):
            raise RuntimeError("expected CLI > environment > file precedence")
        if env["SURA_API_KEY"] in json.dumps([settings, info]):
            raise RuntimeError("secret included in service metadata")
        if request("/health/live")["status"] != "alive":
            raise RuntimeError("liveness failed")
        if request("/health/ready", 503)["reason_code"] != "model_unavailable":
            raise RuntimeError("unexpected readiness reason")
        for path in ("/", "/v1/catalog", "/v1/cache/status", "/v1/models"):
            request(path)
        request("/v1/admin/restart", 401, "POST")
        request("/v1/cache/refresh", 401, "POST")
        request("/v1/settings", 401, "PUT")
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
