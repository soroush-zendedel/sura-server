#!/usr/bin/env python3
"""Verify or export a portable benchmark bundle without publishing it."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import zipfile


def members(root):
    root = root.resolve()
    manifest = json.loads((root / "manifest.json").read_text())
    seen = set()
    for entry in manifest["artifacts"]:
        name = entry["path"]
        relative = PurePosixPath(name)
        if relative.is_absolute() or ".." in relative.parts or "\\" in name or name in seen:
            raise ValueError(f"unsafe or duplicate artifact path {name}")
        seen.add(name)
        path = root / name
        if not path.resolve().is_relative_to(root) or any(
            parent.is_symlink() for parent in [path, *path.parents] if parent != root
        ):
            raise ValueError(f"artifact escapes bundle or uses a symlink {name}")
        data = path.read_bytes()
        if len(data) != entry["bytes"] or hashlib.sha256(data).hexdigest() != entry["sha256"]:
            raise ValueError(f"artifact checksum mismatch {name}")
        yield name, data


def verify_links(files):
    for name, data in files.items():
        if not name.endswith(".md"):
            continue
        for target in re.findall(r"\[[^\]]*\]\(([^ )]+)\)", data.decode()):
            if "://" in target or target.startswith("#"):
                continue
            path = str(PurePosixPath(name).parent / target.split("#")[0])
            if path not in files:
                raise ValueError(f"missing bundle link {name} -> {target}")


def export(root, archive):
    files = dict(members(root))
    for name in ("manifest.json", "report.md"):
        if (root / name).is_symlink():
            raise ValueError(f"metadata must not be a symlink {name}")
        files[name] = (root / name).read_bytes()
    verify_links(files)
    if archive.exists() or archive.with_suffix(archive.suffix + ".sha256").exists():
        raise FileExistsError("archive or checksum already exists")
    archive.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED) as output:
        for name, data in sorted(files.items()):
            output.writestr(f"{root.name}/{name}", data)
    # Verify the serialized archive, including all portable relative links.
    with zipfile.ZipFile(archive) as output:
        if output.testzip():
            raise ValueError("archive CRC check failed")
        actual = {name.split("/", 1)[1]: output.read(name) for name in output.namelist()}
    if actual != files:
        raise ValueError("archive contents changed")
    verify_links(actual)
    checksum = hashlib.sha256(archive.read_bytes()).hexdigest()
    archive.with_suffix(archive.suffix + ".sha256").write_text(f"{checksum}  {archive.name}\n")
    return len(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["verify", "export"])
    parser.add_argument("run", type=Path)
    parser.add_argument("--archive", type=Path)
    args = parser.parse_args()
    if args.command == "export":
        if args.archive is None:
            parser.error("--archive is required for export")
        count = export(args.run, args.archive)
    else:
        files = dict(members(args.run))
        files["report.md"] = (args.run / "report.md").read_bytes()
        files["manifest.json"] = (args.run / "manifest.json").read_bytes()
        verify_links(files)
        count = len(files)
    print(f"Verified {count} files in {args.run.name}")


if __name__ == "__main__":
    main()
