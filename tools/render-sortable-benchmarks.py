#!/usr/bin/env python3
"""Render Markdown benchmark tables as a standalone sortable HTML view."""

from __future__ import annotations

import argparse
from html import escape
from pathlib import Path
import re


def split_row(line: str) -> list[str]:
    return [cell.strip() for cell in line.strip().strip("|").split("|")]


def is_separator(line: str) -> bool:
    cells = split_row(line)
    return bool(cells) and all(re.fullmatch(r":?-{3,}:?", cell) for cell in cells)


def inline_markdown(value: str) -> str:
    value = escape(value)
    value = re.sub(r"`([^`]+)`", r"<code>\1</code>", value)
    value = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", value)
    value = re.sub(
        r"\[([^\]]+)\]\(([^)]+)\)",
        lambda m: f'<a href="{escape(m.group(2), quote=True)}">{m.group(1)}</a>',
        value,
    )
    return value


def collect_tables(markdown: str) -> list[tuple[str, list[str], list[list[str]]]]:
    tables = []
    heading = "Benchmark results"
    pending: list[str] = []

    def flush() -> None:
        nonlocal pending
        if len(pending) >= 3 and is_separator(pending[1]):
            header = split_row(pending[0])
            rows = [split_row(line) for line in pending[2:]]
            rows = [row for row in rows if len(row) == len(header)]
            tables.append((heading, header, rows))
        pending = []

    for line in markdown.splitlines():
        if line.startswith("|"):
            pending.append(line)
            continue
        flush()
        if line.startswith("#"):
            heading = line.lstrip("# ").strip()
    flush()
    return tables


def render(tables: list[tuple[str, list[str], list[list[str]]]]) -> str:
    sections = []
    for index, (heading, header, rows) in enumerate(tables, start=1):
        header_html = "".join(
            f'<th scope="col"><button type="button" aria-sort="none" '
            f'title="Sort by {escape(column, quote=True)}">{inline_markdown(column)}</button></th>'
            for column in header
        )
        body_rows = []
        for row in rows:
            cell_html = []
            for cell in row:
                first_link = re.search(r"\]\(([^)]+)\)", cell)
                sort_key = (f' data-sort-key="{escape(first_link.group(1), quote=True)}"'
                            if first_link else "")
                cell_html.append(f"<td{sort_key}>{inline_markdown(cell)}</td>")
            cells = "".join(cell_html)
            body_rows.append(f"<tr>{cells}</tr>")
        sections.append(
            f'<section><h2>{escape(heading)} · table {index}</h2>'
            f'<div class="table-scroll"><table><thead><tr>{header_html}</tr></thead>'
            f'<tbody>{"".join(body_rows)}</tbody></table></div></section>'
        )

    return """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Sortable backend benchmark tables</title>
<style>
:root { color-scheme: light dark; font: 15px/1.5 system-ui, sans-serif; }
body { margin: 0 auto; max-width: 1500px; padding: 1.25rem; }
a { color: #3978d4; }
.intro { margin-bottom: 1.5rem; }
.table-scroll { overflow-x: auto; margin: .75rem 0 2rem; }
table { border-collapse: collapse; width: 100%; }
th, td { border: 1px solid #8886; padding: .5rem .65rem; text-align: left; vertical-align: top; }
th { position: sticky; top: 0; background: Canvas; white-space: nowrap; }
th button { border: 0; background: none; color: inherit; cursor: pointer; font: inherit; font-weight: 700; padding: 0; }
th button::after { content: " ↕"; opacity: .55; }
th button[aria-sort="ascending"]::after { content: " ↑"; opacity: 1; }
th button[aria-sort="descending"]::after { content: " ↓"; opacity: 1; }
tbody tr:nth-child(even) { background: color-mix(in srgb, CanvasText 5%, Canvas); }
code { white-space: nowrap; }
</style>
</head>
<body>
<h1>Sortable backend benchmark tables</h1>
<p class="intro">Click any column heading to sort. Run-list metric columns sort by the first listed run; WAV-link columns sort by their first file path. The Markdown report remains authoritative for explanations, methodology, and the glossary: <a href="backend-benchmarks.md">open the full report</a>.</p>
""" + "\n".join(sections) + """
<script>
for (const table of document.querySelectorAll("table")) {
  table.querySelectorAll("th button").forEach((button, column) => {
    button.addEventListener("click", () => {
      const body = table.tBodies[0];
      const ascending = button.getAttribute("aria-sort") !== "ascending";
      table.querySelectorAll("th button").forEach(item => item.setAttribute("aria-sort", "none"));
      button.setAttribute("aria-sort", ascending ? "ascending" : "descending");
      const rows = [...body.rows];
      rows.sort((a, b) => {
        const left = a.cells[column].dataset.sortKey || a.cells[column].innerText.trim();
        const right = b.cells[column].dataset.sortKey || b.cells[column].innerText.trim();
        const leftNumber = Number.parseFloat(left.replaceAll(",", ""));
        const rightNumber = Number.parseFloat(right.replaceAll(",", ""));
        const comparison = Number.isNaN(leftNumber) || Number.isNaN(rightNumber)
          ? left.localeCompare(right, undefined, { numeric: true, sensitivity: "base" })
          : leftNumber - rightNumber;
        return ascending ? comparison : -comparison;
      });
      rows.forEach(row => body.appendChild(row));
    });
  });
}
</script>
</body>
</html>
"""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path("docs/backend-benchmarks.md"))
    parser.add_argument("--output", type=Path, default=Path("docs/backend-benchmarks-sortable.html"))
    args = parser.parse_args()
    tables = collect_tables(args.source.read_text(encoding="utf-8"))
    if not tables:
        parser.error(f"no Markdown tables found in {args.source}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(render(tables), encoding="utf-8")
    print(f"Rendered {len(tables)} tables to {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
