#!/usr/bin/env python3
"""Export a committed source revision and check its distribution contents."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import subprocess
import tarfile
import tempfile


DEMO_AUDIO = {
    "demo/full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-conversation.wav",
    "demo/full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-streaming-benchmark.wav",
    "demo/full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-conversation.wav",
    "demo/full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-streaming-benchmark.wav",
    "demo/full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-conversation.wav",
    "demo/full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-streaming-benchmark.wav",
    "demo/full-benchmark-assets/presentation-cpu-1x1-serialized-conversation.wav",
    "demo/full-benchmark-assets/presentation-cpu-1x1-serialized-streaming-benchmark.wav",
    "demo/full-benchmark-assets/presentation-openblas-1x1-serialized-conversation.wav",
    "demo/full-benchmark-assets/presentation-openblas-1x1-serialized-streaming-benchmark.wav",
    "demo/media/bus-stop-conversation.wav",
    "demo/media/bus-stop-cpu-6x6.wav",
    "demo/media/bus-stop-openblas-6x6.wav",
    "demo/media/one-speaker-cpu-1x1-serialized.wav",
    "demo/media/one-speaker-openblas-1x1-serialized.wav",
}


def verify(archive):
    required = {"README.md", "LICENSE", "NOTICE", "CMakeLists.txt",
                "personas/default/neutral.wav", "personas/default/LICENSE.md",
                "third_party/qwentts.cpp/LICENSE", "third_party/qwentts.cpp/ggml/LICENSE"}
    forbidden = {"build", "outputs", "models", "cache", ".git", ".aws", ".codex",
                 ".agents", ".venv", "venv", "__pycache__", "sura-server-rust"}
    files = set()
    with tarfile.open(archive, "r:gz") as source:
        for member in source.getmembers():
            path = PurePosixPath(member.name)
            if path.is_absolute() or ".." in path.parts or path.parts[0] != "sura-server":
                raise ValueError(f"unsafe archive member {member.name}")
            if member.issym() or member.islnk():
                raise ValueError(f"unexpected archive link {member.name}")
            parts = path.parts[1:]
            if not parts or member.isdir():
                continue
            relative = "/".join(parts)
            if parts[0] in forbidden or any(p in {"private", "local"} for p in parts[:2]):
                raise ValueError(f"private or generated path {relative}")
            if path.suffix in {".gguf", ".zip", ".log", ".o", ".so", ".a", ".pyc"}:
                raise ValueError(f"generated artifact {relative}")
            if path.name == ".env" or path.name.startswith(".env.") and path.name != ".env.example":
                raise ValueError(f"private configuration {relative}")
            if (
                path.suffix == ".wav"
                and relative != "personas/default/neutral.wav"
                and relative not in DEMO_AUDIO
            ):
                raise ValueError(f"unselected recording {relative}")
            files.add(relative)
    if required - files:
        raise ValueError(f"missing release files {sorted(required - files)}")
    return len(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ref", default="HEAD", help="committed revision to export")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    if not args.verify_only:
        if args.output.exists() or args.output.with_suffix(args.output.suffix + ".sha256").exists():
            raise FileExistsError("archive or checksum already exists")
        revision = subprocess.check_output(
            ["git", "rev-parse", "--verify", f"{args.ref}^{{commit}}"], cwd=root, text=True
        ).strip()
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=args.output.parent) as work:
            pending = Path(work) / "pending.tar.gz"
            subprocess.run(["git", "archive", "--format=tar.gz", "--prefix=sura-server/",
                            f"--output={pending.resolve()}", revision], cwd=root, check=True)
            verify(pending)
            with args.output.open("xb") as output:
                output.write(pending.read_bytes())
    count = verify(args.output)
    if not args.verify_only:
        checksum = hashlib.sha256(args.output.read_bytes()).hexdigest()
        args.output.with_suffix(args.output.suffix + ".sha256").write_text(
            f"{checksum}  {args.output.name}\n"
        )
        print(f"Exported commit {revision}")
    print(f"Verified {count} source files")


if __name__ == "__main__":
    main()
