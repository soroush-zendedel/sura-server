#!/usr/bin/env python3
"""Generate a presentation run, standalone benchmark, and thread evidence.

Use the bus-stop preset for the shared two-person dialogue or provide one text.
The standalone streaming benchmark measures the first dialogue line for the
preset. Thread samples are written as CSV at a configurable interval.
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import html
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import threading
import time
import wave

from conversation_data import BUS_STOP_DIALOGUE


PROJECT_DIR = Path(__file__).resolve().parents[1]
SERVER_CLIENT = PROJECT_DIR / "tools/websocket-profile-switch-test.py"
STREAM_BENCHMARK = PROJECT_DIR / "tools/streaming-benchmark.py"
DEFAULT_TALKER = "qwen-talker-0.6b-base-Q4_K_M.gguf"
DEFAULT_CODEC = "qwen-tokenizer-12hz-Q4_K_M.gguf"


def executable_for(pid: int) -> str | None:
    try:
        value = os.readlink(f"/proc/{pid}/exe").removesuffix(" (deleted)")
        return str(Path(value).resolve())
    except (FileNotFoundError, PermissionError, OSError):
        return None


def find_pid(executable: Path, port: int | None = None) -> int | None:
    expected = str(executable.expanduser().resolve())
    for entry in Path("/proc").glob("[0-9]*"):
        try:
            pid = int(entry.name)
            if executable_for(pid) != expected:
                continue
            if port is not None:
                command = (entry / "cmdline").read_bytes().replace(b"\0", b" ")
                if b"--port" not in command or str(port).encode() not in command:
                    continue
            return pid
        except (ValueError, FileNotFoundError, PermissionError, OSError):
            continue
    return None


def task_snapshot(pid: int) -> dict[int, tuple[str, int, int]]:
    tasks: dict[int, tuple[str, int, int]] = {}
    root = Path(f"/proc/{pid}/task")
    try:
        entries = list(root.iterdir())
    except (FileNotFoundError, PermissionError, OSError):
        return tasks
    for task in entries:
        try:
            tid = int(task.name)
            name = (task / "comm").read_text(encoding="utf-8").strip()
            raw = (task / "stat").read_text(encoding="utf-8")
            fields = raw[raw.rfind(")") + 2:].split()
            user_ticks, system_ticks = int(fields[11]), int(fields[12])
            cpu = int(fields[36]) if len(fields) > 36 else -1
            tasks[tid] = (name, user_ticks + system_ticks, cpu)
        except (ValueError, IndexError, FileNotFoundError, PermissionError, OSError):
            continue
    return tasks


def sample_threads(pid: int, role: str, output: Path, interval_ms: int,
                   stop: threading.Event) -> None:
    ticks_per_second = os.sysconf("SC_CLK_TCK")
    previous: dict[int, tuple[int, float]] = {}
    start = time.monotonic()
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(("utc_time", "elapsed_seconds", "role", "pid", "tid",
                         "thread_name", "cpu_percent", "cpu_number"))
        while not stop.is_set():
            now = time.monotonic()
            stamp = dt.datetime.now(dt.timezone.utc).isoformat(timespec="milliseconds")
            for tid, (name, total_ticks, cpu) in task_snapshot(pid).items():
                old = previous.get(tid)
                percent = 0.0
                if old is not None and now > old[1]:
                    percent = max(0.0, (total_ticks - old[0]) / ticks_per_second /
                                  (now - old[1]) * 100.0)
                previous[tid] = (total_ticks, now)
                writer.writerow((stamp, f"{now - start:.3f}", role, pid, tid,
                                 name, f"{percent:.1f}", cpu))
            stream.flush()
            stop.wait(interval_ms / 1000.0)


def begin_sampler(pid: int, role: str, output: Path, interval_ms: int):
    stop = threading.Event()
    thread = threading.Thread(target=sample_threads,
                              args=(pid, role, output, interval_ms, stop), daemon=True)
    thread.start()
    return stop, thread


def redact_paths(path: Path, replacements: dict[str, str]) -> None:
    if not path.is_file():
        return
    value = path.read_text(encoding="utf-8", errors="replace")
    for source, replacement in replacements.items():
        if source:
            value = value.replace(source, replacement)
    path.write_text(value, encoding="utf-8")


def wait_for_pid(executable: Path, owner: subprocess.Popen, timeout: float,
                 port: int | None = None) -> int | None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if owner.poll() is not None:
            return None
        pid = find_pid(executable, port)
        if pid is not None:
            return pid
        time.sleep(0.1)
    return None


def run_profile(args: argparse.Namespace,
                segments: list[tuple[str, str, str, int]], output: Path,
                server_binary: Path, personas_dir: Path) -> tuple[int | None, str]:
    conversation_dir = output / "conversation"
    conversation_dir.mkdir(parents=True, exist_ok=True)
    command = [
        sys.executable, str(SERVER_CLIENT),
        "--start-server", "--server-binary", str(server_binary),
        "--host", args.host, "--port", str(args.port),
        "--backend", args.backend, "--execution-mode", args.execution_mode,
        "--delivery-mode", args.delivery_mode, "--seed", str(args.seed),
        "--reference-conditioning", args.reference_conditioning,
        "--max-audio-queue-bytes", str(args.max_audio_queue_bytes),
        "--models-dir", str(args.models_dir), "--personas-dir", str(personas_dir),
        "--cache-dir", str(args.cache_dir), "--threads", str(args.threads),
        "--codec-threads", str(args.codec_threads), "--stream-frames", str(args.stream_frames),
        "--ready-timeout", str(args.ready_timeout), "--require-reference-texts",
        "--output-dir", str(conversation_dir),
    ]
    for persona, emotion, text, pause_ms in segments:
        command.extend(("--voice-segment", f"{persona}/{emotion}={text}",
                        "--silence-after-ms", str(pause_ms)))
    log_path = conversation_dir / "client.log"
    stop = sampler = None
    server_pid = None
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=PROJECT_DIR, stdout=log,
                                   stderr=subprocess.STDOUT, text=True)
        server_pid = wait_for_pid(server_binary, process, args.ready_timeout, args.port)
        if server_pid is not None:
            stop, sampler = begin_sampler(server_pid, "server", output / "threads-server.csv",
                                          args.sample_interval_ms)
        result = process.wait()
    if stop is not None:
        stop.set()
        sampler.join(timeout=3)
    if result != 0:
        raise RuntimeError(f"conversation client failed with status {result}; see {log_path}")
    redact_paths(log_path, {str(PROJECT_DIR): ".", str(args.models_dir.expanduser().resolve()): "<MODEL_DIR>",
                            str(personas_dir): "<PERSONAS_DIR>"})
    return server_pid, log_path.read_text(encoding="utf-8", errors="replace")


def run_benchmark(args: argparse.Namespace, text: str, output: Path,
                  cli: Path, talker: Path, codec: Path, reference_wav: Path) -> tuple[str, int | None]:
    benchmark_dir = output / "benchmark"
    benchmark_dir.mkdir(parents=True, exist_ok=True)
    command = [
        sys.executable, str(STREAM_BENCHMARK),
        "--cli", str(cli), "--model", str(talker), "--codec", str(codec),
        "--ref-wav", str(reference_wav), "--text", text, "--seed", str(args.seed),
        "--threads", str(args.threads), "--codec-threads", str(args.codec_threads),
        "--stream-frames", str(args.stream_frames), "--backend", args.backend,
        "--repetitions", "1", "--output-dir", str(benchmark_dir),
    ]
    if args.execution_mode == "serialized":
        command.append("--synchronous-codec")
    environment = os.environ.copy()
    if args.backend == "blas":
        environment["OPENBLAS_NUM_THREADS"] = "1"
    process = subprocess.Popen(command, cwd=PROJECT_DIR, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, env=environment)
    child_pid = wait_for_pid(cli, process, args.ready_timeout)
    stop = sampler = None
    if child_pid is not None:
        stop, sampler = begin_sampler(child_pid, "benchmark", output / "threads-benchmark.csv",
                                      args.sample_interval_ms)
    stdout, _ = process.communicate()
    if stop is not None:
        stop.set()
        sampler.join(timeout=3)
    stdout = stdout.replace(str(PROJECT_DIR), ".")
    (benchmark_dir / "metrics.txt").write_text(stdout, encoding="utf-8")
    for log_path in benchmark_dir.glob("*.log"):
        redact_paths(log_path, {str(PROJECT_DIR): ".", str(talker.parent): "<MODEL_DIR>",
                                str(reference_wav.parents[1]): "<PERSONAS_DIR>"})
    if process.returncode != 0:
        raise RuntimeError(f"streaming benchmark failed; see {benchmark_dir}")
    return stdout.strip(), child_pid


def create_thread_svg(csv_path: Path, svg_path: Path, title: str) -> None:
    if not csv_path.is_file():
        return
    groups: dict[tuple[str, str], list[tuple[float, float]]] = {}
    with csv_path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            key = (row["tid"], row["thread_name"])
            groups.setdefault(key, []).append((float(row["elapsed_seconds"]),
                                               float(row["cpu_percent"])))
    groups = {key: values for key, values in groups.items() if len(values) > 1}
    if not groups:
        return
    ranked = sorted(groups, key=lambda key: max(y for _, y in groups[key]), reverse=True)[:16]
    width, height = 720, 420
    left, right, top, bottom = 58, 190, 56, 50
    plot_w, plot_h = width - left - right, height - top - bottom
    max_x = max(x for key in ranked for x, _ in groups[key]) or 1.0
    max_y = max(100.0, max(y for key in ranked for _, y in groups[key]))
    colors = ("#2563eb", "#dc2626", "#059669", "#9333ea", "#ea580c", "#0891b2",
              "#4f46e5", "#65a30d", "#db2777", "#0f766e", "#7c3aed", "#ca8a04",
              "#0369a1", "#be123c", "#15803d", "#6d28d9")
    safe_title = html.escape(title)
    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
             '<rect width="100%" height="100%" fill="#fff"/>',
             f'<text x="{left}" y="23" font-family="sans-serif" font-size="15" font-weight="bold">{safe_title}</text>',
             f'<text x="{left}" y="42" font-family="sans-serif" font-size="12">CPU usage by thread over time</text>',
             f'<path d="M {left} {top} V {top + plot_h} H {left + plot_w}" fill="none" stroke="#333"/>',
             f'<text x="{left + plot_w / 2}" y="{height - 18}" text-anchor="middle" font-family="sans-serif" font-size="13">elapsed seconds</text>',
             f'<text x="18" y="{top + plot_h / 2}" transform="rotate(-90 18 {top + plot_h / 2})" text-anchor="middle" font-family="sans-serif" font-size="13">CPU percent (100% = one logical CPU)</text>']
    for idx in range(6):
        y = top + plot_h * idx / 5
        value = max_y * (1 - idx / 5)
        parts.append(f'<path d="M {left} {y:.1f} H {left + plot_w}" stroke="#e5e7eb"/>')
        parts.append(f'<text x="{left - 8}" y="{y + 4:.1f}" text-anchor="end" font-family="sans-serif" font-size="11">{value:.0f}</text>')
    for index, key in enumerate(ranked):
        values = groups[key]
        points = " ".join(f"{left + x / max_x * plot_w:.1f},{top + (1 - y / max_y) * plot_h:.1f}"
                          for x, y in values)
        color = colors[index % len(colors)]
        parts.append(f'<polyline points="{points}" fill="none" stroke="{color}" stroke-width="1.5"/>')
        label = html.escape(f"TID {key[0]} — {key[1]}")
        parts.append(f'<text x="{left + plot_w + 15}" y="{top + 18 * (index + 1)}" font-family="sans-serif" font-size="12" fill="{color}">{label}</text>')
    parts.append('</svg>')
    svg_path.write_text("\n".join(parts), encoding="utf-8")


def markdown_cell(value: object) -> str:
    return str(value).replace("|", "\\|").replace("\n", "<br>").strip()


def metric_table(metrics: str) -> list[tuple[str, str]]:
    parsed: dict[str, str] = {}
    for match in re.finditer(r"(?:^|\s)([a-z][a-z0-9_]*)=(.*?)(?=\s+[a-z][a-z0-9_]*=|$)", metrics):
        parsed[match.group(1)] = match.group(2).strip()
    labels = (
        ("run", "Run"), ("cap", "Stream frame cap"),
        ("first_audio_s", "First audio (s)"), ("wall_s", "Wall time (s)"),
        ("audio_s", "Audio duration (s)"), ("rtf", "Real-time factor"),
        ("cpu_s", "CPU time (s)"), ("cpu_pct", "CPU use (%)"),
        ("maxrss_kib", "Peak RSS (KiB)"), ("queue", "Queue summary"),
        ("wav", "Benchmark WAV"),
    )
    return [(label, parsed[key]) for key, label in labels if key in parsed]


def server_performance(log_path: Path) -> list[tuple[str, str, str, str]]:
    if not log_path.is_file():
        return []
    text = log_path.read_text(encoding="utf-8", errors="replace")
    ttfa = re.findall(r"\[Perf\] TTFA ([0-9.]+) ms", text)
    totals = re.findall(
        r"\[Perf\] Total ([0-9.]+) ms \(([0-9]+) frames,.*?audio ([0-9.]+) s, RTF ([0-9.]+)\)",
        text,
    )
    return [
        (ttfa[index] if index < len(ttfa) else "unavailable", audio_s, rtf, total_ms)
        for index, (total_ms, _frames, audio_s, rtf) in enumerate(totals)
    ]


def thread_summary(csv_path: Path) -> list[dict[str, object]]:
    groups: dict[tuple[str, str], list[float]] = {}
    with csv_path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            key = (row["tid"], row["thread_name"])
            groups.setdefault(key, []).append(float(row["cpu_percent"]))
    return [
        {"tid": tid, "name": name, "samples": len(values),
         "peak": max(values), "mean": sum(values) / len(values)}
        for (tid, name), values in sorted(
            groups.items(), key=lambda item: max(item[1]), reverse=True
        )[:16]
    ]


def wav_summary(path: Path, duration_override: float | None = None) -> tuple[str, str]:
    if not path.is_file():
        return "not generated", "missing"
    with wave.open(str(path), "rb") as audio:
        duration = duration_override if duration_override is not None else audio.getnframes() / audio.getframerate()
        spec = f"{audio.getframerate()} Hz, {audio.getnchannels()} ch, {audio.getsampwidth() * 8}-bit PCM"
    return f"{duration:.2f}", f"{path.stat().st_size:,} bytes; {spec}"


def write_report(args: argparse.Namespace, output: Path,
                 segments: list[tuple[str, str, str, int]],
                 metrics: str, server_pid: int | None,
                 benchmark_pid: int | None) -> None:
    metadata_path = output / "conversation/metadata.json"
    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    report = [
        "# Sura server presentation run", "",
        "## Run summary", "",
        "| Field | Value |", "| --- | --- |",
        f"| Backend | `{markdown_cell(args.backend)}` |",
        f"| Execution mode | `{markdown_cell(args.execution_mode)}` |",
        f"| Delivery mode | `{markdown_cell(args.delivery_mode)}` |",
        f"| Speakers/personas | {len({item[0] for item in segments})} |",
        f"| Dialogue lines | {len(segments)} |",
        f"| Worker settings | talker {args.threads}; codec {args.codec_threads} |",
        f"| Seed | {args.seed} |",
        f"| Thread sample interval | {args.sample_interval_ms} ms |",
        f"| Per-connection audio queue | {args.max_audio_queue_bytes:,} bytes |",
        f"| Server PID / benchmark PID | {server_pid} / {benchmark_pid} |", "",
        "## Dialogue", "",
        ("The saved conversation is the two-person bus-stop dialogue from the earlier demo."
         if len({item[0] for item in segments}) > 1
         else "The saved run contains one speaker and one dialogue line."), "",
        "| Line | Speaker | Profile | Pause after line | Spoken text |",
        "| ---: | --- | --- | ---: | --- |",
    ]
    for index, (persona, emotion, text, pause_ms) in enumerate(segments, start=1):
        report.append(f"| {index} | {markdown_cell(persona)} | {markdown_cell(emotion)} | {pause_ms} ms | {markdown_cell(text)} |")

    report.extend(("", "## Audio files", "",
                   "| Artifact | Duration | File size and format |", "| --- | ---: | --- |"))
    duration, detail = wav_summary(output / "conversation/combined.wav")
    report.append(f"| [Combined conversation](conversation/combined.wav) | {duration} s | {detail} |")
    for index, (persona, emotion, _, _) in enumerate(segments, start=1):
        wav_path = output / "conversation" / f"segment-{index:02d}-{persona}-{emotion}.wav"
        duration, detail = wav_summary(wav_path)
        report.append(f"| [Line {index}: {markdown_cell(persona)} / {markdown_cell(emotion)}]({wav_path.relative_to(output)}) | {duration} s | {detail} |")
    benchmark_values = dict(metric_table(metrics))
    benchmark_duration = benchmark_values.get("Audio duration (s)")
    duration, detail = wav_summary(
        output / "benchmark/stream-4-run-1.wav",
        float(benchmark_duration) if benchmark_duration else None,
    )
    report.append(f"| [Single-line C++ benchmark sample](benchmark/stream-4-run-1.wav) | {duration} s | {detail} |")

    report.extend(("", "## Streaming benchmark", "",
                   "This standalone `qwen-tts` measurement uses the first line and its matching reference profile. It measures one utterance; it does not model the multi-speaker switches or pauses in a longer conversation. Serialized mode runs this benchmark with `--synchronous-codec`.", "",
                   "| Metric | Value |", "| --- | ---: |"))
    report.extend(f"| {markdown_cell(key)} | {markdown_cell(value)} |" for key, value in metric_table(metrics))

    server_rows = server_performance(output / "conversation/server.log")
    if server_rows:
        report.extend(("", "## Server synthesis by dialogue line", "",
                       "These native server timings are reported per flushed dialogue line.", "",
                       "| Line | TTFA to first frame codes (ms) | Audio (s) | RTF | Total synthesis (ms) |",
                       "| ---: | ---: | ---: | ---: | ---: |"))
        for index, (first_audio, audio_s, rtf, total_ms) in enumerate(server_rows, start=1):
            report.append(f"| {index} | {first_audio} | {audio_s} | {rtf} | {total_ms} |")

    report.extend(("", "## Sampled server threads", "",
                   "Linux thread names, TIDs and CPU percentages are sampled from `/proc`. CPU percentages use 100% for one fully occupied logical CPU. The rows below show the 16 sampled threads with the highest observed per-sample CPU use.", "",
                   "| TID | Thread name | Samples | Mean CPU (%) | Peak CPU (%) |",
                   "| ---: | --- | ---: | ---: | ---: |"))
    for item in thread_summary(output / "threads-server.csv"):
        report.append(f"| {item['tid']} | {markdown_cell(item['name'])} | {item['samples']} | {item['mean']:.1f} | {item['peak']:.1f} |")
    report.extend(("", "Thread samples: [server CSV](threads-server.csv), [benchmark CSV](threads-benchmark.csv).", "",
                   "## Speaker/thread observation", "",
                   "The developer reported by eye that dialogue with one speaker appeared to show one talker and one codec thread, and two speakers appeared to show two of each. This is an informal visual observation, not a verified one-thread-per-speaker guarantee. These samples identify OS thread names and CPU use, but do not assign a thread to a speaker; that relationship needs a controlled one-speaker versus two-speaker comparison.", ""))
    if (output / "threads-server.svg").is_file():
        report.extend(("## Server thread activity", "", "![CPU activity by thread: CPU server](threads-server.svg)", ""))
    if (output / "threads-benchmark.svg").is_file():
        report.extend(("## Benchmark thread activity", "", "![CPU activity by thread: standalone benchmark](threads-benchmark.svg)", ""))
    (output / "presentation.md").write_text("\n".join(report), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    text_group = parser.add_mutually_exclusive_group()
    text_group.add_argument("--text")
    text_group.add_argument("--text-file", type=Path)
    parser.add_argument("--preset", choices=("bus-stop",),
                        help="use the existing two-speaker bus-stop dialogue")
    parser.add_argument("--server-binary", type=Path, required=True)
    parser.add_argument("--models-dir", type=Path, default=PROJECT_DIR / "models")
    parser.add_argument("--talker", type=Path)
    parser.add_argument("--codec", type=Path)
    parser.add_argument("--personas-dir", type=Path, default=PROJECT_DIR / "personas")
    parser.add_argument("--cache-dir", type=Path, default=PROJECT_DIR / "cache/conditioning")
    parser.add_argument("--persona", default="sura")
    parser.add_argument("--emotion", default="neutral")
    parser.add_argument("--backend", choices=("cpu", "blas"), required=True)
    parser.add_argument("--execution-mode", choices=("overlap", "serialized"),
                        default="overlap")
    parser.add_argument("--delivery-mode", choices=("realtime", "dialogue"), default="dialogue")
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--codec-threads", type=int, default=3)
    parser.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--seed", type=int, default=11)
    parser.add_argument("--sample-interval-ms", type=int, default=1000,
                        help="thread sampling interval, e.g. 500 or 1000 ms")
    parser.add_argument("--max-audio-queue-bytes", type=int, default=1_048_576,
                        help="per-connection audio queue bound (65536..67108864 bytes)")
    parser.add_argument("--reference-conditioning", choices=("speaker-only", "icl"),
                        default="speaker-only")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--ready-timeout", type=float, default=300)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    if args.preset and (args.text is not None or args.text_file is not None):
        parser.error("--preset cannot be combined with --text or --text-file")
    if not args.preset and args.text is None and args.text_file is None:
        parser.error("provide --preset bus-stop, --text, or --text-file")
    if args.threads < 1 or args.codec_threads < 1:
        parser.error("--threads and --codec-threads must be positive")
    if args.sample_interval_ms < 100:
        parser.error("--sample-interval-ms must be at least 100")
    if not 65_536 <= args.max_audio_queue_bytes <= 67_108_864:
        parser.error("--max-audio-queue-bytes must be between 65536 and 67108864")
    if not (-1 <= args.seed <= 9_223_372_036_854_775_807):
        parser.error("--seed must be -1 or between 0 and 9223372036854775807")

    if args.preset == "bus-stop":
        segments = list(BUS_STOP_DIALOGUE)
    else:
        text = args.text if args.text is not None else args.text_file.expanduser().read_text(encoding="utf-8").strip()
        if not text.strip():
            parser.error("text must not be empty")
        segments = [(args.persona, args.emotion, text, 0)]
    benchmark_persona, benchmark_emotion, benchmark_text, _ = segments[0]
    server_binary = args.server_binary.expanduser().resolve()
    models_dir = args.models_dir.expanduser().resolve()
    personas_dir = args.personas_dir.expanduser().resolve()
    talker = (args.talker or models_dir / DEFAULT_TALKER).expanduser().resolve()
    codec = (args.codec or models_dir / DEFAULT_CODEC).expanduser().resolve()
    cli = server_binary.with_name("qwen-tts")
    reference_wav = personas_dir / benchmark_persona / f"{benchmark_emotion}.wav"
    output = args.output_dir.expanduser().resolve()
    output.mkdir(parents=True, exist_ok=True)

    try:
        server_pid, _ = run_profile(args, segments, output, server_binary, personas_dir)
        metrics, benchmark_pid = run_benchmark(args, benchmark_text, output, cli, talker, codec, reference_wav)
        backend_label = "OpenBLAS" if args.backend == "blas" else "CPU"
        worker_label = f"{args.threads}+{args.codec_threads}"
        create_thread_svg(output / "threads-server.csv", output / "threads-server.svg",
                          f"{backend_label} {worker_label} {args.execution_mode} — server")
        create_thread_svg(output / "threads-benchmark.csv", output / "threads-benchmark.svg",
                          f"{backend_label} {worker_label} {args.execution_mode} — streaming benchmark")
        write_report(args, output, segments, metrics, server_pid, benchmark_pid)
        print(f"Presentation outputs: {output}")
        print(f"Server PID: {server_pid}; benchmark PID: {benchmark_pid}")
        print(f"Thread sample interval: {args.sample_interval_ms} ms")
        return 0
    except (OSError, RuntimeError, subprocess.SubprocessError, ValueError, wave.Error) as error:
        print(f"presentation run failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
