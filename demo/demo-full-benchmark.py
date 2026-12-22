#!/usr/bin/env python3
"""Build portable Markdown and interactive reports from demo/output runs.

The report and its assets are written under demo/ so the generated WAVs,
thread charts, and CSV evidence remain available when local demo/output is
ignored by Git. The script uses only the Python standard library.
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import html
import json
import math
import os
import platform
import re
import shutil
import sys
import wave
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path


DEMO_DIR = Path(__file__).resolve().parent
PROJECT_DIR = DEMO_DIR.parent
DEFAULT_INPUT = DEMO_DIR / "output"
DEFAULT_REPORT = DEMO_DIR / "full-benchmark.md"
DEFAULT_HTML_REPORT = DEMO_DIR / "full-benchmark.html"
DEFAULT_ASSETS = DEMO_DIR / "full-benchmark-assets"
REPOSITORY = "https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo"


def markdown_cell(value: object) -> str:
    return str(value).replace("|", "\\|").replace("\n", " ").strip()


def table_rows(document: str, heading: str) -> list[list[str]]:
    match = re.search(rf"^## {re.escape(heading)}\s*$([\s\S]*?)(?=^## |\Z)", document, re.M)
    if not match:
        return []
    rows = []
    for line in match.group(1).splitlines():
        line = line.strip()
        if not line.startswith("|") or re.match(r"\|\s*:?-{2,}", line):
            continue
        rows.append([item.strip() for item in line.strip("|").split("|")])
    return rows[1:]


def key_values(document: str, heading: str) -> dict[str, str]:
    return {row[0]: row[1] for row in table_rows(document, heading) if len(row) > 1}


def parse_metrics(path: Path) -> dict[str, str]:
    if not path.is_file():
        return {}
    return dict(re.findall(r"([a-z_]+)=([^\s]+)", path.read_text(encoding="utf-8")))


@dataclass
class Run:
    path: Path
    slug: str
    backend: str
    mode: str
    delivery: str
    speakers: int
    lines: int
    talker: str
    codec: str
    seed: str
    sample_ms: str
    queue: str
    segments: list[dict]
    server_rows: list[list[str]]
    benchmark: dict[str, str]
    duration: float
    channels: int
    sample_rate: int
    size: int
    thread_stats: dict[str, dict]

    @property
    def backend_name(self) -> str:
        return "OpenBLAS" if self.backend == "blas" else self.backend.upper()

    @property
    def workers(self) -> str:
        return f"{self.talker}+{self.codec}"

    @property
    def title(self) -> str:
        kind = "bus-stop conversation" if self.lines > 1 else "one-speaker sample"
        return f"{self.backend_name} {self.workers} {self.mode} · {kind}"

    def server_values(self, column: int) -> list[float]:
        values = []
        for row in self.server_rows:
            if len(row) > column:
                try:
                    values.append(float(row[column]))
                except ValueError:
                    pass
        return values

    def mean_server_rtf(self) -> float | None:
        vals = self.server_values(3)
        return sum(vals) / len(vals) if vals else None

    def mean_ttfa_ms(self) -> float | None:
        vals = self.server_values(1)
        return sum(vals) / len(vals) if vals else None


def load_thread_data(csv_path: Path) -> tuple[list[dict], dict]:
    if not csv_path.is_file():
        return [], {"tids": 0, "mean_total": 0.0, "peak_total": 0.0, "samples": 0}
    groups: dict[tuple[str, str], list[tuple[float, float]]] = defaultdict(list)
    by_time: dict[float, float] = defaultdict(float)
    with csv_path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            try:
                elapsed = float(row["elapsed_seconds"])
                cpu = float(row["cpu_percent"])
                key = (row["tid"], row["thread_name"])
            except (KeyError, ValueError):
                continue
            groups[key].append((elapsed, cpu))
            by_time[elapsed] += cpu
    usable = {key: points for key, points in groups.items() if len(points) >= 2}
    totals = list(by_time.values())
    stats = {
        "tids": len(groups),
        "mean_total": sum(totals) / len(totals) if totals else 0.0,
        "peak_total": max(totals, default=0.0),
        "samples": len(totals),
    }
    ranked = sorted(usable, key=lambda key: max(v for _, v in usable[key]), reverse=True)[:12]
    series = [{"tid": tid, "name": name, "points": usable[(tid, name)]}
              for tid, name in ranked]
    return series, stats


def thread_chart(series: list[dict], title: str, destination: Path) -> None:
    width, height = 900, 450
    left, right, top, bottom = 68, 210, 58, 48
    plot_w, plot_h = width - left - right, height - top - bottom
    max_x = max((x for line in series for x, _ in line["points"]), default=1.0) or 1.0
    max_y = max(100.0, math.ceil(max((v for line in series for _, v in line["points"]), default=100) / 25) * 25)
    colors = ("#2563eb", "#dc2626", "#059669", "#9333ea", "#ea580c", "#0891b2",
              "#4f46e5", "#65a30d", "#db2777", "#0f766e", "#7c3aed", "#ca8a04")
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
           '<rect width="100%" height="100%" fill="#fff"/>',
           f'<text x="{left}" y="30" font-size="18" font-family="sans-serif" font-weight="bold">{html.escape(title)}</text>']
    for tick in range(5):
        value = max_y * tick / 4
        y = top + plot_h - plot_h * tick / 4
        out.append(f'<line x1="{left}" y1="{y:.1f}" x2="{left + plot_w}" y2="{y:.1f}" stroke="#e5e7eb"/>')
        out.append(f'<text x="{left - 10}" y="{y + 4:.1f}" text-anchor="end" font-size="11" font-family="sans-serif" fill="#444">{value:.0f}%</text>')
    out.extend((f'<line x1="{left}" y1="{top}" x2="{left}" y2="{top + plot_h}" stroke="#333"/>',
                f'<line x1="{left}" y1="{top + plot_h}" x2="{left + plot_w}" y2="{top + plot_h}" stroke="#333"/>',
                f'<text x="{left + plot_w / 2}" y="{height - 10}" text-anchor="middle" font-size="12" font-family="sans-serif">Elapsed time (seconds)</text>',
                f'<text x="18" y="{top + plot_h / 2}" transform="rotate(-90 18 {top + plot_h / 2})" text-anchor="middle" font-size="12" font-family="sans-serif">Thread CPU use (100% = one logical CPU)</text>'))
    for index, line in enumerate(series):
        color = colors[index % len(colors)]
        coords = " ".join(f"{left + x / max_x * plot_w:.1f},{top + plot_h - min(y, max_y) / max_y * plot_h:.1f}" for x, y in line["points"])
        if coords:
            out.append(f'<polyline points="{coords}" fill="none" stroke="{color}" stroke-width="1.7" stroke-linejoin="round"/>')
        legend_y = top + 16 + index * 24
        if legend_y > height - 12:
            break
        label = f"TID {line['tid']} · {line['name']}"
        out.append(f'<line x1="{left + plot_w + 14}" y1="{legend_y - 4}" x2="{left + plot_w + 34}" y2="{legend_y - 4}" stroke="{color}" stroke-width="3"/>')
        out.append(f'<text x="{left + plot_w + 41}" y="{legend_y}" font-size="11" font-family="sans-serif" fill="#222">{html.escape(label)}</text>')
    if not series:
        out.append(f'<text x="{left + 20}" y="{top + 40}" font-size="14" font-family="sans-serif">No usable thread samples found.</text>')
    out.append("</svg>")
    destination.write_text("\n".join(out), encoding="utf-8")


def bar_chart(runs: list[Run], attribute: str, title: str, unit: str, destination: Path) -> None:
    width, row_h = 900, 50
    height = 92 + row_h * len(runs)
    left, right, top = 250, 80, 58
    plot_w = width - left - right
    values = [(run, getattr(run, attribute)()) for run in runs]
    values = [(run, value) for run, value in values if value is not None]
    max_value = max((value for _, value in values), default=1.0) or 1.0
    colors = {"cpu": "#2563eb", "blas": "#dc2626"}
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
           '<rect width="100%" height="100%" fill="#fff"/>',
           f'<text x="24" y="30" font-size="18" font-family="sans-serif" font-weight="bold">{html.escape(title)}</text>']
    for index, (run, value) in enumerate(values):
        y = top + index * row_h
        label = f"{run.backend_name} {run.workers} {run.mode}"
        out.append(f'<text x="{left - 12}" y="{y + 20}" text-anchor="end" font-size="12" font-family="sans-serif">{html.escape(label)}</text>')
        bar_w = value / max_value * plot_w
        out.append(f'<rect x="{left}" y="{y + 4}" width="{bar_w:.1f}" height="24" rx="3" fill="{colors.get(run.backend, "#64748b")}"/>')
        out.append(f'<text x="{left + bar_w + 8:.1f}" y="{y + 21}" font-size="12" font-family="sans-serif">{value:.3f} {unit}</text>')
    out.append("</svg>")
    destination.write_text("\n".join(out), encoding="utf-8")


def playback_events(run: Run) -> list[dict]:
    metadata = json.loads((run.path / "conversation/metadata.json").read_text(encoding="utf-8"))
    events = []
    pauses = metadata.get("silence_inserted_events", [])
    for index, segment in enumerate(metadata.get("segments", [])):
        start_seq = int(segment.get("first_sequence", 0))
        end_seq = int(segment.get("next_boundary", start_seq))
        segment_pauses = sorted(
            (pause for pause in pauses
             if start_seq <= int(pause.get("first_audio_sequence", -1)) < end_seq),
            key=lambda pause: int(pause.get("first_audio_sequence", 0)),
        )
        pause_duration = sum(float(pause.get("duration_ms", 0)) / 1000
                             for pause in segment_pauses)
        segment_duration = float(segment.get("audio_seconds", 0))
        speech_duration = max(0.0, segment_duration - pause_duration)
        events.append({
            "seq": start_seq, "kind": "speech",
            "speaker": segment.get("persona_id", "speaker"),
            "emotion": segment.get("emotion_id", "neutral"),
            "text": "", "duration": speech_duration,
        })
        for pause in segment_pauses:
            events.append({
                "seq": int(pause.get("first_audio_sequence", 0)),
                "kind": "silence", "speaker": "Pause", "emotion": "", "text": "",
                "duration": float(pause.get("duration_ms", 0)) / 1000,
            })
    ready_by_index = {int(item.get("segment_index", index)): item
                      for index, item in enumerate(metadata.get("segment_ready_events", []))}
    for index, event in enumerate(item for item in events if item["kind"] == "speech"):
        ready = ready_by_index.get(index, {})
        event["text"] = ready.get("text", "")
    elapsed = 0.0
    for event in sorted(events, key=lambda item: item["seq"]):
        event["start"] = elapsed
        elapsed += event["duration"]
        event["end"] = elapsed
    return events


def write_interactive_html(runs: list[Run], assets_dir: Path, html_path: Path) -> None:
    sections = []
    for run in runs:
        combined_name = f"{run.slug}-conversation.wav"
        timeline = playback_events(run)
        blocks = []
        total_audio = sum(event["duration"] for event in timeline) or run.duration
        for event in timeline:
            width = event["duration"] / total_audio * 100
            label = (f"{event['speaker']} · {event['emotion']}" if event["kind"] == "speech"
                     else f"pause {event['duration']:.2f}s")
            blocks.append(
                f'<div class="audio-block {event["kind"]}" style="width:{width:.4f}%" '
                f'title="{html.escape(label)} · {event["duration"]:.2f}s" '
                f'data-start="{event["start"]:.6f}" data-end="{event["end"]:.6f}"></div>'
            )
        transcript = []
        timing_table = []
        speech_index = 0
        for event in timeline:
            if event["kind"] != "speech":
                continue
            timing = run.server_rows[speech_index] if speech_index < len(run.server_rows) else []
            ttfa = timing[1] if len(timing) > 1 else "—"
            synth = timing[4] if len(timing) > 4 else "—"
            rtf = timing[3] if len(timing) > 3 else "—"
            transcript.append(f'<li><strong>{html.escape(event["speaker"])} / {html.escape(event["emotion"])}</strong>: {html.escape(event["text"] or "")}</li>')
            timing_table.append(
                f'<tr><td>{speech_index + 1}</td><td>{html.escape(event["speaker"])}</td>'
                f'<td>{event["duration"]:.2f}s</td><td>{html.escape(ttfa)}ms</td>'
                f'<td>{html.escape(synth)}ms</td><td>{html.escape(rtf)}</td></tr>'
            )
            speech_index += 1

        chart_markup = []
        for role, label in (("server", "Dialogue mode · server"),
                            ("benchmark", "Streaming mode · qwen-tts benchmark")):
            chart_file = assets_dir / f"{run.slug}-threads-{role}.svg"
            csv_file = assets_dir / f"{run.slug}-threads-{role}.csv"
            svg = chart_file.read_text(encoding="utf-8") if chart_file.is_file() else ""
            elapsed = [float(row["elapsed_seconds"]) for row in csv.DictReader(
                csv_file.open(encoding="utf-8", newline=""))] if csv_file.is_file() else []
            max_x = max(elapsed, default=0.0) or 1.0
            marker_id = f"capture-cursor-{run.slug}-{role}"
            marker = (f'<line id="{marker_id}" x1="68" x2="68" y1="58" y2="402" '
                      'stroke="#ef4444" stroke-width="3" stroke-dasharray="7 5"/>' )
            if svg:
                svg = svg.replace("</svg>", marker + "</svg>")
            paired_clock = "dialogue" if role == "server" else "streaming"
            action = "Replay dialogue audio + capture" if role == "server" else "Replay streaming audio + capture"
            chart_markup.append(
                f'<article class="chart-card"><h4>{html.escape(label)}</h4>{svg or "<p>Chart unavailable.</p>"}'
                f'<p>Scaled capture position: <output class="capture-clock">0.00</output>s / {max_x:.2f}s captured</p>'
                f'<div class="controls"><button type="button" class="capture-play" data-clock="{paired_clock}" data-max="{max_x:.6f}" data-marker="{marker_id}">{action}</button>'
                '<button type="button" class="fullscreen-chart" aria-label="Expand this thread chart">⛶ Full screen chart</button>'
                f'<a href="full-benchmark-assets/{run.slug}-threads-{role}.csv">download thread CSV</a></div>'
                '<p class="pair-status" aria-live="polite">Audio and capture clocks are ready.</p></article>'
            )

        benchmark_audio = f"{run.slug}-streaming-benchmark.wav"
        sections.append(f'''
<section class="run-card" id="{html.escape(run.slug)}">
  <h2>{html.escape(run.title)}</h2>
  <div class="settings">{run.backend_name} · {run.mode} · talker/codec {run.workers} · seed {html.escape(run.seed)}</div>
  <div class="clock-grid">
    <article class="clock-card"><h3>Audio playback clock</h3>
      <audio class="conversation-audio" data-clock="dialogue" controls preload="metadata" src="full-benchmark-assets/{combined_name}"></audio>
      <div class="audio-clock"><output class="audio-current">0:00.00</output><span> / {run.duration:.2f}s</span></div>
      <div class="audio-timeline">{''.join(blocks)}<div class="audio-cursor"></div></div>
      <p class="active-line">Press play to follow the current speaker and pauses.</p>
      <details><summary>Dialogue text</summary><ol>{''.join(transcript)}</ol></details>
    </article>
    <article class="clock-card"><h3>Standalone streaming sample</h3>
      <audio data-clock="streaming" controls preload="metadata" src="full-benchmark-assets/{benchmark_audio}"></audio>
      <p>Separate `qwen-tts` streaming benchmark audio. Its clock is independent of the server dialogue above.</p>
    </article>
  </div>
  <h3>Recorded inference clocks and thread activity</h3>
  <p class="explain">Each replay button starts its matching audio and scales the full captured thread timeline across that audio's duration. The red cursor follows playback and reaches the end exactly with the sound. This is a visual comparison: the capture is compressed or stretched to fit, so the cursor does not claim sample-by-sample synchronization with the original generation events.</p>
  <div class="chart-grid">{''.join(chart_markup)}</div>
  <h3>Speech generation versus produced audio</h3>
  <p>For each line, compare output duration with synthesis wall time and engine TTFA to first frame codes. This TTFA is measured from that line's synthesis start and precedes completed PCM audio; it is not a point on the later playback clock.</p>
  <table><thead><tr><th>Line</th><th>Speaker</th><th>Output duration</th><th>TTFA to first frame codes</th><th>Synthesis time</th><th>RTF</th></tr></thead><tbody>{''.join(timing_table)}</tbody></table>
</section>''')
    document = f'''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Sura full benchmark · audio and thread activity</title>
<style>
:root{{color-scheme:light;--ink:#172033;--muted:#566174;--border:#d7deea;--blue:#2563eb;--pause:#94a3b8}}
*{{box-sizing:border-box}}body{{margin:0;background:#f3f6fb;color:var(--ink);font:16px/1.5 system-ui,sans-serif}}
main{{max-width:1180px;margin:auto;padding:28px 18px 64px}}h1{{font-size:2rem;margin-bottom:.25rem}}h2{{font-size:1.45rem;margin:0 0 .2rem}}h3{{font-size:1.08rem;margin:1rem 0 .45rem}}h4{{margin:.1rem 0 .5rem}}p{{margin:.4rem 0 .75rem}}.intro,.run-card,.clock-card,.chart-card{{background:white;border:1px solid var(--border);border-radius:12px;padding:18px}}
.intro{{margin:18px 0 24px}}.run-card{{margin:22px 0;box-shadow:0 3px 14px #18233a0b}}.settings,.muted{{color:var(--muted)}}.clock-grid,.chart-grid{{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,410px),1fr));gap:14px;margin-top:12px}}audio{{width:100%;margin:12px 0 5px}}.audio-clock{{font-variant-numeric:tabular-nums;font-weight:650}}.audio-timeline{{height:24px;position:relative;display:flex;margin:10px 0 8px;border-radius:6px;overflow:hidden;background:#e2e8f0}}.audio-block{{height:100%;min-width:2px;border-right:1px solid white}}.audio-block.speech{{background:#60a5fa}}.audio-block.silence{{background:var(--pause)}}.audio-block.active{{filter:brightness(.72)}}.audio-cursor{{position:absolute;top:0;bottom:0;width:3px;background:#dc2626;left:0;pointer-events:none}}.active-line{{min-height:1.5em;color:#334155}}.chart-card svg{{display:block;width:100%;height:auto;border:1px solid #e7ebf2;border-radius:7px}}.controls{{display:flex;align-items:center;gap:16px;flex-wrap:wrap}}button{{background:var(--blue);color:white;border:0;border-radius:6px;padding:8px 12px;font:inherit;cursor:pointer}}button:hover{{background:#1d4ed8}}a{{color:#1d4ed8}}table{{border-collapse:collapse;width:100%;margin:12px 0 4px;font-variant-numeric:tabular-nums}}th,td{{border-bottom:1px solid var(--border);text-align:left;padding:8px}}th{{background:#f8fafc}}.explain{{background:#eff6ff;border-left:4px solid var(--blue);padding:10px 12px}}details{{margin-top:10px}}@media(max-width:600px){{main{{padding:16px 10px}}.run-card{{padding:13px}}th,td{{padding:6px;font-size:.88rem}}}}
.chart-card:fullscreen,.chart-card.is-fullscreen{{width:100vw;height:100vh;max-width:none;overflow:auto;padding:24px;border:0;border-radius:0;background:#fff}}.chart-card:fullscreen svg,.chart-card.is-fullscreen svg{{width:100%;height:calc(100vh - 210px);min-height:300px;object-fit:contain}}.chart-card:fullscreen .controls,.chart-card.is-fullscreen .controls{{margin-top:12px}}
</style></head><body><main>
<h1>Sura audio and CPU activity</h1>
<p>Interactive companion to <a href="full-benchmark.md">the full benchmark report</a>. Choose a run, play its combined output, and inspect the exact thread samples and synthesis measurements.</p>
<div class="intro"><strong>Playback and capture use different time scales.</strong> Audio time follows the WAV, including each spoken line and inserted pause. The chart cursor maps the complete recorded thread-capture span onto the audio duration, so both end together. The capture is scaled for comparison; it is not a sample-by-sample alignment with the earlier generation run. Per-line synthesis time and server TTFA to first frame codes provide generation measurements; the standalone benchmark separately measures first PCM output.</div>
{''.join(sections)}
</main><script>
document.querySelectorAll('.run-card').forEach(card=>{{
 const audio=card.querySelector('.conversation-audio'), cursor=card.querySelector('.audio-cursor'), clock=card.querySelector('.audio-current'), active=card.querySelector('.active-line');
 const blocks=[...card.querySelectorAll('.audio-block')];
 const fmt=t=>{{const m=Math.floor(t/60),s=(t%60).toFixed(2).padStart(5,'0');return `${{m}}:${{s}}`}};
 audio.addEventListener('timeupdate',()=>{{const t=audio.currentTime||0,d=audio.duration||1;clock.textContent=fmt(t);cursor.style.left=`${{100*t/d}}%`;let chosen=null;for(const b of blocks){{const start=+b.dataset.start,end=+b.dataset.end,is=t>=start&&t<end;b.classList.toggle('active',is);if(is)chosen=b}}if(chosen)active.textContent=chosen.title}});
 card.querySelectorAll('.capture-play').forEach(button=>{{
  let raf=0,running=false;const max=+button.dataset.max,marker=card.querySelector(`#${{button.dataset.marker}}`),chart=button.closest('.chart-card'),captureClock=chart.querySelector('.capture-clock'),status=chart.querySelector('.pair-status'),left=68,width=622,initial=button.textContent;
  const pairedAudio=card.querySelector(`audio[data-clock="${{button.dataset.clock}}"]`);
  function setMarker(seconds){{const x=left+width*Math.min(1,seconds/max);marker.setAttribute('x1',x);marker.setAttribute('x2',x);captureClock.value=seconds.toFixed(2)}}
  function stop(reset){{cancelAnimationFrame(raf);running=false;pairedAudio.pause();if(reset){{pairedAudio.currentTime=0;setMarker(0);status.textContent='Replay stopped; ready to start again.'}}button.textContent=initial}}
  function finish(){{if(!running)return;setMarker(max);running=false;button.textContent=initial;status.textContent='Playback finished; the full thread capture was scaled to the audio duration.'}}
  function frame(){{raf=0;if(!running)return;if(pairedAudio.ended){{finish();return}}if(pairedAudio.paused){{status.textContent='Audio paused; scaled capture cursor is paused.';return}}const duration=pairedAudio.duration;if(!Number.isFinite(duration)||duration<=0){{raf=requestAnimationFrame(frame);return}}setMarker(max*Math.min(1,pairedAudio.currentTime/duration));status.textContent='Capture cursor is scaled to the current audio position.';raf=requestAnimationFrame(frame)}}
  pairedAudio.addEventListener('play',()=>{{if(running&&!raf)raf=requestAnimationFrame(frame)}});pairedAudio.addEventListener('ended',finish);
  button.addEventListener('click',()=>{{if(running){{stop(true);return}}card.querySelectorAll('audio').forEach(item=>{{item.pause();item.currentTime=0}});setMarker(0);running=true;button.textContent='Stop linked replay';status.textContent='Starting audio; thread capture will scale across its full duration.';pairedAudio.play().then(()=>{{if(running&&!raf)raf=requestAnimationFrame(frame)}}).catch(()=>{{stop(true);status.textContent='Audio could not start in this browser.'}})}})
 }});
 card.querySelectorAll('.fullscreen-chart').forEach(button=>{{
  const chart=button.closest('.chart-card');
  const refresh=()=>{{const expanded=document.fullscreenElement===chart||chart.classList.contains('is-fullscreen');button.textContent=expanded?'⛶ Exit full screen':'⛶ Full screen chart';button.setAttribute('aria-label',expanded?'Exit full screen chart':'Expand this thread chart')}};
  button.addEventListener('click',async()=>{{try{{if(document.fullscreenElement===chart)await document.exitFullscreen();else if(chart.requestFullscreen)await chart.requestFullscreen();else chart.classList.toggle('is-fullscreen')}}catch(_){{chart.classList.toggle('is-fullscreen')}}refresh()}});
  document.addEventListener('fullscreenchange',refresh);
  document.addEventListener('keydown',event=>{{if(event.key==='Escape'&&chart.classList.contains('is-fullscreen')){{chart.classList.remove('is-fullscreen');refresh()}}}});
 }});
}});
</script></body></html>'''
    html_path.parent.mkdir(parents=True, exist_ok=True)
    html_path.write_text(document, encoding="utf-8")


def wav_info(path: Path) -> tuple[float, int, int, int]:
    with wave.open(str(path), "rb") as wav:
        duration = wav.getnframes() / wav.getframerate()
        return duration, wav.getnchannels(), wav.getframerate(), path.stat().st_size


def host_context() -> str:
    model = platform.processor() or platform.machine()
    logical = os.cpu_count() or 0
    physical_ids: set[tuple[str, str]] = set()
    try:
        records = Path("/proc/cpuinfo").read_text(encoding="utf-8", errors="replace").split("\n\n")
        model_names = []
        for record in records:
            fields = {key.strip(): value.strip()
                      for line in record.splitlines() if ":" in line
                      for key, value in (line.split(":", 1),)}
            name = fields.get("model name", "").strip()
            if name and name not in model_names:
                model_names.append(name)
            if "physical id" in fields and "core id" in fields:
                physical_ids.add((fields["physical id"].strip(), fields["core id"].strip()))
        if model_names:
            model = model_names[0]
    except OSError:
        pass
    physical = len(physical_ids)
    topology = f"{physical} physical cores / {logical} logical CPUs" if physical else f"{logical} logical CPUs"
    return f"{model}; {topology}"


def verify_silence_wavs(run: Run) -> tuple[int, int, float]:
    metadata = json.loads((run.path / "conversation/metadata.json").read_text(encoding="utf-8"))
    silence_segments = metadata.get("silence_segments", [])
    valid = 0
    total_seconds = sum(int(item.get("duration_ms", 0)) for item in silence_segments) / 1000
    for item in silence_segments:
        path = run.path / "conversation" / item["wav"]
        expected_frames = int(item["duration_ms"]) * 24
        try:
            with wave.open(str(path), "rb") as wav:
                samples = wav.readframes(wav.getnframes())
                is_valid = (wav.getnchannels() == 1 and wav.getsampwidth() == 2 and
                            wav.getframerate() == 24000 and wav.getnframes() == expected_frames and
                            not any(samples))
            valid += int(is_valid)
        except (OSError, wave.Error):
            continue
    return valid, len(silence_segments), total_seconds


def discover_run(path: Path) -> Run | None:
    report_path = path / "presentation.md"
    metadata_path = path / "conversation/metadata.json"
    combined_path = path / "conversation/combined.wav"
    if not all(item.is_file() for item in (report_path, metadata_path, combined_path)):
        return None
    document = report_path.read_text(encoding="utf-8")
    summary = key_values(document, "Run summary")
    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    benchmark = parse_metrics(path / "benchmark/metrics.txt")
    audio_duration, channels, sample_rate, size = wav_info(combined_path)
    server_rows = table_rows(document, "Server synthesis by dialogue line")
    transcript_rows = table_rows(document, "Dialogue")
    segments = []
    for row in transcript_rows:
        if len(row) >= 5 and row[0].strip().isdigit():
            speaker = row[1].split("/", 1)[0].strip()
            emotion = row[2].strip()
            segments.append({"persona_id": speaker, "emotion_id": emotion,
                             "text": row[4].strip()})
    if not segments:
        segments = metadata.get("segments", [])
    thread_stats = {}
    for role in ("server", "benchmark"):
        series, stats = load_thread_data(path / f"threads-{role}.csv")
        thread_stats[role] = {"series": series, **stats}
    worker_match = re.search(r"talker\s+([^;]+);\s*codec\s+([^|]+)", summary.get("Worker settings", ""))
    talker, codec = worker_match.groups() if worker_match else ("?", "?")
    return Run(
        path=path, slug=path.name, backend=metadata.get("backend", "unknown"),
        mode=metadata.get("execution_mode", "unknown"), delivery=metadata.get("delivery_mode", "unknown"),
        speakers=int(summary.get("Speakers/personas", len(metadata.get("persona_ids", [])))),
        lines=int(summary.get("Dialogue lines", len(metadata.get("segments", [])))),
        talker=talker.strip(), codec=codec.strip(), seed=summary.get("Seed", "unknown"),
        sample_ms=summary.get("Thread sample interval", "unknown"), queue=summary.get("Per-connection audio queue", "unknown"),
        segments=segments, server_rows=server_rows, benchmark=benchmark,
        duration=audio_duration, channels=channels, sample_rate=sample_rate, size=size,
        thread_stats=thread_stats,
    )


def fmt(value: float | None, digits: int = 3) -> str:
    return "—" if value is None else f"{value:.{digits}f}"


def write_report(runs: list[Run], report_path: Path, assets_dir: Path) -> None:
    assets_dir.mkdir(parents=True, exist_ok=True)
    lines = [
        "# Sura server full demo and benchmark report", "",
        f"Generated from `{DEFAULT_INPUT.relative_to(PROJECT_DIR)}/` on {dt.datetime.now().astimezone().strftime('%Y-%m-%d %H:%M %Z')}.",
        f"Report-generation host: {host_context()}. Source run folders do not record the host identifier independently.",
        "This report combines the saved server presentation runs, C++ streaming benchmark metrics, audio, and sampled Linux thread activity. It does not rerun inference.", "",
        "Open the [interactive audio and thread timeline](full-benchmark.html) locally or through GitHub Pages to play each audio alongside its recorded thread capture, follow silence intervals, and compare the independent clocks. GitHub's repository source view does not run this HTML's JavaScript.", "",
        "## Compare the runs", "",
        "Lower RTF and TTFA are faster. Long dialogue runs and one-line runs are separate groups: their amount of speech differs, and serialized and overlap modes are distinct configurations. Each result is a single local run, not a statistical average over repeated runs. Server TTFA is the engine's time to first frame codes; standalone first audio is measured when the first PCM bytes arrive.", "",
        "| Run | Backend / mode | Talker + codec | Lines / speakers | Audio | Mean server RTF | Mean server TTFA to first codes | Standalone RTF | Standalone first PCM | Peak RSS |",
        "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for run in runs:
        b = run.benchmark
        server_ttfa = run.mean_ttfa_ms()
        server_first = f"{server_ttfa:.1f} ms" if server_ttfa is not None else "—"
        standalone_first = f"{float(b['first_audio_s']):.3f} s" if "first_audio_s" in b else "—"
        standalone_rtf = b.get("rtf", "—")
        peak_rss = f"{int(b['maxrss_kib']):,} KiB" if "maxrss_kib" in b else "—"
        lines.append(f"| {markdown_cell(run.title)} | {run.backend_name} / {run.mode} | {run.workers} | {run.lines} / {run.speakers} | {run.duration:.2f} s | {fmt(run.mean_server_rtf())} | {server_first} | {standalone_rtf} | {standalone_first} | {peak_rss} |")

    dialogues = [run for run in runs if run.lines > 1 and run.mode == "overlap"]
    if len(dialogues) > 1:
        bar_chart(dialogues, "mean_server_rtf", "Bus-stop dialogue · mean server RTF (lower is faster)", "RTF", assets_dir / "dialogue-server-rtf.svg")
        bar_chart(dialogues, "mean_ttfa_ms", "Bus-stop dialogue · mean server TTFA to first codes", "ms", assets_dir / "dialogue-server-ttfa.svg")
        lines.extend(("", "### Bus-stop server comparison", "",
                      "These three runs use the same ten-line dialogue and seed, with different worker/backend settings. The plotted RTF is the arithmetic mean of the ten server line RTF values.", "",
                      "![Mean per-line server RTF for the bus-stop dialogue](full-benchmark-assets/dialogue-server-rtf.svg)", "",
                      "![Mean server TTFA to first frame codes for the bus-stop dialogue](full-benchmark-assets/dialogue-server-ttfa.svg)", ""))

    lines.extend(("## Listen to each generated conversation", "",
                  "The links point to the combined server output for each run. Standalone benchmark samples are also linked in each run section.", ""))
    for run in runs:
        combined_name = f"{run.slug}-conversation.wav"
        benchmark_wav = run.path / "benchmark/stream-4-run-1.wav"
        benchmark_name = f"{run.slug}-streaming-benchmark.wav"
        if (run.path / "conversation/combined.wav").is_file():
            shutil.copy2(run.path / "conversation/combined.wav", assets_dir / combined_name)
        if benchmark_wav.is_file():
            shutil.copy2(benchmark_wav, assets_dir / benchmark_name)
        lines.append(f"- **{markdown_cell(run.title)}:** [▶ Play combined output]({REPOSITORY}/full-benchmark-assets/{combined_name}) · [download](full-benchmark-assets/{combined_name})")
    lines.extend(("", "## Run details and CPU thread activity", "",
                  "CPU percentage in the charts is normalized so 100% means one fully occupied logical CPU. A process can exceed 100% when several threads run at once. Samples come from `/proc` at the interval listed for each run. Thread names and CPU use show OS activity; they do not prove which speaker a thread belongs to.", ""))

    for run in runs:
        lines.extend((f"### {markdown_cell(run.title)}", "",
                      "| Setting | Value |", "| --- | --- |",
                      f"| Delivery | {markdown_cell(run.delivery)} |",
                      f"| Speakers / dialogue lines | {run.speakers} / {run.lines} |",
                      f"| Seed | {markdown_cell(run.seed)} |",
                      f"| Thread sampling interval | {markdown_cell(run.sample_ms)} |",
                      f"| Per-connection audio queue | {markdown_cell(run.queue)} |",
                      f"| Combined audio format | {run.sample_rate} Hz, {run.channels} channel(s), {run.duration:.2f} s, {run.size:,} bytes |", ""))
        combined_name = f"{run.slug}-conversation.wav"
        benchmark_name = f"{run.slug}-streaming-benchmark.wav"
        lines.append(f"[▶ Play combined output]({REPOSITORY}/full-benchmark-assets/{combined_name}) · [download](full-benchmark-assets/{combined_name})")
        if (run.path / "benchmark/stream-4-run-1.wav").is_file():
            lines.append(f"[▶ Play standalone benchmark sample]({REPOSITORY}/full-benchmark-assets/{benchmark_name}) · [download](full-benchmark-assets/{benchmark_name})")
        lines.extend(("", "#### Dialogue text and server timings", "",
                      "| # | Speaker/profile | Text | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |",
                      "| ---: | --- | --- | ---: | ---: | ---: | ---: |"))
        for index, segment in enumerate(run.segments):
            timing = run.server_rows[index] if index < len(run.server_rows) else []
            persona = f"{segment.get('persona_id', '?')} / {segment.get('emotion_id', '?')}"
            text = segment.get("text", "").replace("|", "\\|")
            vals = timing[1:5] if len(timing) >= 5 else ["—"] * 4
            lines.append(f"| {index + 1} | {markdown_cell(persona)} | {text} | {vals[0]} | {vals[1]} | {vals[2]} | {vals[3]} |")
        b = run.benchmark
        lines.extend(("", "#### Standalone `qwen-tts` streaming measurement", "",
                      "| Metric | Value |", "| --- | ---: |",
                      f"| First audio | {b.get('first_audio_s', '—')} s |",
                      f"| Wall time | {b.get('wall_s', '—')} s |",
                      f"| Generated audio | {b.get('audio_s', '—')} s |",
                      f"| RTF | {b.get('rtf', '—')} |",
                      f"| CPU time / CPU use | {b.get('cpu_s', '—')} s / {b.get('cpu_pct', '—')}% |",
                      f"| Peak RSS | {int(b['maxrss_kib']):,} KiB |" if "maxrss_kib" in b else "| Peak RSS | — |",
                      f"| Stream frame cap | {b.get('cap', '—')} |", ""))
        for role, label in (("server", "Dialogue mode · server process"),
                            ("benchmark", "Streaming mode · qwen-tts process")):
            csv_name = f"{run.slug}-threads-{role}.csv"
            source_csv = run.path / f"threads-{role}.csv"
            chart_name = f"{run.slug}-threads-{role}.svg"
            if source_csv.is_file():
                copied_csv = assets_dir / csv_name
                shutil.copy2(source_csv, copied_csv)
                copied_csv.write_bytes(copied_csv.read_bytes().replace(b"\r\n", b"\n"))
            stats = run.thread_stats[role]
            thread_chart(stats["series"], f"{run.title} · {label}", assets_dir / chart_name)
            section_label = ("Dialogue mode · server CPU activity" if role == "server"
                             else "Streaming mode · qwen-tts benchmark CPU activity")
            lines.extend((f"#### {section_label}", "",
                          f"Sampled {stats['tids']} TIDs across {stats['samples']} time points. The highest summed sampled process activity was {stats['peak_total']:.1f}% of one logical CPU.", "",
                          f"![{run.title} {label} per-thread CPU usage](full-benchmark-assets/{chart_name})", "",
                          f"[Download raw thread samples (CSV)](full-benchmark-assets/{csv_name})", ""))
    dialogue_runs = [run for run in runs if run.lines > 1]
    if dialogue_runs:
        lines.extend(("## Dialogue pause and next-line TTFA", "",
                      "Each reported pause is an exact span of zero-valued PCM added after one line; the server does not sleep for this duration. The engine resets its timer for each synthesis call and records TTFA when the first frame codes are ready. The captured presentation client sends each next line only after receiving that pause's `silence_inserted` event, so its next-line TTFA starts after the silence packets were sent. These saved runs therefore show no overlap between next-line TTFA and emission of the preceding silence packets. The pause and TTFA values are different measurements; a longer pause does not hide or subtract TTFA.", "",
                      "The presentation client collects the stream into a WAV rather than playing it during synthesis. A realtime client with buffered playback might still be audibly playing silence while later inference runs; these captures have no playback-device timestamps to establish that overlap. The values below compare durations only; they do not measure downstream playback overlap.", "",
                      "| Run | Pause after line | Requested silence (ms) | Next-line TTFA (ms) | Silence minus TTFA (ms) |", "| --- | ---: | ---: | ---: | ---: |"))
        for run in dialogue_runs:
            metadata = json.loads((run.path / "conversation/metadata.json").read_text(encoding="utf-8"))
            pauses = sorted(metadata.get("silence_inserted_events", []),
                            key=lambda item: int(item.get("first_audio_sequence", 0)))
            for index, pause in enumerate(pauses):
                if index + 1 >= len(run.server_rows):
                    continue
                try:
                    pause_ms = int(pause["duration_ms"])
                    next_ttfa = float(run.server_rows[index + 1][1])
                except (KeyError, ValueError, IndexError):
                    continue
                lines.append(f"| {markdown_cell(run.backend_name)} {run.workers} {run.mode} | {index + 1} | {pause_ms} | {next_ttfa:.1f} | {pause_ms - next_ttfa:+.1f} |")
            valid, count, total = verify_silence_wavs(run)
            lines.extend(("", f"**Silence check — {run.backend_name} {run.workers}:** {valid}/{count} saved silence WAVs contain exactly the requested count of zero PCM16 samples at 24 kHz mono; {total:.2f} seconds of pauses are present in the combined audio timeline.", ""))
    lines.extend(("## Reading the results", "",
                  "The dialogue comparison chart covers CPU 2+2 overlap, CPU 6+6 overlap, and OpenBLAS 6+6 overlap under the same ten-line input. The serialized one-speaker samples are shown separately because they use one line and a different execution mode. Server RTF and standalone benchmark RTF are separate measurements with different timing boundaries; do not treat them as interchangeable.", "",
                  "For the bus-stop run, the user-reported thread observation is that one speaker appeared to use one talker and one codec thread, with two speakers appearing to use two of each. The samples show thread names and CPU load but cannot attribute workers to speakers. See the [documented observation](../docs/noticed-observations.md#apparent-inference-threads-per-dialogue-speaker).", "",
                  "Raw logs and individual line audio remain in local `demo/output/`. The report bundles combined audio, benchmark audio, charts, and thread CSVs under `demo/full-benchmark-assets/` so this report does not depend on ignored local output paths.", ""))
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text("\n".join(lines), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_INPUT,
                        help="folder containing presentation-run output subfolders")
    parser.add_argument("--report", type=Path, default=DEFAULT_REPORT,
                        help="generated Markdown report path")
    parser.add_argument("--html-report", type=Path, default=DEFAULT_HTML_REPORT,
                        help="generated interactive HTML companion")
    parser.add_argument("--assets-dir", type=Path, default=DEFAULT_ASSETS,
                        help="generated portable WAV, chart, and CSV assets folder")
    args = parser.parse_args()
    input_dir = args.input_dir.expanduser().resolve()
    runs = [run for folder in sorted(input_dir.iterdir()) if folder.is_dir()
            if (run := discover_run(folder)) is not None]
    if not runs:
        parser.error(f"no completed presentation runs with metadata found under {input_dir}")
    report = args.report.expanduser().resolve()
    html_report = args.html_report.expanduser().resolve()
    assets = args.assets_dir.expanduser().resolve()
    write_report(runs, report, assets)
    write_interactive_html(runs, assets, html_report)
    print(f"Runs included: {len(runs)}")
    print(f"Report: {report}")
    print(f"Interactive timeline: {html_report}")
    print(f"Portable assets: {assets}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
