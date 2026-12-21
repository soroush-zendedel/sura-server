#!/usr/bin/env python3
"""Development gateway: bridge a browser WebRTC peer to sura-server WebSocket."""

from __future__ import annotations

import argparse
import asyncio
import json
import hashlib
import logging
import os
import re
import sqlite3
import struct
import tempfile
import time
import uuid
from collections import deque
from contextlib import closing, contextmanager
from datetime import datetime, timezone
from pathlib import Path
from urllib.parse import urlsplit, urlunsplit

from aiohttp import ClientSession, WSMsgType, web
from aiortc import RTCPeerConnection, RTCSessionDescription


ROOT = Path(__file__).resolve().parent
SAMPLE_RATE = 24_000
SURA_SUBPROTOCOL = "sura.tts.v1"
MAX_CONTROL_BYTES = 64 * 1024
MAX_TURN_TEXT_BYTES = 48 * 1024
MAX_CONVERSATION_MESSAGES = 32
MAX_MESSAGE_TEXT_BYTES = 16 * 1024
MAX_PAUSE_MS = 60_000
MAX_PCM_BUFFER_BYTES = 1024 * 1024
MAX_DATABASE_UPLOAD_BYTES = 64 * 1024 * 1024
FRAME_SAMPLES = 960  # 20 ms at 48 kHz.


def normalize_dialogue_paragraphs(text: str) -> str:
    """Keep paragraph boundaries while collapsing repeated blank lines."""
    normalized = text.replace("\r\n", "\n").replace("\r", "\n")
    return re.sub(r"\n(?:[ \t]*\n)+", "\n\n", normalized)


def load_conversation_file(path: Path) -> dict:
    try:
        if path.stat().st_size > 256 * 1024:
            raise ValueError("conversation JSON file exceeds 256 KiB")
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError(f"cannot read conversation JSON: {error}") from error
    if not isinstance(payload, dict) or payload.get("version") != 1:
        raise ValueError("conversation JSON must be an object with version 1")
    if payload.get("format", "sura-webrtc-conversation") != "sura-webrtc-conversation":
        raise ValueError("conversation JSON format must be sura-webrtc-conversation")
    return normalize_conversation(payload)


def normalize_conversation(payload: dict) -> dict:
    if not isinstance(payload, dict) or payload.get("version") != 1:
        raise ValueError("conversation must be an object with version 1")
    messages = payload.get("messages")
    if not isinstance(messages, list) or len(messages) > MAX_CONVERSATION_MESSAGES:
        raise ValueError(f"messages must be a list with at most {MAX_CONVERSATION_MESSAGES} items")
    default_silence_ms = payload.get("default_silence_ms", 650)
    if (not isinstance(default_silence_ms, int) or isinstance(default_silence_ms, bool)
            or not 0 <= default_silence_ms <= MAX_PAUSE_MS):
        raise ValueError(f"default_silence_ms must be from 0 to {MAX_PAUSE_MS}")
    normalized_messages = []
    total_bytes = 0
    for index, item in enumerate(messages):
        if not isinstance(item, dict):
            raise ValueError(f"message {index + 1} must be an object")
        text = item.get("text")
        persona_id = item.get("persona_id")
        emotion_id = item.get("emotion_id")
        silence_ms = item.get("silence_ms")
        if not isinstance(text, str) or not text.strip():
            raise ValueError(f"message {index + 1} needs non-empty text")
        if not isinstance(persona_id, str) or not persona_id or not isinstance(emotion_id, str) or not emotion_id:
            raise ValueError(f"message {index + 1} needs persona_id and emotion_id")
        if silence_ms is not None and (
            not isinstance(silence_ms, int) or isinstance(silence_ms, bool)
            or not 0 <= silence_ms <= MAX_PAUSE_MS
        ):
            raise ValueError(f"message {index + 1} silence_ms must be null or from 0 to {MAX_PAUSE_MS}")
        text = normalize_dialogue_paragraphs(text).strip()
        encoded_size = len(text.encode("utf-8")) + 2
        if encoded_size > MAX_MESSAGE_TEXT_BYTES:
            raise ValueError(f"message {index + 1} plus its flush marker exceeds 16 KiB")
        total_bytes += encoded_size
        normalized_messages.append({"persona_id": persona_id, "emotion_id": emotion_id,
                                    "text": text, "silence_ms": silence_ms})
    if total_bytes > MAX_TURN_TEXT_BYTES:
        raise ValueError("conversation text plus flush markers exceeds 48 KiB")
    return {"version": 1, "default_silence_ms": default_silence_ms,
            "messages": normalized_messages}


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="microseconds")


