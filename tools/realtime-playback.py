#!/usr/bin/env python3
"""Play live sura-server WebSocket audio through the local audio device.

Requires the optional `sounddevice` package and a working PortAudio output.
"""

from __future__ import annotations

import argparse
from collections import deque
import importlib.util
import json
import sys
import threading
import uuid
from pathlib import Path


def load_profile_client():
    source = Path(__file__).with_name("websocket-profile-switch-test.py")
    spec = importlib.util.spec_from_file_location("sura_websocket_client", source)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load WebSocket client helper: {source}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("text", nargs="?", help="single text to synthesize and play")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--persona", default="default")
    parser.add_argument("--emotion", default="neutral")
    parser.add_argument("--delivery-mode", choices=("dialogue", "realtime"),
                        default="dialogue",
                        help="dialogue buffers complete text segments; realtime streams chunks")
    parser.add_argument("--voice-segment", action="append", metavar="PERSONA/EMOTION=TEXT",
                        help="spoken dialogue line; repeat to switch voice/profile in one turn")
    parser.add_argument("--pause-between-segments-ms", type=int, default=650,
                        help="insert a real ordered silence between dialogue lines (default: 650 ms)")
    parser.add_argument("--startup-buffer-ms", type=int, default=250,
                        help="initial audio to collect before playback starts (default: 250 ms)")
    args = parser.parse_args()
    if bool(args.text) == bool(args.voice_segment):
        parser.error("provide either positional TEXT or one or more --voice-segment values")
    if not 0 <= args.pause_between_segments_ms <= 60_000:
        parser.error("--pause-between-segments-ms must be between 0 and 60000")
    if not 0 <= args.startup_buffer_ms <= 5000:
        parser.error("--startup-buffer-ms must be between 0 and 5000")
    if args.voice_segment:
        lines = []
        for value in args.voice_segment:
            head, separator, text = value.partition("=")
            persona, slash, emotion = head.partition("/")
            if not separator or not slash or not persona or not emotion or not text.strip():
                parser.error("--voice-segment must be PERSONA/EMOTION=TEXT")
            lines.append((persona, emotion, text.strip()))
    else:
        lines = [(args.persona, args.emotion, args.text)]

    try:
        import sounddevice as sd
    except ImportError:
        print("Install playback support with: python3 -m pip install sounddevice",
              file=sys.stderr)
        return 2

    # Adaptive client-side jitter buffer. Audio is 48,000 bytes/second
    # (24 kHz, mono, signed PCM16).
    bytes_per_second = 24_000 * 2
    buffer = deque()
    buffered_bytes = 0
    target_seconds = args.startup_buffer_ms / 1000
    maximum_buffer_bytes = 1024 * 1024
    buffer_condition = threading.Condition()
    finished = False
    underruns = 0
    playback_error: list[BaseException] = []

    def enqueue_audio(pcm: bytes) -> None:
        nonlocal buffered_bytes
        with buffer_condition:
            if buffered_bytes + len(pcm) > maximum_buffer_bytes:
                raise RuntimeError("playback buffer reached its 1 MiB safety limit")
            buffer.append(pcm)
            buffered_bytes += len(pcm)
            buffer_condition.notify_all()

    def play() -> None:
        nonlocal buffered_bytes, underruns
        try:
            with sd.RawOutputStream(samplerate=24000, channels=1, dtype="int16") as stream:
                started = False
                while True:
                    with buffer_condition:
                        required = max(1, int(target_seconds * bytes_per_second)) if not started else 1
                        reported_underrun = False
                        while not finished and buffered_bytes < required:
                            if started and not reported_underrun:
                                underruns += 1
                                print("playback buffer empty; resuming when the next audio arrives",
                                      file=sys.stderr, flush=True)
                                reported_underrun = True
                            buffer_condition.wait(timeout=0.25)
                            if started:
                                required = 1
                        if finished and buffered_bytes == 0:
                            break
                        if not started:
                            started = True
                            print(f"playback started with {buffered_bytes / bytes_per_second:.2f}s buffered",
                                  file=sys.stderr, flush=True)
                        pcm = buffer.popleft()
                        buffered_bytes -= len(pcm)
                        buffer_condition.notify_all()
                    stream.write(pcm)
        except BaseException as error:
            playback_error.append(error)

    playback_thread = threading.Thread(target=play, name="audio-playback", daemon=True)
    playback_thread.start()
    client = None
    turn_id = f"play-{uuid.uuid4().hex[:12]}"
    try:
        protocol = load_profile_client()
        client = protocol.ProfileClient(args.host, args.port, turn_id, on_audio=enqueue_audio)
        client.receive_until(lambda event: event.get("type") == "ready")
        first_persona, first_emotion, _ = lines[0]
        client.send_json({"type": "start", "turn_id": turn_id,
                          "persona_id": first_persona, "emotion_id": first_emotion,
                          "delivery_mode": args.delivery_mode})
        client.receive_until(lambda event: event.get("type") == "turn_accepted")
        for index, (persona, emotion, text) in enumerate(lines):
            if index:
                client.send_json({"type": "profile", "turn_id": turn_id,
                                  "persona_id": persona, "emotion_id": emotion})
                client.receive_until(lambda event: event.get("type") == "profile_changed"
                                     and event.get("turn_id") == turn_id
                                     and event.get("persona_id") == persona
                                     and event.get("emotion_id") == emotion)
            client.send_json({"type": "text", "turn_id": turn_id, "text": text})
            if index + 1 < len(lines) and args.pause_between_segments_ms:
                duration = args.pause_between_segments_ms
                client.send_json({"type": "silence", "turn_id": turn_id,
                                  "duration_ms": duration})
                client.receive_until(lambda event: event.get("type") == "silence_inserted"
                                     and event.get("turn_id") == turn_id
                                     and event.get("duration_ms") == duration)
        client.send_json({"type": "end", "turn_id": turn_id})
        result = client.receive_until(
            lambda event: event.get("type") == "turn_complete" and event.get("turn_id") == turn_id
        )
        with buffer_condition:
            finished = True
            buffer_condition.notify_all()
        playback_thread.join()
        if playback_error:
            raise RuntimeError(f"audio playback failed: {playback_error[0]}")
        print(json.dumps({"delivery_mode": args.delivery_mode,
                          "turn_complete": result, "audio_frames": len(client.frames),
                          "dialogue_segments": len(client.segment_ready_events),
                          "audio_seconds": sum(len(pcm) for _, pcm in client.frames) / 48000,
                          "playback_underruns": underruns,
                          "startup_buffer_seconds": target_seconds},
                         indent=2))
        return 0
    except Exception as error:
        print(f"realtime playback failed: {error}", file=sys.stderr)
        return 1
    finally:
        if client is not None:
            client.close()
        if playback_thread.is_alive():
            with buffer_condition:
                finished = True
                buffer_condition.notify_all()
            playback_thread.join(timeout=2)


if __name__ == "__main__":
    raise SystemExit(main())
