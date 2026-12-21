"""Check repository-relative Markdown file links in project-owned documents."""

import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import unquote, urlsplit

root = Path(__file__).resolve().parents[1]
paths = (
    subprocess.check_output(
        [
            "git",
            "ls-files",
            "-z",
            "--cached",
            "--others",
            "--exclude-standard",
            "--",
            "*.md",
            ":!third_party",
        ],
        cwd=root,
    )
    .decode()
    .split("\0")
)
source_files = set(filter(None, subprocess.check_output(
    ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
    cwd=root,
).decode().split("\0")))
errors = []
for name in filter(None, paths):
    document = root / name
    if not document.is_file() or document.is_symlink():
        continue
    in_code = False
    for line_no, line in enumerate(document.read_text(encoding="utf-8").splitlines(), 1):
        if line.lstrip().startswith(("```", "~~~")):
            in_code = not in_code
        if in_code:
            continue
        for match in re.finditer(r"\[[^\]]+\]\(([^ )]+)\)", line):
            target = urlsplit(match[1])
            if target.scheme or not target.path:
                continue
            path = (document.parent / unquote(target.path)).resolve()
            if root not in path.parents and path != root or not path.exists():
                errors.append(f"{document.relative_to(root)}:{line_no} missing {match[1]}")
                continue
            relative = path.relative_to(root).as_posix()
            available = relative in source_files or (
                path.is_dir() and any(name.startswith(relative + "/") for name in source_files)
            )
            if not available:
                errors.append(f"{document.relative_to(root)}:{line_no} target excluded from source {match[1]}")
if errors:
    sys.exit("\n".join(errors))
print("Local Markdown file links passed")
