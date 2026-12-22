#!/usr/bin/env python3
"""Run a configurable client-side multi-profile WebSocket synthesis check.

Each --segment is TEXT paired with an emotion ID. The first selects the turn's
initial profile; later segments cause an ordered profile switch before their
text is submitted. The script writes combined and per-profile PCM16 WAV files.
It uses only Python's standard library.
"""

from __future__ import annotations

import argparse
import base64
import datetime as dt
import hashlib
import json
import os
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request
import wave
from pathlib import Path


def parse_segment(value: str) -> tuple[str, str]:
    emotion, sep, text = value.partition("=")
    emotion, text = emotion.strip(), text.strip()
    if not sep or not emotion or not text:
        raise argparse.ArgumentTypeError("segment must be EMOTION=TEXT")
    return emotion, text


def parse_voice_segment(value: str) -> tuple[str, str, str]:
    voice, sep, text = value.partition("=")
    persona, slash, emotion = voice.partition("/")
    persona, emotion, text = persona.strip(), emotion.strip(), text.strip()
    if not sep or not slash or not persona or not emotion or not text:
        raise argparse.ArgumentTypeError("voice segment must be PERSONA/EMOTION=TEXT")
    return persona, emotion, text


def http_json(url: str, timeout: float = 3.0) -> dict:
    with urllib.request.urlopen(url, timeout=timeout) as response:
        return json.loads(response.read())


def exact(sock: socket.socket, size: int) -> bytes:
    result = bytearray()
    while len(result) < size:
        part = sock.recv(size - len(result))
        if not part:
            raise EOFError("server closed the WebSocket")
        result.extend(part)
    return bytes(result)


def recv_frame(sock: socket.socket) -> tuple[bool, int, bytes]:
    first, second = exact(sock, 2)
    final = bool(first & 0x80)
    opcode, size = first & 0x0F, second & 0x7F
    if size == 126:
        size = struct.unpack("!H", exact(sock, 2))[0]
    elif size == 127:
        size = struct.unpack("!Q", exact(sock, 8))[0]
    if second & 0x80:
        mask = exact(sock, 4)
        payload = exact(sock, size)
        payload = bytes(byte ^ mask[index & 3] for index, byte in enumerate(payload))
    else:
        payload = exact(sock, size)
    return final, opcode, payload


def send_frame(sock: socket.socket, opcode: int, payload: bytes) -> None:
    mask = os.urandom(4)
    size = len(payload)
    header = bytearray([0x80 | opcode])
    if size < 126:
        header.append(0x80 | size)
    elif size <= 0xFFFF:
        header.append(0x80 | 126)
        header.extend(struct.pack("!H", size))
    else:
        header.append(0x80 | 127)
        header.extend(struct.pack("!Q", size))
    sock.sendall(header + mask + bytes(byte ^ mask[i & 3] for i, byte in enumerate(payload)))


