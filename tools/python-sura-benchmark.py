#!/usr/bin/env python3
"""Run one Python Sura long-text sample and report end-to-end metrics.

This benchmark driver invokes the configured Sura CLI as a subprocess; it does
not import the parent Sura package into the C++ server runtime. It observes the
CLI's temporary WAV while frames are written to estimate first-audio latency.
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import resource
import subprocess
import time
import wave


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sura", type=Path, required=True, help="venv Sura executable")
    parser.add_argument("--config", type=Path, required=True, help="Python Sura TOML config")
    parser.add_argument("--text", type=Path, required=True, help="UTF-8 text file")
    parser.add_argument("--output", type=Path, required=True, help="WAV destination")
    parser.add_argument("--threads", type=int, required=True)
    parser.add_argument("--codec-threads", type=int, required=True)
    parser.add_argument("--stream-frames", type=int, default=4, choices=(1, 2, 4, 8))
    parser.add_argument("--persona-id", default="default")
    parser.add_argument("--emotion-id", default="neutral")
    parser.add_argument("--paragraph-max-chars", type=int, default=1200)
    args = parser.parse_args()

    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        parser.error(f"output already exists: {output}")
    log_path = output.with_suffix(".log")
    command = [
        str(args.sura.resolve()), "say", str(args.text.resolve()),
        "--config", str(args.config.resolve()),
        "--persona-id", args.persona_id,
        "--emotion-id", args.emotion_id,
        "--cpu-threads", str(args.threads),
        "--cpu-codec-threads", str(args.codec_threads),
        "--cpu-stream-frames", str(args.stream_frames),
        "--output", str(output), "--no-play", "--no-save-text",
    ]
    environment = os.environ.copy()
    environment["SURA_PARAGRAPH_BASED"] = "true"
    environment["SURA_PARAGRAPH_MAX_CHARS"] = str(args.paragraph_max_chars)

    started = time.monotonic()
    first_audio = None
    usage_before = resource.getrusage(resource.RUSAGE_CHILDREN)
    with log_path.open("wb") as log:
        process = subprocess.Popen(command, cwd=output.parent, env=environment,
                                   stdout=log, stderr=subprocess.STDOUT)
        pending_glob = f".{output.name}.*.pending"
        while process.poll() is None:
            if first_audio is None:
                for pending in output.parent.glob(pending_glob):
                    try:
                        if pending.stat().st_size > 44:
                            first_audio = time.monotonic() - started
                            break
                    except FileNotFoundError:
                        pass
            time.sleep(0.01)
        return_code = process.wait()
    elapsed = time.monotonic() - started
    usage_after = resource.getrusage(resource.RUSAGE_CHILDREN)
    if return_code != 0:
        raise SystemExit(f"Sura failed with exit code {return_code}; see {log_path}")
    if not output.is_file():
        raise SystemExit(f"Sura did not create its WAV; see {log_path}")

    with wave.open(str(output), "rb") as wav:
        duration = wav.getnframes() / wav.getframerate()
        if wav.getframerate() != 24_000 or wav.getnchannels() != 1:
            raise SystemExit("unexpected WAV format; expected 24 kHz mono")
    cpu_seconds = ((usage_after.ru_utime + usage_after.ru_stime) -
                   (usage_before.ru_utime + usage_before.ru_stime))
    rss_gib = usage_after.ru_maxrss / (1024 * 1024)
    result = {
        "audio_s": round(duration, 3),
        "first_audio_s": round(first_audio, 3) if first_audio is not None else None,
        "wall_s": round(elapsed, 3),
        "rtf_end_to_end": round(elapsed / duration, 3) if duration else None,
        "cpu_s": round(cpu_seconds, 3),
        "cpu_average_percent": round(100 * cpu_seconds / elapsed, 1) if elapsed else None,
        "peak_rss_gib": round(rss_gib, 3),
        "wav": str(output),
        "log": str(log_path),
    }
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
