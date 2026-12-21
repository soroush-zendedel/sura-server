#!/usr/bin/env python3
"""Compare the C++ and Rust WebSocket services using one shared CPU build."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import socket
import struct
import subprocess
import tempfile
import time
import wave

API = runpy.run_path(str(Path(__file__).with_name("websocket-acceptance.py")))


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def turn(connection, text, tid, seed, output=None):
    before = time.monotonic()
    API["send_json"](connection, {"type": "start", "turn_id": tid, "delivery_mode": "realtime", "seed": seed})
    accepted = API["event"](connection)
    if accepted.get("type") != "turn_accepted" or accepted.get("seed") != seed:
        raise RuntimeError(accepted)
    API["send_json"](connection, {"type": "text", "turn_id": tid, "text": text})
    API["send_json"](connection, {"type": "end", "turn_id": tid})
    pcm = bytearray()
    first = None
    sequence = 0
    while True:
        event = API["event"](connection)
        if isinstance(event, bytes):
            if first is None:
                first = time.monotonic() - before
            if event[:5] != b"SURA\x01":
                raise RuntimeError("bad frame header")
            length, number = struct.unpack("!HI", event[5:11])
            payload = event[11 + length:]
            if event[11:11 + length].decode() != tid or number != sequence or not payload or len(payload) % 2:
                raise RuntimeError("bad audio framing")
            sequence += 1
            pcm.extend(payload)
        elif event != {"type": "turn_complete", "turn_id": tid}:
            raise RuntimeError(event)
        else:
            break
    elapsed = time.monotonic() - before
    if not pcm:
        raise RuntimeError("empty audio")
    if output:
        with wave.open(str(output), "wb") as w:
            w.setparams((1, 2, 24000, 0, "NONE", "not compressed"))
            w.writeframes(pcm)
    duration = len(pcm) / 48000
    return {"first_audio_s": first, "wall_s": elapsed, "audio_s": duration,
            "rtf": elapsed / duration, "turns_per_minute": 60 / elapsed,
            "samples": len(pcm) // 2, "frames": sequence,
            "pcm_sha256": hashlib.sha256(pcm).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=["cpu"], required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--text", type=Path, required=True)
    parser.add_argument("--talker", type=Path, required=True)
    parser.add_argument("--codec", type=Path, required=True)
    parser.add_argument("--voice", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--cpus", required=True)
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--codec-threads", type=int, default=3)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--turns", type=int, default=3)
    args = parser.parse_args()
    if min(args.threads, args.codec_threads, args.rounds, args.turns) < 1 or args.seed < -1:
        parser.error("positive thread/round/turn counts and seed >= -1 are required")
    build = args.build_dir.resolve()
    text = args.text.read_text().strip()
    if not text or "\n\n" in text or len(text.encode()) > 16384:
        parser.error("comparison requires one text segment up to 16 KiB")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    out = args.output_dir.resolve()
    inputs = [build/"sura-server", build/"sura-rust-native", args.talker.resolve(),
              args.codec.resolve(), args.voice.resolve()]
    native = [p for p in build.rglob("*") if p.name == "libqwen-core.a" or
              (p.is_file() and not p.is_symlink() and p.name.startswith("libggml") and ".so" in p.name)]
    manifest = {"files": {p.name: digest(p) for p in inputs + native},
                "text_sha256": hashlib.sha256(text.encode()).hexdigest(),
                "seed": args.seed, "cpus": args.cpus, "threads": args.threads,
                "codec_threads": args.codec_threads, "rounds": args.rounds, "turns": args.turns,
                "backend": "cpu", "execution_mode": "overlap", "stream_frames": 4,
                "warmup": "one Hello there. turn per fresh process",
                "measurement": "start send through turn_complete, including start admission"}
    mf = out/"manifest.json"
    if mf.exists() and json.loads(mf.read_text()) != manifest:
        raise RuntimeError("output inputs changed, select a new output directory")
    mf.write_text(json.dumps(manifest, indent=2) + "\n")
    (out/"prompt.txt").write_text(text + "\n")
    for language in ("cpp", "rust"):
        exe = build/("sura-server" if language == "cpp" else "sura-rust-native")
        libraries = subprocess.check_output(["ldd", exe], text=True)
        (out/f"{language}-libraries.txt").write_text(libraries)
        for line in libraries.splitlines():
            if "libggml" in line and str(build) not in line:
                raise RuntimeError("native library does not resolve from the shared build")
    result_file = out/"results.json"
    rows = json.loads(result_file.read_text()) if result_file.exists() else []
    if len({r["pcm_sha256"] for r in rows}) > 1:
        raise RuntimeError("saved PCM mismatch needs investigation before resuming")
    for row in rows:
        wav = out/f'{row["server"]}-round-{row["round"]}-turn-{row["turn"]}.wav'
        with wave.open(str(wav)) as existing:
            pcm = existing.readframes(existing.getnframes())
        if hashlib.sha256(pcm).hexdigest() != row["pcm_sha256"]:
            raise RuntimeError(f"saved audio changed: {wav.name}")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SURA_", "QWEN_", "GGML_"))}
    env.update(SURA_SEED=str(args.seed), SURA_RUST_AUDIO_QUEUE_BYTES="1048576")
    for round_index in range(args.rounds):
        order = ("cpp", "rust") if round_index % 2 == 0 else ("rust", "cpp")
        for language in order:
            previous = [r for r in rows if r["round"] == round_index + 1 and r["server"] == language]
            if len(previous) == args.turns:
                continue
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                port = str(probe.getsockname()[1])
            with tempfile.TemporaryDirectory() as work, open(out/f"{language}-round-{round_index+1}-attempt-{len(previous)+1}.log", "w") as log:
                if language == "cpp":
                    command = [build/"sura-server", "--port", port, "--talker", args.talker.resolve(),
                               "--codec", args.codec.resolve(), "--personas-dir", Path(work)/"empty",
                               "--persona-wav", args.voice.resolve(), "--cache-dir", Path(work)/"cache",
                               "--threads", str(args.threads), "--codec-threads", str(args.codec_threads),
                               "--stream-frames", "4", "--backend", "cpu", "--execution-mode", "overlap"]
                else:
                    command = [build/"sura-rust-native", "serve", f"127.0.0.1:{port}",
                               args.talker.resolve(), args.codec.resolve(), args.voice.resolve(),
                               str(args.threads), str(args.codec_threads)]
                before = time.monotonic()
                process = subprocess.Popen(["taskset", "-c", args.cpus, *command], cwd=work, env=env, stdout=log, stderr=log)
                try:
                    deadline = time.monotonic() + 180
                    while True:
                        if process.poll() is not None:
                            raise RuntimeError(f"{language} exited, inspect {log.name}")
                        try:
                            connection = API["connect"]("127.0.0.1", int(port))
                            break
                        except ConnectionRefusedError:
                            if time.monotonic() > deadline:
                                raise RuntimeError("startup timeout")
                            time.sleep(.05)
                    startup = time.monotonic() - before
                    with connection:
                        turn(connection, "Hello there.", "warmup", args.seed)
                        for index in range(len(previous), args.turns):
                            name = f"{language}-round-{round_index+1}-turn-{index+1}"
                            row = turn(connection, text, name, args.seed, out/f"{name}.wav")
                            status = Path(f"/proc/{process.pid}/status").read_text()
                            row.update(server=language, round=round_index+1, turn=index+1,
                                       startup_conditioning_s=startup,
                                       peak_rss_mib=int(next(l.split()[1] for l in status.splitlines()
                                                             if l.startswith("VmHWM:"))) / 1024)
                            hashes = {r["pcm_sha256"] for r in rows}
                            if hashes and row["pcm_sha256"] not in hashes:
                                row["audio_mismatch"] = True
                            rows.append(row)
                            result_file.write_text(json.dumps(rows, indent=2) + "\n")
                            print(json.dumps(row), flush=True)
                            if row.get("audio_mismatch"):
                                raise RuntimeError("PCM differs, investigate before continuing performance comparison")
                finally:
                    process.terminate()
                    try:
                        process.wait(timeout=120)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                        raise RuntimeError("server did not stop in 120 seconds")


if __name__ == "__main__":
    main()
