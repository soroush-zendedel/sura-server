#!/usr/bin/env python3
"""Generate a roughly one-minute conversation between default and Sura.

The default persona speaks with its neutral male reference. Sura replies
using selected emotional profiles. Transport, validation, and WAV creation
are handled by websocket-profile-switch-test.py.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path


LINES = (
    ("default", "neutral", "Wait, did you hear that? There's something moving over by the old footbridge. Near those reeds."),
    ("sura", "curious", "Oh, I see it! Is that a basket? Wait... those are ears! Oh my goodness, it's a little puppy!"),
    ("default", "neutral", "You're right. Poor thing must have fallen in. The water's getting pretty high. I'll hold the lantern. Can you reach him?"),
    ("sura", "nervous", "I'm trying. Easy, little one... it's okay. Oh, he's shaking. Don't worry, sweetheart. We're not going to hurt you."),
    ("default", "neutral", "Careful! The ground's really slippery. Here, take my hand. I've got you. We need to get him away from the river."),
    ("sura", "relieved", "There! I've got him! Oh, he's so cold. Poor little thing. Let's get him somewhere warm, quickly."),
    ("default", "neutral", "There's a small shelter just up the path. I'll call the station office and see if anyone's reported a missing dog."),
    ("sura", "curious", "Hang on... there's a collar! His name is Milo. And look, there's a phone number on the tag. Maybe we can find his family."),
    ("default", "neutral", "Good news! I got through to his owners. They've been looking for him all evening. They're coming to get him now."),
    ("sura", "excited", "Really? Oh, that's wonderful! Milo, did you hear that? Your family's coming!"),
    ("default", "neutral", "Here they come. I think that's them by the gate. Looks like somebody's about to have a very happy reunion."),
    ("sura", "cheerful", "Milo! Look at that tail! Oh, they're so happy to see him. I'm just glad we heard him in time. What a night!"),
)


def main() -> int:
    project_dir = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--backend", choices=("cpu", "blas"), default="cpu",
                        help="expected backend; selects it when --server-binary is used")
    parser.add_argument("--reference-conditioning", choices=("speaker-only", "icl"),
                        default="speaker-only",
                        help="conditioning mode; selects it when --server-binary is used")
    parser.add_argument("--output-dir", type=Path,
                        default=project_dir / "outputs/default-sura-conversation")
    parser.add_argument("--server-binary", type=Path,
                        help="optionally launch this sura-server binary for the run")
    parser.add_argument("--models-dir", type=Path, default=project_dir / "../models")
    parser.add_argument("--personas-dir", type=Path, default=project_dir / "personas")
    parser.add_argument("--cache-dir", type=Path, default=project_dir / "cache/conditioning")
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--codec-threads", type=int, default=3)
    parser.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--pause-ms", type=int, default=650,
                        help="silence after each spoken line, from 1 through 60000 ms")
    parser.add_argument("--ready-timeout", type=float, default=300)
    args = parser.parse_args()
    if not 1 <= args.pause_ms <= 60_000:
        parser.error("--pause-ms must be between 1 and 60000")

    output_dir = args.output_dir.expanduser().resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    command = [
        sys.executable, str(project_dir / "tools/websocket-profile-switch-test.py"),
        "--host", args.host,
        "--port", str(args.port),
        "--backend", args.backend,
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
    for persona, emotion, text in LINES:
        command.extend(["--voice-segment", f"{persona}/{emotion}={text}"])
    command.extend(["--silence-after-ms", str(args.pause_ms)])
    print("Two-persona conversation (default male voice and Sura replies):", flush=True)
    print("  " + "\n  ".join(f"{persona} [{emotion}]: {text}"
                           for persona, emotion, text in LINES), flush=True)
    print(f"Output directory: {output_dir}", flush=True)
    return subprocess.run(command, cwd=project_dir, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