class ConversationStore:
    """Small local SQLite store for named, autosaved conversation histories."""

    def __init__(self, path: Path):
        self.path = path
        path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        with self.connection() as db:
            db.execute("""CREATE TABLE IF NOT EXISTS conversations (
                id TEXT PRIMARY KEY, name TEXT NOT NULL COLLATE NOCASE UNIQUE,
                last_edited TEXT NOT NULL, default_silence_ms INTEGER NOT NULL,
                messages_json TEXT NOT NULL)""")
            db.execute("""CREATE TABLE IF NOT EXISTS settings (
                key TEXT PRIMARY KEY, value TEXT NOT NULL)""")
        try:
            os.chmod(path, 0o600)
        except OSError:
            logging.warning("Could not restrict permissions on conversation database %s", path)

    def connect(self):
        db = sqlite3.connect(self.path, timeout=5)
        db.row_factory = sqlite3.Row
        return db

    @contextmanager
    def connection(self):
        db = self.connect()
        try:
            with db:
                yield db
        finally:
            db.close()

    @staticmethod
    def generated_name(db) -> str:
        base = "Conversation " + datetime.now().astimezone().strftime("%Y-%m-%d %H:%M")
        name, suffix = base, 2
        while db.execute("SELECT 1 FROM conversations WHERE name = ? COLLATE NOCASE", (name,)).fetchone():
            name, suffix = f"{base} ({suffix})", suffix + 1
        return name

    @staticmethod
    def encode(row) -> dict:
        messages = json.loads(row["messages_json"])
        return {"id": row["id"], "name": row["name"],
                "last_edited": row["last_edited"], "version": 1,
                "default_silence_ms": row["default_silence_ms"], "messages": messages}

    def create(self, name: str | None = None, conversation: dict | None = None) -> dict:
        with self.connection() as db:
            name = (name or "").strip() or self.generated_name(db)
            conversation = conversation or {"default_silence_ms": 650, "messages": []}
            conversation_id, edited = uuid.uuid4().hex, utc_now()
            db.execute("INSERT INTO conversations VALUES (?, ?, ?, ?, ?)",
                       (conversation_id, name, edited, conversation["default_silence_ms"],
                        json.dumps(conversation["messages"], ensure_ascii=False)))
            db.execute("INSERT INTO settings VALUES ('current_conversation_id', ?) "
                       "ON CONFLICT(key) DO UPDATE SET value=excluded.value", (conversation_id,))
            row = db.execute("SELECT * FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
            return self.encode(row)

    def ensure_current(self, initial: dict | None = None) -> dict:
        with self.connection() as db:
            current = db.execute("""SELECT c.* FROM conversations c JOIN settings s
                ON s.key='current_conversation_id' AND s.value=c.id""").fetchone()
            if current:
                return self.encode(current)
            existing = db.execute("SELECT * FROM conversations ORDER BY last_edited DESC LIMIT 1").fetchone()
            if existing:
                db.execute("INSERT INTO settings VALUES ('current_conversation_id', ?) "
                           "ON CONFLICT(key) DO UPDATE SET value=excluded.value", (existing["id"],))
                return self.encode(existing)
        return self.create(conversation=initial)

    def get(self, conversation_id: str) -> dict | None:
        with self.connection() as db:
            row = db.execute("SELECT * FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
            return self.encode(row) if row else None

    def current(self) -> dict:
        with self.connection() as db:
            row = db.execute("""SELECT c.* FROM conversations c JOIN settings s
                ON s.key='current_conversation_id' AND s.value=c.id""").fetchone()
            return self.encode(row) if row else None

    def activate(self, conversation_id: str) -> dict | None:
        with self.connection() as db:
            row = db.execute("SELECT * FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
            if row:
                db.execute("INSERT INTO settings VALUES ('current_conversation_id', ?) "
                           "ON CONFLICT(key) DO UPDATE SET value=excluded.value", (conversation_id,))
                return self.encode(row)
            return None

    def save(self, conversation_id: str, name: str, conversation: dict,
             expected_last_edited: str | None = None) -> dict | None:
        with self.connection() as db:
            previous = db.execute("SELECT * FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
            if previous is None:
                return None
            if expected_last_edited is not None and previous["last_edited"] != expected_last_edited:
                raise ConversationChanged(self.encode(previous))
            cursor = db.execute("""UPDATE conversations SET name=?, last_edited=?,
                default_silence_ms=?, messages_json=? WHERE id=?""",
                (name.strip(), utc_now(), conversation["default_silence_ms"],
                 json.dumps(conversation["messages"], ensure_ascii=False), conversation_id))
            if not cursor.rowcount:
                return None
            row = db.execute("SELECT * FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
            return self.encode(row)

    def append_message(self, message: dict) -> dict:
        for _attempt in range(3):
            current = self.current()
            if current is None:
                current = self.create()
            payload = {"version": 1, "default_silence_ms": current["default_silence_ms"],
                       "messages": current["messages"] + [message]}
            if len(payload["messages"]) > MAX_CONVERSATION_MESSAGES:
                raise ValueError(f"conversation is limited to {MAX_CONVERSATION_MESSAGES} messages")
            checked = normalize_conversation(payload)
            try:
                return self.save(current["id"], current["name"], checked,
                                 expected_last_edited=current["last_edited"])
            except ConversationChanged:
                continue
        raise ValueError("conversation changed repeatedly; retry the message")

    def list(self) -> list[dict]:
        with self.connection() as db:
            rows = db.execute("SELECT id, name, last_edited, default_silence_ms, messages_json "
                              "FROM conversations ORDER BY last_edited DESC").fetchall()
            return [{"id": row["id"], "name": row["name"], "last_edited": row["last_edited"],
                     "message_count": len(json.loads(row["messages_json"]))} for row in rows]


class ConversationChanged(Exception):
    def __init__(self, current: dict):
        super().__init__("conversation was updated by another client")
        self.current = current


class BridgePeer:
    def __init__(self, peer: RTCPeerConnection, sura_url: str, on_close=None):
        self.peer = peer
        self.sura_url = sura_url
        self.channel = None
        self.upstream = None
        self.upstream_turn_accepted = False
        self.upstream_generation_done = False
        self.turn_id: str | None = None
        self.sequence = 0
        self.received_samples = 0
        self.received_audio_frames = 0
        self.turn_audio_pcm = bytearray()
        self.completed_audio_pcm: bytes | None = None
        self.audio_sent_samples = 0
        self.audio_acked_samples = 0
        self.audio_ack_event = asyncio.Event()
        self.playback_done = asyncio.Event()
        self.active_segment: dict | None = None
        self.running = False
        self.cancel_requested = False
        self.closed = False
        self.on_close = on_close
        self.answered = False
        self.channel = peer.createDataChannel("sura-control")
        self.bind_datachannel(self.channel)
        peer.on("connectionstatechange", self.on_connection_state)

    def send(self, message: dict) -> None:
        if self.channel is not None and self.channel.readyState == "open":
            self.channel.send(json.dumps(message, ensure_ascii=False, separators=(",", ":")))

    def bind_datachannel(self, channel) -> None:
        self.channel = channel

        @channel.on("message")
        def on_message(message):
            if not isinstance(message, str):
                return
            if len(message.encode("utf-8")) > MAX_CONTROL_BYTES:
                self.send({"type": "error", "message": "control message exceeds the 64 KiB limit"})
                return
            try:
                value = json.loads(message)
            except json.JSONDecodeError:
                self.send({"type": "error", "message": "invalid JSON control"})
                return
            if not isinstance(value, dict):
                self.send({"type": "error", "message": "control message must be a JSON object"})
                return
            if value.get("type") == "audio_ack":
                try:
                    acknowledged = int(value.get("samples", 0))
                except (TypeError, ValueError):
                    return
                self.audio_acked_samples = max(self.audio_acked_samples,
                                               min(self.audio_sent_samples, acknowledged))
                self.audio_ack_event.set()
            elif value.get("type") == "playback_done":
                self.playback_done.set()
            else:
                asyncio.create_task(self.handle_control(value))

    async def send_pcm(self, pcm: bytes) -> None:
        if self.channel is None or self.channel.readyState != "open":
            raise RuntimeError("WebRTC data channel is not open")
        for offset in range(0, len(pcm), 960):
            block = pcm[offset:offset + 960]
            samples = len(block) // 2
            while self.audio_sent_samples - self.audio_acked_samples >= 12_000:
                self.audio_ack_event.clear()
                await self.audio_ack_event.wait()
            self.channel.send(block)
            self.audio_sent_samples += samples

    def on_connection_state(self) -> None:
        logging.info("WebRTC peer states: connection=%s ice=%s signaling=%s",
                     self.peer.connectionState, self.peer.iceConnectionState,
                     self.peer.signalingState)
        if self.peer.connectionState in {"failed", "closed"}:
            asyncio.create_task(self.close())

    async def handle_control(self, value: dict) -> None:
        if not isinstance(value, dict):
            self.send({"type": "error", "message": "control message must be a JSON object"})
            return
        kind = value.get("type")
        if kind in {"synthesize", "conversation"}:
            if self.running:
                self.send({"type": "error", "message": "a conversation turn is already generating"})
                return
            messages = value.get("messages")
            if kind == "synthesize" and messages is None:
                messages = [{"text": value.get("text"),
                             "persona_id": value.get("persona_id", "default"),
                             "emotion_id": value.get("emotion_id", "neutral")}]
            if not isinstance(messages, list) or not 1 <= len(messages) <= MAX_CONVERSATION_MESSAGES:
                self.send({"type": "error", "message":
                           f"messages must contain 1 to {MAX_CONVERSATION_MESSAGES} dialogue lines"})
                return
            prepared = []
            total_bytes = 0
            for index, message in enumerate(messages):
                if not isinstance(message, dict):
                    self.send({"type": "error", "message": f"message {index + 1} must be an object"})
                    return
                text = message.get("text")
                persona = message.get("persona_id", "default")
                emotion = message.get("emotion_id", "neutral")
                if not isinstance(text, str) or not text.strip():
                    self.send({"type": "error", "message": f"message {index + 1} text must not be empty"})
                    return
                if not isinstance(persona, str) or not isinstance(emotion, str):
                    self.send({"type": "error", "message": "persona_id and emotion_id must be strings"})
                    return
                text = normalize_dialogue_paragraphs(text).strip()
                encoded_size = len(text.encode("utf-8"))
                if encoded_size + 2 > MAX_MESSAGE_TEXT_BYTES:
                    self.send({"type": "error", "message":
                               f"message {index + 1} plus its paragraph flush exceeds the 16 KiB limit"})
                    return
                total_bytes += encoded_size + 2
                prepared.append({"text": text, "persona_id": persona, "emotion_id": emotion})
            if total_bytes > MAX_TURN_TEXT_BYTES:
                self.send({"type": "error", "message": "conversation text plus flush markers exceeds the 48 KiB limit"})
                return
            default_silence_ms = value.get(
                "default_silence_ms", value.get("default_pause_ms", value.get("pause_ms", 650)))
            if (not isinstance(default_silence_ms, int) or isinstance(default_silence_ms, bool)
                    or not 0 <= default_silence_ms <= MAX_PAUSE_MS):
                self.send({"type": "error", "message":
                           f"default_silence_ms must be from 0 to {MAX_PAUSE_MS}"})
                return
            for index, message in enumerate(prepared):
                silence_ms = messages[index].get("silence_ms")
                if silence_ms is not None and (
                    not isinstance(silence_ms, int) or isinstance(silence_ms, bool)
                    or not 0 <= silence_ms <= MAX_PAUSE_MS
                ):
                    self.send({"type": "error", "message":
                               f"message {index + 1} silence_ms must be from 0 to {MAX_PAUSE_MS}"})
                    return
                message["silence_ms"] = silence_ms
            delivery_mode = value.get("delivery_mode", "dialogue")
            if not isinstance(delivery_mode, str) or delivery_mode not in {"dialogue", "realtime"}:
                self.send({"type": "error", "message": "delivery_mode must be dialogue or realtime"})
                return
            self.running = True
            self.cancel_requested = False
            self.audio_sent_samples = self.audio_acked_samples = 0
            self.playback_done.clear()
            self.send({"type": "audio_reset"})
            asyncio.create_task(self.synthesize(prepared, default_silence_ms, delivery_mode))
        elif kind == "cancel":
            if self.running:
                self.cancel_requested = True
                self.send({"type": "audio_reset"})
                if self.upstream is None and self.upstream_generation_done:
                    self.running = False
                    self.cancel_requested = False
                    self.send({"type": "status", "status": "cancelled", "turn_id": self.turn_id})
                    return
            if (self.upstream is not None and self.turn_id is not None
                    and self.upstream_turn_accepted):
                await self.upstream.send_json({"type": "cancel", "turn_id": self.turn_id})
                self.send({"type": "status", "status": "cancelling"})
        else:
            self.send({"type": "error", "message": "supported controls are synthesize and cancel"})

    async def synthesize(self, messages: list[dict], default_silence_ms: int,
                         delivery_mode: str) -> None:
        self.sequence = 0
        self.received_samples = 0
        self.received_audio_frames = 0
        self.active_segment = None
        self.turn_audio_pcm.clear()
        self.completed_audio_pcm = None
        self.turn_id = "webrtc-" + uuid.uuid4().hex[:16]
        self.upstream_turn_accepted = False
        self.upstream_generation_done = False
        terminal_status: str | None = None
        terminal_error: str | None = None
        try:
            async with ClientSession() as session:
                async with session.ws_connect(self.sura_url, protocols=(SURA_SUBPROTOCOL,), heartbeat=30) as ws:
                    self.upstream = ws
                    first = await ws.receive(timeout=20)
                    if first.type != WSMsgType.TEXT:
                        raise RuntimeError("sura-server did not send a ready event")
                    ready = json.loads(first.data)
                    if ready.get("type") != "ready":
                        raise RuntimeError(ready.get("message", "sura-server is not ready"))

                    first_message = messages[0]
                    active_profile = (first_message["persona_id"], first_message["emotion_id"])
                    await ws.send_json({"type": "start", "turn_id": self.turn_id,
                        "persona_id": active_profile[0], "emotion_id": active_profile[1],
                        "delivery_mode": delivery_mode})
                    accepted = await ws.receive(timeout=20)
                    if accepted.type != WSMsgType.TEXT:
                        raise RuntimeError("sura-server did not accept the turn")
                    accepted_event = json.loads(accepted.data)
                    if accepted_event.get("type") != "turn_accepted":
                        raise RuntimeError(accepted_event.get("message", "turn was not accepted"))
                    self.upstream_turn_accepted = True

                    self.send({"type": "status", "status": "generating",
                               "delivery_mode": accepted_event.get("delivery_mode", "dialogue")})
                    if self.cancel_requested:
                        await ws.send_json({"type": "cancel", "turn_id": self.turn_id})
                    for index, message in enumerate(messages):
                        if self.cancel_requested:
                            break
                        silence_ms = (messages[index - 1]["silence_ms"]
                                      if index else None)
                        if index and silence_ms is None:
                            silence_ms = default_silence_ms
                        if index and silence_ms:
                            await ws.send_json({"type": "silence", "turn_id": self.turn_id,
                                                "duration_ms": silence_ms})
                        profile = (message["persona_id"], message["emotion_id"])
                        if profile != active_profile:
                            await ws.send_json({"type": "profile", "turn_id": self.turn_id,
                                                "persona_id": profile[0], "emotion_id": profile[1]})
                            active_profile = profile
                        # The separator flushes this chat line as its own dialogue segment.
                        await ws.send_json({"type": "text", "turn_id": self.turn_id,
                                            "text": message["text"] + "\n\n"})
                    if not self.cancel_requested:
                        await ws.send_json({"type": "end", "turn_id": self.turn_id})
                    while True:
                        message = await ws.receive()
                        if message.type == WSMsgType.BINARY:
                            await self.accept_audio_frame(message.data)
                        elif message.type == WSMsgType.TEXT:
                            event = json.loads(message.data)
                            if event.get("type") == "segment_ready":
                                self.finish_segment_accounting()
                                first_sequence = int(event["first_audio_sequence"])
                                next_sequence = int(event["next_audio_sequence"])
                                if first_sequence != self.sequence:
                                    logging.warning(
                                        "Dialogue segment %s starts at audio sequence %d; gateway has received %d",
                                        event["segment_index"], first_sequence, self.sequence)
                                self.active_segment = {
                                    "index": int(event["segment_index"]),
                                    "first_sequence": first_sequence,
                                    "next_sequence": next_sequence,
                                    "frames": 0,
                                    "samples": 0,
                                }
                                logging.info(
                                    "Dialogue segment %d caption received (%d chars), expected audio sequences [%d, %d)",
                                    self.active_segment["index"], len(event["text"]),
                                    first_sequence, next_sequence)
                                # The upstream event is ordered before the matching SURA frames.
                                # The ordered data channel carries the caption cue before its PCM.
                                self.send({"type": "caption", "segment_index": event["segment_index"],
                                    "persona_id": event["persona_id"], "emotion_id": event["emotion_id"],
                                    "text": event["text"],
                                    "first_audio_sequence": event["first_audio_sequence"],
                                    "next_audio_sequence": event["next_audio_sequence"],
                                    "audio_start_sample": self.received_samples,
                                    "sample_rate": SAMPLE_RATE})
                            elif event.get("type") == "turn_complete":
                                self.finish_segment_accounting()
                                logging.info("Upstream turn complete: %d PCM frames, %d samples",
                                             self.received_audio_frames, self.received_samples)
                                terminal_status = "complete"
                                break
                            elif event.get("type") == "cancelled":
                                self.finish_segment_accounting()
                                terminal_status = "cancelled"
                                break
                            elif event.get("type") == "error":
                                raise RuntimeError(f"sura-server {event.get('code')}: {event.get('message')}")
                        elif message.type in {WSMsgType.CLOSED, WSMsgType.CLOSE, WSMsgType.ERROR}:
                            raise RuntimeError("sura-server WebSocket closed during the turn")
        except Exception as error:
            terminal_error = str(error)
        finally:
            self.upstream_generation_done = True
            self.upstream = None
            self.upstream_turn_accepted = False
            if terminal_status == "complete":
                self.completed_audio_pcm = bytes(self.turn_audio_pcm)
            self.turn_audio_pcm.clear()
            if terminal_status == "complete":
                self.send({"type": "audio_end"})
                await self.playback_done.wait()
                self.on_audio_turn_drained(terminal_status)
            elif terminal_status is not None:
                self.on_audio_turn_drained(terminal_status)
            else:
                self.running = False
                self.cancel_requested = False
            if terminal_error is not None:
                self.send({"type": "error", "message": terminal_error})

    def on_audio_turn_drained(self, status: str) -> None:
        self.running = False
        self.cancel_requested = False
        self.send({"type": "status", "status": status, "turn_id": self.turn_id,
                   "audio_export_available": status == "complete" and self.completed_audio_pcm is not None})

    async def accept_audio_frame(self, payload: bytes) -> None:
        if len(payload) < 11 or payload[:5] != b"SURA\x01":
            raise RuntimeError("invalid sura-server binary audio frame")
        turn_id_bytes = struct.unpack("!H", payload[5:7])[0]
        sequence = struct.unpack("!I", payload[7:11])[0]
        start = 11 + turn_id_bytes
        frame_turn_id = payload[11:start].decode("utf-8")
        pcm = payload[start:]
        if frame_turn_id != self.turn_id:
            raise RuntimeError("audio frame belongs to an unexpected turn")
        if sequence != self.sequence:
            raise RuntimeError(f"non-contiguous upstream audio sequence: {sequence}, expected {self.sequence}")
        if len(pcm) % 2:
            raise RuntimeError("upstream PCM16 payload has an odd byte count")
        self.sequence += 1
        self.received_audio_frames += 1
        self.received_samples += len(pcm) // 2
        if self.active_segment is not None:
            if self.active_segment["first_sequence"] <= sequence < self.active_segment["next_sequence"]:
                self.active_segment["frames"] += 1
                self.active_segment["samples"] += len(pcm) // 2
        if self.cancel_requested:
            return
        self.turn_audio_pcm.extend(pcm)
        await self.send_pcm(pcm)

    def finish_segment_accounting(self) -> None:
        segment = self.active_segment
        if segment is None:
            return
        expected = segment["next_sequence"] - segment["first_sequence"]
        samples = segment["samples"]
        logging.info("Dialogue segment %d PCM received: %d/%d frames, %d samples",
                     segment["index"], segment["frames"], expected, samples)
        self.send({"type": "segment_audio", "segment_index": segment["index"],
                   "received_frames": segment["frames"], "expected_frames": expected,
                   "samples": samples, "sample_rate": SAMPLE_RATE})
        self.active_segment = None

    async def close(self) -> None:
        if self.closed:
            return
        self.closed = True
        if self.upstream is not None and self.turn_id is not None:
            try:
                await self.upstream.send_json({"type": "cancel", "turn_id": self.turn_id})
            except Exception:
                pass
        await self.peer.close()
        if self.on_close is not None:
            self.on_close(self)


async def index(_request: web.Request) -> web.Response:
    return web.FileResponse(ROOT / "webrtc-player.html")


async def gateway_discovery(_request: web.Request) -> web.Response:
    """Describe gateway routes so API clients can start from port 1221."""
    return web.json_response({
        "type": "api_index", "service": "sura-webrtc-gateway", "protocol_version": 1,
        "description": "Local WebRTC and conversation API gateway; server APIs are proxied here.",
        "endpoints": {
            "player": {"method": "GET", "path": "/"},
            "gateway_info": {"method": "GET", "path": "/api/info"},
            "server_revision": {"method": "GET", "path": "/api/server/revision"},
            "restart_server": {"method": "POST", "path": "/api/server/restart", "authentication": "Bearer"},
            "server_settings": {"methods": ["GET", "PUT"], "path": "/api/server/settings", "write_authentication": "Bearer"},
            "catalog": {"method": "GET", "path": "/api/catalog"},
            "conversation": {"method": "GET", "path": "/api/conversation"},
            "current_alias": {"method": "GET", "path": "/api/current"},
            "conversations": {"method": "GET", "path": "/api/conversations"},
            "create_conversation": {"method": "POST", "path": "/api/conversations"},
            "get_conversation": {"method": "GET", "path": "/api/conversations/{conversation_id}"},
            "activate_conversation": {"method": "POST", "path": "/api/current/activate"},
            "save_current": {"method": "PUT", "path": "/api/current"},
            "append_message": {"method": "POST", "path": "/api/current/messages"},
            "open_database": {"method": "POST", "path": "/api/database/open"},
            "conversation_audio": {"method": "GET", "path": "/api/sessions/{session_id}/audio.wav"},
            "webrtc_offer": {"method": "POST", "path": "/offer"},
            "webrtc_answer": {"method": "POST", "path": "/answer"},
        },
        "server_api_access": "Use /api/info and /api/catalog; the gateway proxies them to the configured sura-server.",
    }, headers={"Cache-Control": "no-store"})


async def catalog(request: web.Request) -> web.Response:
    upstream = urlsplit(request.app["sura_url"])
    scheme = "https" if upstream.scheme == "wss" else "http"
    catalog_url = urlunsplit((scheme, upstream.netloc, "/v1/catalog", "", ""))
    try:
        async with ClientSession() as session:
            async with session.get(catalog_url, timeout=10) as response:
                if response.status != 200:
                    raise web.HTTPBadGateway(text=f"sura-server catalog returned HTTP {response.status}")
                payload = await response.json()
    except web.HTTPException:
        raise
    except Exception as error:
        raise web.HTTPBadGateway(text=f"could not load sura-server catalog: {error}") from error
    return web.json_response(payload, headers={"Cache-Control": "no-store"})


async def server_info(request: web.Request) -> web.Response:
    upstream = urlsplit(request.app["sura_url"])
    scheme = "https" if upstream.scheme == "wss" else "http"
    info_url = urlunsplit((scheme, upstream.netloc, "/v1/info", "", ""))
    try:
        async with ClientSession() as session:
            async with session.get(info_url, timeout=10) as response:
                if response.status != 200:
                    raise web.HTTPBadGateway(text=f"sura-server info returned HTTP {response.status}")
                payload = await response.json()
    except web.HTTPException:
        raise
    except Exception as error:
        raise web.HTTPBadGateway(text=f"could not load sura-server info: {error}") from error
    return web.json_response(payload, headers={"Cache-Control": "no-store"})


async def server_revision(request: web.Request) -> web.Response:
    upstream = urlsplit(request.app["sura_url"])
    scheme = "https" if upstream.scheme == "wss" else "http"
    info_url = urlunsplit((scheme, upstream.netloc, "/v1/info", "", ""))
    catalog_url = urlunsplit((scheme, upstream.netloc, "/v1/catalog", "", ""))
    try:
        async with ClientSession() as session:
            async with session.get(info_url, timeout=10) as response:
                if response.status != 200:
                    raise web.HTTPBadGateway(text=f"sura-server info returned HTTP {response.status}")
                payload = await response.json()
            async with session.get(catalog_url, timeout=10) as response:
                if response.status != 200:
                    raise web.HTTPBadGateway(text=f"sura-server catalog returned HTTP {response.status}")
                catalog_payload = await response.json()
    except web.HTTPException:
        raise
    except Exception as error:
        raise web.HTTPBadGateway(text=f"could not read server revision: {error}") from error
    serialized = json.dumps({"info": payload, "catalog": catalog_payload},
                            sort_keys=True, separators=(",", ":"))
    return web.json_response({"revision": hashlib.sha256(serialized.encode()).hexdigest(),
                              "info": payload, "catalog": catalog_payload},
                             headers={"Cache-Control": "no-store"})


async def restart_server(request: web.Request) -> web.Response:
    upstream = urlsplit(request.app["sura_url"])
    scheme = "https" if upstream.scheme == "wss" else "http"
    target = urlunsplit((scheme, upstream.netloc, "/v1/admin/restart", "", ""))
    try:
        async with ClientSession() as session:
            async with session.post(target,
                    headers={"Authorization": request.headers.get("Authorization", "")},
                    timeout=5) as response:
                return web.Response(body=await response.read(), status=response.status,
                                    content_type=response.content_type,
                                    headers={"Cache-Control": "no-store"})
    except Exception as error:
        raise web.HTTPBadGateway(text=f"could not request sura-server restart: {error}") from error


async def server_settings(request: web.Request) -> web.Response:
    upstream = urlsplit(request.app["sura_url"])
    scheme = "https" if upstream.scheme == "wss" else "http"
    target = urlunsplit((scheme, upstream.netloc, "/v1/settings", "", ""))
    body = await request.read() if request.method == "PUT" else None
    try:
        async with ClientSession() as session:
            async with session.request(request.method, target,
                    headers={"Authorization": request.headers.get("Authorization", ""),
                             "Content-Type": "application/json"},
                    data=body,
                    timeout=15) as response:
                payload = await response.read()
                if request.method == "PUT" and response.status == 202:
                    try:
                        settings = json.loads(body or b"{}")
                        old = urlsplit(request.app["sura_url"])
                        host = settings.get("host", old.hostname)
                        if host == "0.0.0.0":
                            host = "127.0.0.1"
                        port = settings.get("port", old.port or 1129)
                        netloc = f"{host}:{port}"
                        request.app["sura_url"] = urlunsplit((old.scheme, netloc, old.path, "", ""))
                    except (ValueError, TypeError, json.JSONDecodeError):
                        pass
                return web.Response(body=payload, status=response.status,
                                    content_type=response.content_type,
                                    headers={"Cache-Control": "no-store"})
    except Exception as error:
        raise web.HTTPBadGateway(text=f"could not reach sura-server settings API: {error}") from error


def validate_conversation_database(path: Path) -> None:
    try:
        with closing(sqlite3.connect(path)) as db:
            integrity = db.execute("PRAGMA integrity_check").fetchone()
            if not integrity or integrity[0] != "ok":
                raise ValueError("SQLite integrity check failed")
            tables = {row[0] for row in db.execute(
                "SELECT name FROM sqlite_master WHERE type='table'")}
            if not {"conversations", "settings"}.issubset(tables):
                raise ValueError("SQLite file is not a Sura conversation database")
            columns = {row[1] for row in db.execute("PRAGMA table_info(conversations)")}
            required = {"id", "name", "last_edited", "default_silence_ms", "messages_json"}
            if not required.issubset(columns):
                raise ValueError("conversation database schema is incompatible")
            for row in db.execute("SELECT default_silence_ms, messages_json FROM conversations"):
                messages = json.loads(row[1])
                normalize_conversation({"version": 1,
                    "default_silence_ms": row[0], "messages": messages})
    except (sqlite3.Error, json.JSONDecodeError, TypeError) as error:
        raise ValueError(f"cannot open conversation database: {error}") from error


async def switch_conversation_database(request: web.Request) -> web.Response:
    if any(bridge.running for bridge in request.app["peers"].values()):
        raise web.HTTPConflict(text="finish the active audio turn before changing databases")
    reader = await request.multipart()
    part = await reader.next()
    if part is None or part.name != "database" or not part.filename:
        raise web.HTTPBadRequest(text="select a SQLite database file")
    import_dir = request.app["database_import_dir"]
    import_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    temporary_path = None
    try:
        with tempfile.NamedTemporaryFile(prefix="upload-", suffix=".sqlite3", dir=import_dir,
                                         delete=False) as target:
            temporary_path = Path(target.name)
            total = 0
            while chunk := await part.read_chunk(1024 * 1024):
                total += len(chunk)
                if total > MAX_DATABASE_UPLOAD_BYTES:
                    raise web.HTTPRequestEntityTooLarge(
                        max_size=MAX_DATABASE_UPLOAD_BYTES, actual_size=total)
                target.write(chunk)
        with temporary_path.open("rb") as uploaded:
            sqlite_header = uploaded.read(16)
        if total < 100 or sqlite_header != b"SQLite format 3\x00":
            raise ValueError("selected file is not a SQLite database")
        validate_conversation_database(temporary_path)
        final_path = import_dir / f"conversation-store-{uuid.uuid4().hex}.sqlite3"
        temporary_path.replace(final_path)
        os.chmod(final_path, 0o600)
        selected_store = ConversationStore(final_path)
        current = selected_store.ensure_current()
        marker = request.app.get("active_database_marker")
        if marker is not None:
            marker.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
            marker.write_text(str(final_path.resolve()), encoding="utf-8")
            os.chmod(marker, 0o600)
        request.app["store"] = selected_store
        return web.json_response({"database": final_path.name, "current": current})
    except web.HTTPException:
        raise
    except (OSError, ValueError, sqlite3.Error) as error:
        raise web.HTTPBadRequest(text=str(error)) from error
    finally:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)


async def conversation_audio(request: web.Request) -> web.Response:
    bridge = request.app["peers"].get(request.match_info["session_id"])
    if bridge is None:
        raise web.HTTPNotFound(text="WebRTC session not found")
    if bridge.running:
        raise web.HTTPConflict(text="conversation audio is not ready until playback completes")
    if bridge.completed_audio_pcm is None:
        raise web.HTTPConflict(text="no completed conversation audio is available")
    pcm = bridge.completed_audio_pcm
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(pcm), b"WAVE",
                         b"fmt ", 16, 1, 1, SAMPLE_RATE, SAMPLE_RATE * 2, 2, 16,
                         b"data", len(pcm))
    return web.Response(body=header + pcm, content_type="audio/wav",
                        headers={"Content-Disposition": 'attachment; filename="sura-conversation.wav"',
                                 "Cache-Control": "no-store"})


async def initial_conversation(request: web.Request) -> web.Response:
    return web.json_response(request.app["store"].ensure_current(request.app["initial_conversation"]),
                              headers={"Cache-Control": "no-store"})


def store(request: web.Request) -> ConversationStore:
    return request.app["store"]


async def list_conversations(request: web.Request) -> web.Response:
    current = store(request).current()
    return web.json_response({"current_id": current["id"], "conversations": store(request).list()})


async def create_conversation(request: web.Request) -> web.Response:
    try:
        body = await request.json()
        if not isinstance(body, dict) or ("name" in body and not isinstance(body["name"], str)):
            raise ValueError("name must be a string")
        name = body.get("name", "").strip()
        if len(name) > 120:
            raise ValueError("name cannot exceed 120 characters")
        created = store(request).create(name=name or None)
    except (ValueError, json.JSONDecodeError) as error:
        raise web.HTTPBadRequest(text=str(error)) from error
    except sqlite3.IntegrityError as error:
        raise web.HTTPConflict(text="conversation name already exists") from error
    return web.json_response(created, status=201)


async def get_conversation(request: web.Request) -> web.Response:
    conversation = store(request).get(request.match_info["conversation_id"])
    if conversation is None:
        raise web.HTTPNotFound(text="conversation not found")
    return web.json_response(conversation)


async def activate_conversation(request: web.Request) -> web.Response:
    try:
        body = await request.json()
        conversation_id = body["id"]
        if not isinstance(conversation_id, str):
            raise ValueError("id must be a string")
    except (KeyError, ValueError, json.JSONDecodeError) as error:
        raise web.HTTPBadRequest(text=str(error)) from error
    conversation = store(request).activate(conversation_id)
    if conversation is None:
        raise web.HTTPNotFound(text="conversation not found")
    return web.json_response(conversation)


async def save_current_conversation(request: web.Request) -> web.Response:
    try:
        body = await request.json()
        if not isinstance(body, dict):
            raise ValueError("request body must be an object")
        name = body.get("name")
        if not isinstance(name, str) or not name.strip() or len(name.strip()) > 120:
            raise ValueError("name must contain 1 to 120 characters")
        conversation = normalize_conversation(body)
        conversation_id = body.get("id")
        if not isinstance(conversation_id, str):
            raise ValueError("id must be a string")
        expected = body.get("last_edited")
        if expected is not None and not isinstance(expected, str):
            raise ValueError("last_edited must be a timestamp string")
        saved = store(request).save(conversation_id, name.strip(), conversation, expected)
    except ConversationChanged as error:
        return web.json_response({"error": str(error), "conversation": error.current}, status=409)
    except (ValueError, json.JSONDecodeError) as error:
        raise web.HTTPBadRequest(text=str(error)) from error
    except sqlite3.IntegrityError as error:
        raise web.HTTPConflict(text="conversation name already exists") from error
    if saved is None:
        raise web.HTTPNotFound(text="conversation not found")
    return web.json_response(saved)


async def append_current_message(request: web.Request) -> web.Response:
    try:
        body = await request.json()
        if not isinstance(body, dict):
            raise ValueError("request body must be an object")
        message = {key: body.get(key) for key in ("text", "persona_id", "emotion_id", "silence_ms")}
        if message["silence_ms"] is None:
            message.pop("silence_ms")
        current = store(request).append_message(message)
    except (ValueError, json.JSONDecodeError) as error:
        raise web.HTTPBadRequest(text=str(error)) from error
    return web.json_response(current, status=201)


async def offer(request: web.Request) -> web.Response:
    peer = RTCPeerConnection()
    session_id = uuid.uuid4().hex
    bridge = BridgePeer(
        peer, request.app["sura_url"],
        lambda _bridge: request.app["peers"].pop(session_id, None))
    request.app["peers"][session_id] = bridge
    try:
        # Gateway-initiated offer avoids Firefox's no-trickle ICE race: Firefox
        # starts answering mDNS candidate lookups after it receives our offer.
        offer_description = await peer.createOffer()
        await peer.setLocalDescription(offer_description)
        logging.info("WebRTC offer ready for session %s: ice=%s signaling=%s",
                     session_id, peer.iceConnectionState, peer.signalingState)
        asyncio.create_task(expire_unanswered(request.app, session_id, bridge))
        return web.json_response({"session_id": session_id,
                                  "sdp": peer.localDescription.sdp,
                                  "type": peer.localDescription.type})
    except Exception:
        await bridge.close()
        raise


async def answer(request: web.Request) -> web.Response:
    try:
        body = await request.json()
        session_id, sdp, description_type = body["session_id"], body["sdp"], body["type"]
        if not all(isinstance(value, str) for value in (session_id, sdp, description_type)):
            raise ValueError("answer requires string session_id, sdp, and type fields")
        if description_type != "answer":
            raise ValueError("type must be answer")
    except (KeyError, ValueError, json.JSONDecodeError) as error:
        raise web.HTTPBadRequest(text=str(error)) from error

    bridge = request.app["peers"].get(session_id)
    if bridge is None:
        raise web.HTTPGone(text="WebRTC session expired or does not exist")
    try:
        await bridge.peer.setRemoteDescription(
            RTCSessionDescription(sdp=sdp, type=description_type))
        bridge.answered = True
        logging.info("WebRTC answer received for session %s (%d bytes); ice=%s",
                     session_id, len(sdp), bridge.peer.iceConnectionState)
        return web.Response(status=204)
    except Exception as error:
        await bridge.close()
        raise web.HTTPBadRequest(text=f"invalid WebRTC answer: {error}") from error


async def expire_unanswered(app: web.Application, session_id: str,
                            bridge: BridgePeer) -> None:
    await asyncio.sleep(45)
    if not bridge.answered and not bridge.closed:
        logging.info("Closing unanswered WebRTC session %s", session_id)
        await bridge.close()


async def on_shutdown(app: web.Application) -> None:
    await asyncio.gather(*(peer.close() for peer in list(app["peers"].values())), return_exceptions=True)
    app["peers"].clear()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1",
                        help="bind address; keep loopback unless using a trusted private network")
    parser.add_argument("--port", type=int, default=1221)
    parser.add_argument("--sura-url", default="ws://127.0.0.1:1129/v1/tts",
                        help="existing sura-server WebSocket v1 endpoint")
    parser.add_argument("--conversation-file", type=Path,
                        help="import a version-1 JSON conversation when the database is empty")
    parser.add_argument("--conversation-db", type=Path,
                        help="SQLite conversation store (default: ~/.local/share/sura-server/webrtc-conversations.sqlite3)")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("--port must be between 1 and 65535")
    default_database = Path.home() / ".local/share/sura-server/webrtc-conversations.sqlite3"
    database_marker = default_database.parent / "webrtc-active-database.txt"
    database_path = args.conversation_db or default_database
    if args.conversation_db is None and database_marker.is_file():
        try:
            selected_database = Path(database_marker.read_text(encoding="utf-8").strip())
            if selected_database.is_file():
                database_path = selected_database
        except OSError:
            logging.warning("Could not read the active conversation database marker")
    app = web.Application(client_max_size=MAX_DATABASE_UPLOAD_BYTES + 1024 * 1024)
    app["sura_url"] = args.sura_url
    app["peers"] = {}
    app["database_import_dir"] = (args.conversation_db.parent / "sqlite-imports"
                                  if args.conversation_db else default_database.parent / "sqlite-imports")
    app["active_database_marker"] = database_marker if args.conversation_db is None else None
    try:
        app["initial_conversation"] = (
            load_conversation_file(args.conversation_file) if args.conversation_file
            else {"version": 1, "default_silence_ms": 650, "messages": []})
        app["store"] = ConversationStore(database_path)
        app["store"].ensure_current(app["initial_conversation"])
    except ValueError as error:
        parser.error(str(error))
    app.router.add_get("/", index)
    app.router.add_get("/player", index)
    app.router.add_get("/api", gateway_discovery)
    app.router.add_get("/api/catalog", catalog)
    app.router.add_get("/api/info", server_info)
    app.router.add_get("/api/server/revision", server_revision)
    app.router.add_post("/api/server/restart", restart_server)
    app.router.add_get("/api/server/settings", server_settings)
    app.router.add_put("/api/server/settings", server_settings)
    app.router.add_post("/api/database/open", switch_conversation_database)
    app.router.add_get("/api/sessions/{session_id}/audio.wav", conversation_audio)
    app.router.add_get("/api/conversation", initial_conversation)
    app.router.add_get("/api/current", initial_conversation)
    app.router.add_get("/api/conversations", list_conversations)
    app.router.add_post("/api/conversations", create_conversation)
    app.router.add_get("/api/conversations/{conversation_id}", get_conversation)
    app.router.add_post("/api/current/activate", activate_conversation)
    app.router.add_put("/api/current", save_current_conversation)
    app.router.add_post("/api/current/messages", append_current_message)
    app.router.add_post("/offer", offer)
    app.router.add_post("/answer", answer)
    app.on_shutdown.append(on_shutdown)
    logging.basicConfig(level=logging.INFO)
    logging.info("WebRTC development gateway listening on http://%s:%d; sura-server=%s",
                 args.host, args.port, args.sura_url)
    web.run_app(app, host=args.host, port=args.port)


if __name__ == "__main__":
    main()