class ProfileClient:
    def __init__(self, host: str, port: int, turn_id: str, on_audio=None, on_event=None):
        self.turn_id = turn_id
        self.on_audio = on_audio
        self.on_event = on_event
        self.sock = socket.create_connection((host, port), timeout=15)
        self.sock.settimeout(180)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        request = (
            f"GET /v1/tts HTTP/1.1\r\nHost: {host}:{port}\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Protocol: sura.tts.v1\r\n\r\n"
        )
        self.sock.sendall(request.encode("ascii"))
        headers = bytearray()
        while b"\r\n\r\n" not in headers:
            headers.extend(exact(self.sock, 1))
        if b" 101 " not in headers:
            raise RuntimeError("WebSocket upgrade failed: " + headers.decode(errors="replace"))
        self.frames: list[tuple[int, bytes]] = []
        self.segment_ready_events: list[dict] = []

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def send_json(self, message: dict) -> None:
        send_frame(self.sock, 1, json.dumps(message, separators=(",", ":")).encode("utf-8"))

    def receive_until(self, predicate) -> dict:
        while True:
            final, opcode, payload = recv_frame(self.sock)
            if opcode == 9:
                send_frame(self.sock, 10, payload)
                continue
            if opcode == 8:
                raise EOFError("server closed the WebSocket")
            if opcode in (1, 2) and not final:
                message = bytearray(payload)
                while True:
                    continuation_final, continuation_opcode, part = recv_frame(self.sock)
                    if continuation_opcode == 9:
                        send_frame(self.sock, 10, part)
                        continue
                    if continuation_opcode != 0:
                        raise RuntimeError("invalid fragmented WebSocket message")
                    message.extend(part)
                    if continuation_final:
                        break
                payload = bytes(message)
            if opcode == 2:
                if len(payload) < 11 or payload[:5] != b"SURA\x01":
                    raise RuntimeError("invalid SURA audio frame")
                id_size = struct.unpack("!H", payload[5:7])[0]
                sequence = struct.unpack("!I", payload[7:11])[0]
                turn_id = payload[11 : 11 + id_size].decode("utf-8")
                if turn_id != self.turn_id:
                    raise RuntimeError(f"audio belongs to unexpected turn {turn_id!r}")
                pcm = payload[11 + id_size :]
                if len(pcm) % 2:
                    raise RuntimeError(
                        f"PCM16 payload has an odd byte count ({len(pcm)} bytes; "
                        f"frame={len(payload)} bytes, turn_id_bytes={id_size})"
                    )
                self.frames.append((sequence, pcm))
                if self.on_audio is not None:
                    self.on_audio(pcm)
                continue
            if opcode != 1:
                continue
            event = json.loads(payload)
            if event.get("type") == "segment_ready":
                expected_first = self.frames[-1][0] + 1 if self.frames else 0
                if event.get("first_audio_sequence") != expected_first:
                    raise RuntimeError(f"segment_ready was not received before its audio range: "
                                       f"event={event!r}, expected_first={expected_first}")
                if not isinstance(event.get("text"), str):
                    raise RuntimeError("segment_ready did not include flushed text")
                self.segment_ready_events.append(event)
            if self.on_event is not None:
                self.on_event(event)
            if event.get("type") == "error":
                raise RuntimeError(f"server error {event.get('code')}: {event.get('message')}")
            if predicate(event):
                return event


def start_server(args: argparse.Namespace, output_dir: Path):
    if not args.start_server:
        return None, None
    if not args.server_binary:
        raise ValueError("--server-binary is required with --start-server")
    binary = Path(args.server_binary).expanduser().resolve()
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise ValueError(f"server binary is not executable: {binary}")
    command = [
        str(binary), "--host", args.host, "--port", str(args.port),
        "--backend", args.backend, "--personas-dir", str(Path(args.personas_dir).resolve()),
        "--execution-mode", args.execution_mode or "overlap",
        "--reference-conditioning", args.reference_conditioning,
        "--max-audio-queue-bytes", str(args.max_audio_queue_bytes),
        "--cache-dir", str(Path(args.cache_dir).resolve()),
        "--persona-id", args.persona, "--threads", str(args.threads),
        "--codec-threads", str(args.codec_threads), "--stream-frames", str(args.stream_frames),
    ]
    if args.models_dir:
        command.extend(["--models-dir", str(Path(args.models_dir).resolve())])
    log = (output_dir / "server.log").open("wb")
    process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT)
    return process, log


def wait_ready(process, host: str, port: int, timeout: float) -> None:
    deadline = time.monotonic() + timeout
    url = f"http://{host}:{port}/health/ready"
    while time.monotonic() < deadline:
        if process is not None and process.poll() is not None:
            raise RuntimeError(f"server exited with status {process.returncode}; inspect output server.log")
        try:
            state = http_json(url, timeout=2)
            if state.get("status") == "ready":
                return
        except (OSError, urllib.error.URLError, json.JSONDecodeError):
            pass
        time.sleep(0.5)
    raise TimeoutError(f"server did not become ready at {url}")


