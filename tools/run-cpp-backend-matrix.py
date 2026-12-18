#!/usr/bin/env python3
"""Run selected long-text C++ backend/mode samples without touching others."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import sys


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=("cpu", "openblas", "onemkl", "blis"),
                        required=True,
                        help="run only this backend; CPU includes its selected execution mode")
    parser.add_argument("--mode", choices=("overlap", "serialized"), default="overlap",
                        help="execution mode to measure (default: overlap)")
    parser.add_argument("--cpu-cli", type=Path)
    parser.add_argument("--openblas-cli", type=Path)
    parser.add_argument("--onemkl-cli", type=Path)
    parser.add_argument("--blis-cli", type=Path)
    parser.add_argument("--model", type=Path, required=True)
    parser.add_argument("--codec", type=Path, required=True)
    parser.add_argument("--ref-wav", type=Path, required=True)
    parser.add_argument("--text-file", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--thread-counts", type=int, nargs="+", default=(3, 6),
                        help="set each of talker and codec worker counts")
    args = parser.parse_args()

    benchmark = Path(__file__).with_name("streaming-benchmark.py").resolve()
    cli_arg = {"cpu": args.cpu_cli, "openblas": args.openblas_cli,
               "onemkl": args.onemkl_cli, "blis": args.blis_cli}[args.backend]
    if cli_arg is None:
        parser.error(f"--{args.backend}-cli is required when --backend {args.backend} is selected")
    backend_selector = {"cpu": "cpu", "openblas": "blas",
                        "onemkl": "mkl", "blis": "blis"}[args.backend]
    spec_name = f"cpp-{args.backend}-{args.mode}"
    for threads in args.thread_counts:
        output = (args.output_dir / spec_name /
                  f"talker{threads}-codec{threads}").resolve()
        output.mkdir(parents=True, exist_ok=True)
        completed = sum(1 for run in range(1, args.repetitions + 1)
                        if (output / f"stream-{args.stream_frames}-run-{run}.log").is_file())
        if completed >= args.repetitions:
            print(f"\n=== {spec_name} threads={threads}+{threads}: already complete ===",
                  flush=True)
            continue
        command = [
            sys.executable, str(benchmark),
            "--cli", str(cli_arg.resolve()),
            "--model", str(args.model.resolve()),
            "--codec", str(args.codec.resolve()),
            "--ref-wav", str(args.ref_wav.resolve()),
            "--text", args.text_file.read_text(encoding="utf-8").strip(),
            "--seed", "41",
            "--threads", str(threads),
            "--codec-threads", str(threads),
            "--stream-frames", str(args.stream_frames),
            "--backend", backend_selector,
            "--repetitions", str(args.repetitions - completed),
            "--run-offset", str(completed),
            "--output-dir", str(output),
        ]
        environment = os.environ.copy()
        if args.mode == "serialized":
            command.append("--synchronous-codec")
        if args.backend == "openblas":
            environment["OPENBLAS_NUM_THREADS"] = "1"
        print(f"\n=== {spec_name} threads={threads}+{threads}, "
              f"resume at run {completed + 1} ===", flush=True)
        subprocess.run(command, check=True, env=environment)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
