#!/usr/bin/env python3
"""Run a story-like, roughly one-minute Sura WebSocket listening sample.

The scenario starts with Sura's neutral profile, then changes emotion at
story beats and inserts short silences. It delegates transport, protocol
validation, WAV writing, and optional server startup to the reusable
websocket-profile-switch-test.py client.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path


SEGMENTS = (
    ("neutral", "Just before closing, I found a little boy waiting alone at the station. Rain tapped softly against the dark windows."),
    ("curious", "His dog, Milo, had chased a paper boat into the old garden. We went to look. He had drawn a map on his ticket."),
    ("nervous", "The rain grew heavier, then we heard a tiny bark behind the locked greenhouse door. I called his name while he held my hand."),
    ("relieved", "Milo was muddy but safe. The boy wrapped him in his coat, and they both laughed. Milo was shivering, so we shared my scarf."),
    ("cheerful", "When the train arrived, they waved goodbye. I walked home smiling all the way. They promised to visit the station again tomorrow."),
)


def main() -> int:
    project_dir = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--backend", choices=("cpu", "blas"), default="cpu",
                        help="expected backend; selects it when --server-binary is used")
    parser.add_argument("--output-dir", type=Path,
                        default=project_dir / "outputs/sura-one-minute-conversation")
    parser.add_argument("--server-binary", type=Path,
                        help="optionally launch this sura-server binary for the run")
    parser.add_argument("--models-dir", type=Path, default=project_dir / "../models")
    parser.add_argument("--personas-dir", type=Path, default=project_dir / "personas")
    parser.add_argument("--cache-dir", type=Path, default=project_dir / "cache/conditioning")
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--codec-threads", type=int, default=3)
    parser.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--pause-ms", type=int, default=900,
                        help="silence after each story beat, from 1 through 60000 ms")
    parser.add_argument("--ready-timeout", type=float, default=300)
    args = parser.parse_args()
    if not 1 <= args.pause_ms <= 60_000:
        parser.error("--pause-ms must be between 1 and 60000")

    args.output_dir = args.output_dir.expanduser().resolve()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    client = project_dir / "tools/websocket-profile-switch-test.py"
    command = [
        sys.executable, str(client),
        "--host", args.host,
        "--port", str(args.port),
        "--backend", args.backend,
        "--persona", "sura",
        "--require-reference-texts",
        "--ready-timeout", str(args.ready_timeout),
        "--output-dir", str(args.output_dir),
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
    for emotion, text in SEGMENTS:
        command.extend(["--segment", f"{emotion}={text}"])
    command.extend(["--silence-after-ms", str(args.pause_ms)])
    print("Running Sura's neutral-to-emotional story sample:", flush=True)
    print("  " + "\n  ".join(f"[{emotion}] {text}" for emotion, text in SEGMENTS), flush=True)
    print(f"Output directory: {args.output_dir}", flush=True)
    return subprocess.run(command, cwd=project_dir, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