def write_wav(path: Path, pcm: bytes) -> None:
    with wave.open(str(path), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(24000)
        output.writeframes(pcm)


def run_client(args: argparse.Namespace, output_dir: Path, server_process=None) -> dict:
    segments = ([(args.persona, emotion, text) for emotion, text in args.segment]
                if args.segment else args.voice_segment)
    wait_ready(server_process, args.host, args.port, args.ready_timeout)
    base = f"http://{args.host}:{args.port}"
    info = http_json(base + "/v1/info")
    catalog = http_json(base + "/v1/catalog")
    actual_backend = info.get("runtime", {}).get("backend")
    actual_execution_mode = info.get("runtime", {}).get("execution_mode")
    actual_conditioning = info.get("runtime", {}).get("reference_conditioning")
    if args.backend and actual_backend != args.backend:
        raise RuntimeError(f"requested backend {args.backend!r}, server reports {actual_backend!r}")
    if args.execution_mode and actual_execution_mode != args.execution_mode:
        raise RuntimeError(
            f"requested execution mode {args.execution_mode!r}, "
            f"server reports {actual_execution_mode!r}"
        )
    if actual_conditioning != args.reference_conditioning.replace("-", "_"):
        raise RuntimeError(
            f"requested reference conditioning {args.reference_conditioning!r}, "
            f"server reports {actual_conditioning!r}; use a current server binary"
        )
    if not catalog.get("ready"):
        raise RuntimeError("server catalog is not ready")
    available = {
        persona["persona_id"]: set(persona.get("emotion_ids", []))
        for persona in catalog.get("personas", [])
    }
    for persona, emotion, _ in segments:
        if persona not in available:
            raise ValueError(f"persona {persona!r} is absent from /v1/catalog")
        if emotion not in available[persona]:
            raise ValueError(f"profile {persona}/{emotion} is absent from /v1/catalog")

    transcript_availability = {}
    manifest_paths = {}
    manifests = {}
    for persona, emotion, _ in segments:
        profile_key = f"{persona}/{emotion}"
        local_persona_dir = Path(args.personas_dir) / persona
        manifest_path = local_persona_dir / "reference_texts.json"
        manifest_paths[persona] = manifest_path
        if manifest_path.is_file() and persona not in manifests:
            manifests[persona] = json.loads(manifest_path.read_text(encoding="utf-8"))
        reference_texts = manifests.get(persona, {})
        sibling_text = local_persona_dir / f"{emotion}.txt"
        transcript_availability[profile_key] = bool(
            reference_texts.get(emotion) or sibling_text.is_file()
        )
    missing = sorted(profile for profile, has_text in transcript_availability.items() if not has_text)
    if missing and args.require_reference_texts:
        raise ValueError(f"missing reference transcripts for selected profiles: {missing}")

    if len(args.silence_after_ms) == 1:
        silence_durations = args.silence_after_ms * len(segments)
    elif not args.silence_after_ms:
        silence_durations = [0] * len(segments)
    elif len(args.silence_after_ms) == len(segments):
        silence_durations = args.silence_after_ms
    else:
        raise ValueError("pass --silence-after-ms once or once per --segment")
    if any(duration < 0 or duration > 60_000 for duration in silence_durations):
        raise ValueError("silence duration must be between 0 and 60000 ms")
    turn_id = args.turn_id or f"profile-test-{dt.datetime.now().strftime('%Y%m%d-%H%M%S')}"
    client = ProfileClient(args.host, args.port, turn_id)
    switch_events = []
    silence_events = []
    boundaries = [0]
    try:
        client.receive_until(lambda event: event.get("type") == "ready")
        initial_persona, initial_emotion, _ = segments[0]
        start = {"type": "start", "turn_id": turn_id,
                 "persona_id": initial_persona, "emotion_id": initial_emotion,
                 "delivery_mode": args.delivery_mode}
        if args.seed is not None:
            start["seed"] = args.seed
        client.send_json(start)
        accepted = client.receive_until(lambda event: event.get("type") == "turn_accepted")
        if accepted.get("delivery_mode") != args.delivery_mode:
            raise RuntimeError(f"server accepted delivery mode {accepted.get('delivery_mode')!r}, "
                               f"expected {args.delivery_mode!r}")
        for index, (persona, emotion, text) in enumerate(segments):
            if index:
                client.send_json({"type": "profile", "turn_id": turn_id,
                                  "persona_id": persona, "emotion_id": emotion})
                event = client.receive_until(
                    lambda item: item.get("type") == "profile_changed"
                    and item.get("turn_id") == turn_id and item.get("emotion_id") == emotion
                    and item.get("persona_id") == persona
                )
                boundary = event.get("next_audio_sequence")
                expected_boundary = client.frames[-1][0] + 1 if client.frames else 0
                if boundary != expected_boundary:
                    raise RuntimeError(
                        f"profile event boundary {boundary} does not match next frame {expected_boundary}"
                    )
                boundaries.append(boundary)
                switch_events.append(event)
            client.send_json({"type": "text", "turn_id": turn_id, "text": text})
            duration_ms = silence_durations[index]
            if duration_ms:
                client.send_json({"type": "silence", "turn_id": turn_id,
                                  "duration_ms": duration_ms})
                event = client.receive_until(
                    lambda item: item.get("type") == "silence_inserted"
                    and item.get("turn_id") == turn_id
                    and item.get("duration_ms") == duration_ms
                )
                start = event.get("first_audio_sequence")
                end = event.get("next_audio_sequence")
                if not isinstance(start, int) or not isinstance(end, int) or end < start:
                    raise RuntimeError(f"invalid silence sequence range {start}:{end}")
                silence_pcm = b"".join(
                    data for sequence, data in client.frames if start <= sequence < end
                )
                expected_bytes = duration_ms * 24 * 2
                if len(silence_pcm) != expected_bytes or any(silence_pcm):
                    raise RuntimeError(
                        f"silence payload must contain {expected_bytes} zero PCM bytes; "
                        f"received {len(silence_pcm)} bytes"
                    )
                silence_events.append(event)
        client.send_json({"type": "end", "turn_id": turn_id})
        completion = client.receive_until(
            lambda event: event.get("type") == "turn_complete" and event.get("turn_id") == turn_id
        )
    finally:
        client.close()

    client.frames.sort(key=lambda item: item[0])
    sequences = [sequence for sequence, _ in client.frames]
    if not sequences or sequences != list(range(len(sequences))):
        raise RuntimeError(f"audio frames are empty or non-contiguous: {sequences}")
    boundaries.append(len(sequences))
    if args.delivery_mode == "dialogue":
        for index, event in enumerate(client.segment_ready_events):
            first = event.get("first_audio_sequence")
            following = event.get("next_audio_sequence")
            if (event.get("segment_index") != index or not isinstance(first, int) or
                    not isinstance(following, int) or first < 0 or following <= first or
                    following > len(sequences)):
                raise RuntimeError(f"segment_ready boundary mismatch at segment {index}: {event}")
        if not client.segment_ready_events:
            raise RuntimeError("dialogue mode completed without a segment_ready event")
    elif client.segment_ready_events:
        raise RuntimeError("realtime mode unexpectedly emitted dialogue segment_ready events")
    segment_results = []
    combined_pcm = b"".join(pcm for _, pcm in client.frames)
    write_wav(output_dir / "combined.wav", combined_pcm)
    for index, (persona, emotion, text) in enumerate(segments):
        start, end = boundaries[index], boundaries[index + 1]
        pcm = b"".join(data for sequence, data in client.frames if start <= sequence < end)
        if not pcm:
            raise RuntimeError(f"no audio frames were generated for segment {index + 1} ({persona}/{emotion})")
        filename = f"segment-{index + 1:02d}-{persona}-{emotion}.wav"
        write_wav(output_dir / filename, pcm)
        segment_results.append({
            "index": index + 1,
            "persona_id": persona,
            "emotion_id": emotion,
            "text_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest(),
            "first_sequence": start,
            "next_boundary": end,
            "audio_seconds": len(pcm) / 48000,
            "reference_text_available": transcript_availability.get(f"{persona}/{emotion}"),
            "wav": filename,
        })
    silence_results = []
    for index, event in enumerate(silence_events):
        start, end = event["first_audio_sequence"], event["next_audio_sequence"]
        pcm = b"".join(data for sequence, data in client.frames if start <= sequence < end)
        filename = f"silence-{index + 1:02d}.wav"
        write_wav(output_dir / filename, pcm)
        silence_results.append({
            "duration_ms": event["duration_ms"],
            "first_sequence": start,
            "next_boundary": end,
            "wav": filename,
        })
    result = {
        "turn_id": turn_id,
        "delivery_mode": args.delivery_mode,
        "persona_ids": list(dict.fromkeys(persona for persona, _, _ in segments)),
        "backend": actual_backend,
        "execution_mode": actual_execution_mode,
        "seed": accepted.get("seed"),
        "reference_conditioning": actual_conditioning,
        "audio": info.get("audio"),
        "profile_changed_events": switch_events,
        "segment_ready_events": client.segment_ready_events,
        "silence_inserted_events": silence_events,
        "sequence_count": len(sequences),
        "sequence_contiguous": True,
        "audio_seconds": len(combined_pcm) / 48000,
        "turn_complete": completion,
        "segments": segment_results,
        "silence_segments": silence_results,
        "local_reference_text_check": {
            "manifests": {persona: path.name if path.is_file() else None
                           for persona, path in manifest_paths.items()},
            "required": args.require_reference_texts,
            "profiles": transcript_availability,
        },
        "combined_wav": "combined.wav",
    }
    (output_dir / "metadata.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--persona", default="sura",
                        help="persona used by --segment; default: sura")
    segment_group = parser.add_mutually_exclusive_group(required=True)
    segment_group.add_argument("--segment", action="append", type=parse_segment,
                               metavar="EMOTION=TEXT",
                               help="repeat profile changes within --persona")
    segment_group.add_argument("--voice-segment", action="append", type=parse_voice_segment,
                               metavar="PERSONA/EMOTION=TEXT",
                               help="repeat to switch both persona and emotion per segment")
    parser.add_argument("--silence-after-ms", action="append", type=int, default=[],
                        help="insert this many silence milliseconds after each segment; "
                             "repeat once or once per segment")
    parser.add_argument("--backend", choices=("cpu", "blas"), default=None,
                        help="expected server backend; with --start-server, selects it")
    parser.add_argument("--execution-mode", choices=("overlap", "serialized"), default=None,
                        help="expected executor mode; with --start-server, selects it")
    parser.add_argument("--reference-conditioning", choices=("speaker-only", "icl"),
                        default="speaker-only",
                        help="required server conditioning mode; with --start-server, selects it")
    parser.add_argument("--delivery-mode", choices=("dialogue", "realtime"), default="dialogue",
                        help="dialogue waits for each flushed segment; realtime streams native chunks")
    parser.add_argument("--max-audio-queue-bytes", type=int, default=1_048_576,
                        help="per-connection audio queue bound used when --start-server")
    parser.add_argument("--seed", type=int, default=None,
                        help="optional turn seed (-1 for random; otherwise 0..9223372036854775807)")
    parser.add_argument("--output-dir", type=Path, default=None)
    parser.add_argument("--turn-id", default=None)
    parser.add_argument("--ready-timeout", type=float, default=300)
    parser.add_argument("--require-reference-texts", action="store_true",
                        help="require a local manifest or sibling .txt for every selected profile")
    parser.add_argument("--start-server", action="store_true",
                        help="launch a local sura-server and stop it after the client run")
    parser.add_argument("--server-binary", default=None)
    parser.add_argument("--models-dir", default="models")
    parser.add_argument("--personas-dir", default="personas")
    parser.add_argument("--cache-dir", default="cache/conditioning")
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--codec-threads", type=int, default=3)
    parser.add_argument("--stream-frames", type=int, choices=(1, 2, 4, 8), default=4)
    args = parser.parse_args()
    if args.seed is not None and not (-1 <= args.seed <= 9_223_372_036_854_775_807):
        parser.error("--seed must be -1 or between 0 and 9223372036854775807")
    if not 65_536 <= args.max_audio_queue_bytes <= 67_108_864:
        parser.error("--max-audio-queue-bytes must be between 65536 and 67108864")
    if args.backend is None:
        args.backend = "cpu"
    output_dir = args.output_dir or Path("outputs/profile-switching") / dt.datetime.now().strftime("%Y%m%d-%H%M%S")
    output_dir.mkdir(parents=True, exist_ok=True)
    process = log = None
    try:
        process, log = start_server(args, output_dir)
        result = run_client(args, output_dir, process)
        print(json.dumps(result, indent=2))
        print(f"\nWAVs and metadata: {output_dir.resolve()}")
        return 0
    except Exception as error:
        print(f"profile-switch test failed: {error}", file=sys.stderr)
        if log:
            log.flush()
            try:
                tail = log.name
                print(f"server log: {tail}", file=sys.stderr)
            except AttributeError:
                pass
        return 1
    finally:
        if process is not None:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if log is not None:
            log.close()


if __name__ == "__main__":
    raise SystemExit(main())
