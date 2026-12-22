#!/usr/bin/env python3
"""Generate the Half an Umbrella conversation between default and Sura.

The default persona speaks with its neutral male reference. Sura uses
selected emotional profiles. Each line sets the silence that follows it.
Transport, validation, and WAV creation are handled by
websocket-profile-switch-test.py.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

from conversation_data import BUS_STOP_DIALOGUE


LINES = BUS_STOP_DIALOGUE


def main() -> int:
    project_dir = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--backend", choices=("cpu", "blas"), default="cpu",
                        help="expected backend; selects it when --server-binary is used; "
                             "use blas with the OpenBLAS build")
    parser.add_argument("--execution-mode", choices=("overlap", "serialized"), default="overlap",
                        help="expected executor mode; selects it when --server-binary is used")
    parser.add_argument("--seed", type=int, default=29,
                        help="synthesis turn seed (-1 for random; default: 29)")
    parser.add_argument("--delivery-mode", choices=("dialogue", "realtime"), default="dialogue",
                        help="WebSocket audio delivery mode; dialogue is buffered per line")
    parser.add_argument("--reference-conditioning", choices=("speaker-only", "icl"),
                        default="speaker-only",
                        help="conditioning mode; selects it when --server-binary is used")
    parser.add_argument("--output-dir", type=Path,
                        help="directory for WAVs and metadata; defaults to a "
                             "backend/mode-specific folder under outputs/")
    parser.add_argument("--server-binary", type=Path,
                        help="optionally launch this sura-server binary for the run")
    parser.add_argument("--models-dir", type=Path, default=project_dir / "models")
    parser.add_argument("--personas-dir", type=Path, default=project_dir / "personas")
    parser.add_argument("--cache-dir", type=Path, default=project_dir / "cache/conditioning")
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--codec-threads", type=int, default=3)
    parser.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--pause-ms", type=int,
                        help="override all between-line pauses (0 through 60000 ms); no trailing pause")
    parser.add_argument("--ready-timeout", type=float, default=300)
    args = parser.parse_args()
    if args.pause_ms is not None and not 0 <= args.pause_ms <= 60_000:
        parser.error("--pause-ms must be between 0 and 60000")
    if not (-1 <= args.seed <= 9_223_372_036_854_775_807):
        parser.error("--seed must be -1 or between 0 and 9223372036854775807")

    output_dir = (args.output_dir or project_dir / "outputs" /
                  f"default-sura-conversation-{args.backend}-{args.execution_mode}")
    output_dir = output_dir.expanduser().resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    command = [
        sys.executable, str(project_dir / "tools/websocket-profile-switch-test.py"),
        "--host", args.host,
        "--port", str(args.port),
        "--backend", args.backend,
        "--execution-mode", args.execution_mode,
        "--seed", str(args.seed),
        "--delivery-mode", args.delivery_mode,
        "--reference-conditioning", args.reference_conditioning,
        "--require-reference-texts",
        "--ready-timeout", str(args.ready_timeout),
        "--output-dir", str(output_dir),
    ]
    if args.server_binary:
        command.extend([
            "--start-server",
            "--server-binary", str(args.server_binary.expanduser().resolve()),
            "--models-dir", str(args.models_dir.expanduser().resolve()),
            "--personas-dir", str(args.personas_dir.expanduser().resolve()),
            "--cache-dir", str(args.cache_dir.expanduser().resolve()),
            "--threads", str(args.threads),
            "--codec-threads", str(args.codec_threads),
            "--stream-frames", str(args.stream_frames),
        ])
    for persona, emotion, text, _ in LINES:
        command.extend(["--voice-segment", f"{persona}/{emotion}={text}"])
    pauses_ms = [pause_ms for _, _, _, pause_ms in LINES]
    if args.pause_ms is not None:
        pauses_ms = [args.pause_ms] * (len(LINES) - 1) + [0]
    for pause_ms in pauses_ms:
        command.extend(["--silence-after-ms", str(pause_ms)])
    print(f"Half an Umbrella (default and Sura, {args.backend}/{args.execution_mode}, "
          f"{args.delivery_mode}, seed {args.seed}):", flush=True)
    print("  " + "\n  ".join(
        f"{persona} [{emotion}]: {text} (pause: {pause_ms} ms)"
        for (persona, emotion, text, _), pause_ms in zip(LINES, pauses_ms)
    ), flush=True)
    print(f"Output directory: {output_dir}", flush=True)
    result = subprocess.run(command, cwd=project_dir, check=False)
    if result.returncode == 0 and args.server_binary:
        (output_dir / "server.log").unlink(missing_ok=True)
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
