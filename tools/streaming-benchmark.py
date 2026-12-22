#!/usr/bin/env python3
"""Repeatable single-utterance callback benchmark for the qwen-tts CLI.

Build qwen-tts first. Provide explicit talker, codec, and reference WAV paths.
Each repetition starts a fresh process, uses a fixed seed, captures the live
WAV stream, and reports wall-clock time to first audio payload and RTF.
"""

import argparse
import os
import pathlib
import re
import resource
import select
import struct
import subprocess
import tempfile
import time


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cli", required=True, type=pathlib.Path)
    ap.add_argument("--model", required=True, type=pathlib.Path)
    ap.add_argument("--codec", required=True, type=pathlib.Path)
    ap.add_argument("--ref-wav", required=True, type=pathlib.Path)
    ap.add_argument("--text", required=True)
    ap.add_argument("--seed", type=int, default=41)
    ap.add_argument("--threads", type=int, default=0)
    ap.add_argument("--codec-threads", type=int, default=0)
    ap.add_argument("--repetitions", type=int, default=3)
    ap.add_argument("--run-offset", type=int, default=0,
                    help="start numbering after this many already-completed runs")
    ap.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=8)
    ap.add_argument("--backend", choices=("cpu", "blas", "mkl", "blis"),
                    help="explicit qwen-tts backend selector")
    ap.add_argument("--synchronous-codec", action="store_true",
                    help="benchmark the serialized executor path as an overlap baseline")
    ap.add_argument("--output-dir", type=pathlib.Path, required=True)
    a = ap.parse_args()
    a.output_dir.mkdir(parents=True, exist_ok=True)

    for run in range(a.run_offset + 1, a.run_offset + a.repetitions + 1):
        wav_path = a.output_dir / f"stream-{a.stream_frames}-run-{run}.wav"
        command = [str(a.cli), "--model", str(a.model), "--codec", str(a.codec),
                   "--ref-wav", str(a.ref_wav), "--seed", str(a.seed),
                   "--stream-frames", str(a.stream_frames), "-o", "-"]
        if a.backend:
            command += ["--backend", a.backend]
        if a.threads:
            command += ["--threads", str(a.threads)]
        if a.codec_threads:
            command += ["--codec-threads", str(a.codec_threads)]
        first_audio = None
        start = time.monotonic()
        usage_before = resource.getrusage(resource.RUSAGE_CHILDREN)
        with tempfile.TemporaryFile(mode="w+b") as errors, wav_path.open("wb") as wav:
            proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=errors,
                                    env={**os.environ, **({"QWEN_CODEC_SYNC": "1"} if a.synchronous_codec else {})})
            proc.stdin.write((a.text + "\n").encode("utf-8"))
            proc.stdin.close()
            while True:
                ready, _, _ = select.select([proc.stdout], [], [], 0.1)
                if ready:
                    block = os.read(proc.stdout.fileno(), 65536)
                    if not block:
                        break
                    if first_audio is None and wav.tell() + len(block) > 44:
                        first_audio = time.monotonic() - start
                    wav.write(block)
            rc = proc.wait()
            elapsed = time.monotonic() - start
            errors.seek(0)
            diagnostic = errors.read().decode("utf-8", errors="replace")
        usage_after = resource.getrusage(resource.RUSAGE_CHILDREN)
        data = wav_path.read_bytes()
        if (rc or len(data) < 46 or data[:4] != b"RIFF" or
                data[8:12] != b"WAVE" or data[36:40] != b"data"):
            raise SystemExit(f"run {run} failed (exit={rc}); see {wav_path}\n{diagnostic}")
        # qwen-tts writes to stdout and uses 0x7fffffff as the streaming RIFF
        # and data lengths. Finalize both fields once the output file is complete.
        audio_bytes = len(data) - 44
        if audio_bytes % 2 or len(data) - 8 > 0xFFFFFFFF:
            raise SystemExit(f"run {run} produced an invalid PCM WAV size: {wav_path}")
        with wav_path.open("r+b") as wav:
            wav.seek(4)
            wav.write(struct.pack("<I", len(data) - 8))
            wav.seek(40)
            wav.write(struct.pack("<I", audio_bytes))
        audio_seconds = audio_bytes / (2 * 24000)
        rtf_match = re.search(r"RTF ([0-9.]+)", diagnostic)
        log_path = wav_path.with_suffix(".log")
        log_path.write_text(diagnostic, encoding="utf-8")
        queue_match = re.search(r"\[CodecWorker\] commands=(\d+) peak_queued_frames=(\d+) producer_wait=([0-9.]+) ms", diagnostic)
        cpu_s = ((usage_after.ru_utime + usage_after.ru_stime) -
                 (usage_before.ru_utime + usage_before.ru_stime))
        cpu_pct = 100.0 * cpu_s / elapsed if elapsed > 0 else 0.0
        print(f"run={run} cap={a.stream_frames} first_audio_s={first_audio or -1:.3f} "
              f"wall_s={elapsed:.3f} audio_s={audio_seconds:.3f} "
              f"rtf={rtf_match.group(1) if rtf_match else 'unavailable'} "
              f"cpu_s={cpu_s:.3f} cpu_pct={cpu_pct:.1f} "
              f"maxrss_kib={usage_after.ru_maxrss} "
              f"queue={queue_match.groups() if queue_match else 'unavailable'} "
              f"wav={wav_path} log={log_path}")


if __name__ == "__main__":
    main()
