#!/usr/bin/env python3
"""Exercise a ready sura-server with native audio and turn-control checks."""

import argparse
import base64
import json
import os
import socket
import struct
import time

HOST = "127.0.0.1"
PORT = 1129

def exact(s, n):
    out = bytearray()
    while len(out) < n:
        b = s.recv(n - len(out))
        if not b:
            raise EOFError("socket closed")
        out.extend(b)
    return bytes(out)

def send_frame(s, op, data=b""):
    if isinstance(data, str):
        data = data.encode()
    n = len(data)
    head = bytearray([0x80 | op])
    if n < 126:
        head.append(0x80 | n)
    elif n <= 65535:
        head.append(0x80 | 126)
        head.extend(struct.pack("!H", n))
    else:
        head.append(0x80 | 127)
        head.extend(struct.pack("!Q", n))
    mask = os.urandom(4)
    s.sendall(head + mask + bytes(v ^ mask[i & 3] for i, v in enumerate(data)))

def recv_frame(s):
    a, b = exact(s, 2)
    fin = bool(a & 128)
    op = a & 15
    n = b & 127
    if n == 126:
        n = struct.unpack("!H", exact(s, 2))[0]
    elif n == 127:
        n = struct.unpack("!Q", exact(s, 8))[0]
    data = exact(s, n)
    return fin, op, data

def recv_message(s):
    fin, op, data = recv_frame(s)
    if op in (1, 2) and not fin:
        parts = bytearray(data)
        while not fin:
            fin, next_op, part = recv_frame(s)
            if next_op != 0:
                raise RuntimeError("invalid WebSocket continuation")
            parts.extend(part)
        return op, bytes(parts)
    return op, data

def connect(host, port, receive_buffer=None):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    if receive_buffer is not None:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive_buffer)
    s.settimeout(10)
    s.connect((host, port))
    s.settimeout(120)
    key = base64.b64encode(os.urandom(16)).decode()
    req = (f"GET /v1/tts HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\n"
           f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
           "Sec-WebSocket-Protocol: sura.tts.v1\r\n\r\n")
    s.sendall(req.encode()); buf = bytearray()
    while not buf.endswith(b"\r\n\r\n"): buf.extend(exact(s, 1))
    if b"101 Switching Protocols" not in buf: raise RuntimeError(buf.decode(errors="replace"))
    op, data = recv_message(s); event = json.loads(data)
    if event.get("type") != "ready": raise RuntimeError(f"not ready: {event}")
    return s

def send_json(s, obj):
    send_frame(s, 1, json.dumps(obj, separators=(",", ":")))

def event(s):
    while True:
        op, data = recv_message(s)
        if op == 9:
            send_frame(s, 10, data)
            continue
        if op == 1:
            return json.loads(data)
        if op == 8:
            raise EOFError("close frame")
        if op == 2:
            return data

def wait_turn_accepted(s, tid):
    while True:
        x = event(s)
        if isinstance(x, bytes): continue
        if x.get("turn_id") == tid and x.get("type") == "turn_accepted": return
        if x.get("type") == "error": raise RuntimeError(x)


def wait_first_audio(s, tid):
    while True:
        item = event(s)
        if isinstance(item, bytes):
            if len(item) < 13 or item[:4] != b"SURA" or item[4] != 1:
                raise RuntimeError("invalid audio frame")
            idlen = struct.unpack("!H", item[5:7])[0]
            if item[11:11 + idlen].decode() != tid:
                raise RuntimeError("audio frame has the wrong turn ID")
            return
        if item.get("type") == "error":
            raise RuntimeError(item)
        if item.get("type") == "turn_complete":
            raise RuntimeError("turn completed without audio")


def cancel_and_check_fence(s, tid):
    send_json(s, {"type": "cancel", "turn_id": tid})
    while True:
        item = event(s)
        if isinstance(item, bytes):
            continue
        if item.get("type") == "cancelled":
            break
        if item.get("type") == "error":
            raise RuntimeError(item)
    s.settimeout(0.5)
    try:
        while True:
            item = event(s)
            if isinstance(item, bytes):
                raise RuntimeError("audio was sent after cancel acknowledgement")
    except (socket.timeout, TimeoutError, EOFError):
        pass


def concurrent_client_check(host, port):
    first = connect(host, port)
    second = connect(host, port)
    first_id = "concurrent-inference"
    second_id = "concurrent-contender"
    send_json(first, {"type": "start", "turn_id": first_id})
    wait_turn_accepted(first, first_id)
    send_json(first, {
        "type": "text",
        "turn_id": first_id,
        "text": "This turn holds inference while a second client tries to start.\n\n",
    })
    wait_first_audio(first, first_id)

    send_json(second, {"type": "start", "turn_id": second_id})
    response = event(second)
    if not isinstance(response, dict) or response.get("type") != "error" or response.get("code") != "busy":
        raise RuntimeError(f"concurrent request did not receive busy: {response}")

    cancel_and_check_fence(first, first_id)
    send_json(second, {"type": "start", "turn_id": second_id})
    response = event(second)
    if not isinstance(response, dict) or response.get("type") != "turn_accepted":
        raise RuntimeError(f"busy turn ID was not reusable after admission released: {response}")
    cancel_and_check_fence(second, second_id)
    for connection in (first, second):
        send_frame(connection, 8, struct.pack("!H", 1000))
        connection.close()
    print("CONCURRENCY PASS active_inference=one competing_start=busy retry_same_id=accepted")


def disconnect_during_inference_check(host, port):
    active = connect(host, port)
    tid = "disconnect-active-inference"
    send_json(active, {"type": "start", "turn_id": tid})
    wait_turn_accepted(active, tid)
    send_json(active, {
        "type": "text",
        "turn_id": tid,
        "text": "Disconnect during active inference and verify recovery.\n\n",
    })
    wait_first_audio(active, tid)
    active.close()

    recovery = connect(host, port)
    recovery_id = "after-active-disconnect"
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        send_json(recovery, {"type": "start", "turn_id": recovery_id})
        response = event(recovery)
        if isinstance(response, dict) and response.get("type") == "turn_accepted":
            break
        if not isinstance(response, dict) or response.get("code") != "busy":
            raise RuntimeError(f"unexpected response during disconnect recovery: {response}")
        time.sleep(0.2)
    else:
        raise RuntimeError("inference admission did not recover after client disconnect")
    cancel_and_check_fence(recovery, recovery_id)
    send_frame(recovery, 8, struct.pack("!H", 1000))
    recovery.close()
    print("DISCONNECT_DURING_INFERENCE PASS admission_recovered=yes")


def process_rss_kib(pid):
    with open(f"/proc/{pid}/status", encoding="ascii") as status_file:
        for line in status_file:
            if line.startswith("VmRSS:"):
                return int(line.split()[1])
    raise RuntimeError(f"VmRSS missing from /proc/{pid}/status")


def output_backpressure_check(host, port, pid, limit, stall_seconds, log_file=None):
    # Keep the TCP receive window small and do not read response frames during
    # synthesis, allowing the server's async write to stall on the client.
    connection = connect(host, port, receive_buffer=1024)
    effective_receive_buffer = connection.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)
    tid = "output-pressure"
    send_json(connection, {"type": "start", "turn_id": tid})
    wait_turn_accepted(connection, tid)
    sentence = (
        "The weather is clear today, and I am checking that this service can "
        "stream a longer spoken response while the client is not reading audio. "
    )
    text = sentence * (10 if limit >= 1024 * 1024 else 1)
    send_json(connection, {
        "type": "text",
        "turn_id": tid,
        "text": text + "\n\n",
    })
    send_json(connection, {"type": "end", "turn_id": tid})

    baseline = process_rss_kib(pid)
    peak = baseline
    deadline = time.monotonic() + stall_seconds
    log_offset = os.path.getsize(log_file) if log_file else 0
    pressure_logged = False
    while time.monotonic() < deadline:
        peak = max(peak, process_rss_kib(pid))
        if log_file:
            try:
                with open(log_file, "rb") as log:
                    log.seek(log_offset)
                    new_text = log.read()
                    log_offset = log.tell()
                if b"sura-server output_backpressure" in new_text:
                    pressure_logged = True
                    break
            except FileNotFoundError:
                pass
        time.sleep(0.2)
    if log_file and not pressure_logged:
        raise RuntimeError("server did not log output_backpressure before the stall timeout")

    chunks = 0
    pressure_error = False
    read_deadline = time.monotonic() + 120
    while time.monotonic() < read_deadline:
        item = event(connection)
        if isinstance(item, bytes):
            chunks += 1
            if len(item) < 13 or item[:4] != b"SURA" or item[4] != 1:
                raise RuntimeError("invalid queued audio frame")
            continue
        if item.get("type") == "error" and item.get("code") == "output_backpressure":
            pressure_error = True
            break
        if item.get("type") == "turn_complete":
            raise RuntimeError("turn completed without output_backpressure")
        if item.get("type") == "error":
            raise RuntimeError(item)
    if not pressure_error:
        raise RuntimeError("no output_backpressure error within the receive timeout")

    peak = max(peak, process_rss_kib(pid))
    connection.settimeout(0.5)
    try:
        while True:
            item = event(connection)
            if isinstance(item, bytes):
                raise RuntimeError("audio arrived after output_backpressure")
    except (socket.timeout, TimeoutError, EOFError):
        pass

    recovery_id = "after-output-pressure"
    send_json(connection, {"type": "start", "turn_id": recovery_id})
    response = event(connection)
    if not isinstance(response, dict) or response.get("type") != "turn_accepted":
        raise RuntimeError(f"another turn was not admitted after output pressure: {response}")
    cancel_and_check_fence(connection, recovery_id)
    send_frame(connection, 8, struct.pack("!H", 1000))
    connection.close()

    delta_mib = (peak - baseline) / 1024
    final_rss = process_rss_kib(pid)
    if final_rss > peak + 16 * 1024:
        raise RuntimeError("server RSS continued growing after the output queue failure")
    print(
        f"OUTPUT_BACKPRESSURE PASS queued_limit={limit} bytes audio_frames_before_error={chunks} "
        f"rss_baseline={baseline // 1024}MiB rss_peak={peak // 1024}MiB "
        f"rss_delta={delta_mib:.1f}MiB rss_after={final_rss // 1024}MiB "
        f"receive_buffer={effective_receive_buffer} "
        f"subsequent_turn=accepted"
    )

def audio_check(host, port):
    s = connect(host, port)
    tid = "audio-accept"
    send_json(s, {"type":"start", "turn_id":tid}); wait_turn_accepted(s, tid)
    send_json(s, {"type":"text", "turn_id":tid, "text":"This is a focused server acceptance check. The server should stream valid audio frames."})
    send_json(s, {"type":"end", "turn_id":tid})
    started = time.monotonic()
    first = None
    chunks = 0
    samples = 0
    seq = 0
    while True:
        x = event(s)
        if isinstance(x, bytes):
            if len(x) < 13 or x[:4] != b"SURA" or x[4] != 1:
                raise RuntimeError("invalid audio frame header")
            idlen = struct.unpack("!H", x[5:7])[0]
            if x[11:11+idlen].decode() != tid:
                raise RuntimeError("wrong turn ID in audio frame")
            gotseq = struct.unpack("!I", x[7:11])[0]
            if gotseq != seq:
                raise RuntimeError(f"audio sequence {gotseq}, expected {seq}")
            pcm_bytes = len(x) - 11 - idlen
            if pcm_bytes <= 0 or pcm_bytes % 2:
                raise RuntimeError("invalid PCM payload length")
            seq += 1
            chunks += 1
            samples += pcm_bytes // 2
            if first is None:
                first = time.monotonic() - started
        elif x.get("type") == "turn_complete": break
        elif x.get("type") == "error": raise RuntimeError(x)
    send_frame(s, 8, struct.pack("!H", 1000)); s.close()
    if not chunks: raise RuntimeError("no generated audio frames")
    print(f"AUDIO PASS chunks={chunks} samples={samples} first_audio_s={first:.3f}")

def cancellation_and_input_pressure(host, port):
    s = connect(host, port)
    tid = "cancel-pressure"
    send_json(s, {"type":"start", "turn_id":tid}); wait_turn_accepted(s, tid)
    send_json(s, {"type":"text", "turn_id":tid, "text":("Please speak this sentence clearly. " * 100) + "\n\n"})
    # Keep adding bounded chunks while the worker is synthesizing the first paragraph.
    for _ in range(10):
        send_json(s, {"type":"text", "turn_id":tid, "text":"x"*16000})
    pressure = None
    while True:
        x = event(s)
        if isinstance(x, dict) and x.get("code") == "input_backpressure": pressure = x; break
        if isinstance(x, dict) and x.get("type") == "error": raise RuntimeError(x)
        if isinstance(x, dict) and x.get("type") == "turn_complete": break
    send_json(s, {"type":"cancel", "turn_id":tid})
    cancelled = False
    saw_after = False
    end_at = time.monotonic() + 120
    while time.monotonic() < end_at:
        x = event(s)
        if isinstance(x, bytes):
            if cancelled: saw_after = True
        elif x.get("type") == "cancelled": cancelled = True; break
        elif x.get("type") == "error" and x.get("code") == "cancel_failed": raise RuntimeError(x)
    if not cancelled:
        raise RuntimeError("no cancellation acknowledgement within 120s")
    s.settimeout(0.5)
    try:
        while True:
            x = event(s)
            if isinstance(x, bytes):
                saw_after = True
            elif x.get("type") == "cancelled": continue
            else: break
    except (socket.timeout, TimeoutError, EOFError): pass
    send_frame(s, 8, struct.pack("!H",1000)); s.close()
    if not pressure:
        raise RuntimeError("input backpressure was not reproduced")
    print("INPUT_BACKPRESSURE PASS")
    if saw_after:
        raise RuntimeError("audio was sent after cancel acknowledgement")
    print("CANCEL PASS acknowledged_after_output_fence=no_late_audio_observed")


def cancellation_after_audio(host, port):
    s = connect(host, port)
    tid = "cancel-after-audio"
    send_json(s, {"type": "start", "turn_id": tid})
    wait_turn_accepted(s, tid)
    send_json(s, {
        "type": "text",
        "turn_id": tid,
        "text": "This turn will be cancelled after its first audio chunk.\n\n",
    })

    while True:
        item = event(s)
        if isinstance(item, bytes):
            if item[:4] != b"SURA" or item[4] != 1:
                raise RuntimeError("invalid first audio frame")
            break
        if item.get("type") == "error":
            raise RuntimeError(item)
        if item.get("type") == "turn_complete":
            raise RuntimeError("turn completed without producing an audio frame")

    send_json(s, {"type": "cancel", "turn_id": tid})
    cancelled = False
    while True:
        item = event(s)
        if isinstance(item, bytes):
            if cancelled:
                raise RuntimeError("audio was sent after cancel acknowledgement")
        elif item.get("type") == "cancelled":
            cancelled = True
            break
        elif item.get("type") == "turn_complete":
            raise RuntimeError("turn completed before cancellation was acknowledged")
        elif item.get("type") == "error":
            raise RuntimeError(item)

    s.settimeout(0.5)
    try:
        while True:
            item = event(s)
            if isinstance(item, bytes):
                raise RuntimeError("audio was sent after cancel acknowledgement")
    except (socket.timeout, TimeoutError, EOFError):
        pass
    send_frame(s, 8, struct.pack("!H", 1000))
    s.close()
    print("CANCEL_AFTER_AUDIO PASS no_late_audio_observed")

def disconnect_check(host, port):
    s = connect(host, port)
    tid = "disconnect-check"
    send_json(s, {"type":"start", "turn_id":tid}); wait_turn_accepted(s, tid)
    send_json(s, {"type":"text", "turn_id":tid, "text":"A short disconnect cleanup check."})
    s.close(); time.sleep(0.5)
    other = connect(host, port)
    send_json(other, {"type":"start", "turn_id":"after-disconnect"})
    x = event(other)
    while isinstance(x, bytes):
        x = event(other)
    if x.get("type") not in ("turn_accepted", "error"):
        raise RuntimeError(f"unexpected response after disconnect: {x}")
    if x.get("type") == "error" and x.get("code") != "busy":
        raise RuntimeError(f"disconnect left server in an unexpected state: {x}")
    initial_start = x.get("type")
    if x.get("type") == "error":
        time.sleep(2)
        send_json(other, {"type":"start", "turn_id":"after-disconnect-retry"})
        x = event(other)
        while isinstance(x, bytes): x = event(other)
        if x.get("type") != "turn_accepted":
            raise RuntimeError(f"server did not recover after disconnect: {x}")
        next_id = "after-disconnect-retry"
    else:
        next_id = "after-disconnect"
    if x.get("type") == "turn_accepted":
        send_json(other, {"type":"cancel", "turn_id":next_id})
        while True:
            x = event(other)
            if isinstance(x, dict) and x.get("type") in ("cancelled", "turn_complete", "error"):
                break
    send_frame(other, 8, struct.pack("!H",1000)); other.close()
    print(f"DISCONNECT PASS initial_start={initial_start}")

def realtime_sample(host, port, index):
    """Time one accepted turn from start submission to the terminal event."""
    tid = f"quality-{index}"
    with connect(host, port) as connection:
        start = time.monotonic()
        send_json(connection, {"type": "start", "turn_id": tid, "delivery_mode": "realtime"})
        wait_turn_accepted(connection, tid)
        send_json(
            connection,
            {"type": "text", "turn_id": tid, "text": "This is a focused server acceptance check."},
        )
        send_json(connection, {"type": "end", "turn_id": tid})
        samples = 0
        sequence = 0
        while True:
            message = event(connection)
            if isinstance(message, bytes):
                received = time.monotonic()
                header = struct.pack("!4sBHI", b"SURA", 1, len(tid), sequence) + tid.encode()
                size = len(message) - len(header)
                if not message.startswith(header) or size <= 0 or size % 2:
                    raise RuntimeError("invalid realtime audio frame")
                if not samples:
                    first = received - start
                samples += size // 2
                sequence += 1
            elif message.get("type") == "error":
                raise RuntimeError(message)
            elif message.get("type") == "turn_complete":
                elapsed = time.monotonic() - start
                if message.get("turn_id") != tid or not samples:
                    raise RuntimeError("unexpected or empty realtime turn")
                send_frame(connection, 8, struct.pack("!H", 1000))
                return {
                    "turn_id": tid,
                    "first_audio_s": first,
                    "samples": samples,
                    "elapsed_s": elapsed,
                    "rtf": elapsed * 24000 / samples,
                }


def realtime_check(host, port, pid):
    rows = [realtime_sample(host, port, index) for index in range(3)]
    report = {"turns": rows, "turns_per_minute": 180 / sum(row["elapsed_s"] for row in rows)}
    if pid is not None:
        with open(f"/proc/{pid}/status", encoding="utf-8") as status:
            report["peak_rss_kib"] = next(
                int(line.split()[1]) for line in status if line.startswith("VmHWM:")
            )
    print(json.dumps(report, indent=2))


def seed_check(host, port):
    """Run against a ready server configured with SURA_SEED=41."""
    with connect(host, port) as s:
        for value in (None, True, "41", 1.5, -2, 2**63):
            send_json(s, {"type": "start", "turn_id": "seed-0", "seed": value})
            reply = event(s)
            if reply.get("code") != "invalid_message":
                raise RuntimeError(f"unexpected reply for seed {value!r}: {reply}")

        samples = []
        for index, value in enumerate((None, 42, 41, None, -1, 0, 2**63 - 1)):
            tid = f"seed-{index}"
            start = {"type": "start", "turn_id": tid, "delivery_mode": "realtime"}
            if value is not None:
                start["seed"] = value
            send_json(s, start)
            reply = event(s)
            expected = 41 if value is None else value
            if reply.get("type") != "turn_accepted" or reply.get("seed") != expected:
                raise RuntimeError(f"expected seed {expected}, received {reply}")
            if index >= 4:
                send_json(s, {"type": "cancel", "turn_id": tid})
                if event(s).get("type") != "cancelled":
                    raise RuntimeError(f"failed to cancel {tid}")
                continue
            send_json(s, {"type": "text", "turn_id": tid, "text": "Hello there."})
            send_json(s, {"type": "end", "turn_id": tid})
            pcm = bytearray()
            while True:
                frame = event(s)
                if isinstance(frame, bytes):
                    pcm.extend(frame[11 + len(tid):])
                elif frame.get("type") == "turn_complete" and pcm:
                    break
                else:
                    raise RuntimeError(f"unexpected event for {tid}: {frame}")
            samples.append(pcm)
        if not (samples[0] == samples[2] == samples[3] and samples[0] != samples[1]):
            raise RuntimeError("expected identical PCM for seed 41 and different PCM for 42")
        print("Seed validation, overrides, and PCM comparison passed")


def main():
    global HOST, PORT
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default=HOST)
    parser.add_argument("--port", default=PORT, type=int)
    checks = parser.add_mutually_exclusive_group()
    checks.add_argument("--only-cancel-after-audio", action="store_true")
    checks.add_argument("--only-realtime", action="store_true", help="measure three sequential realtime turns")
    checks.add_argument("--only-seed", action="store_true", help="compare PCM with SURA_SEED=41")
    checks.add_argument("--only-concurrency", action="store_true")
    checks.add_argument("--only-disconnect-during-inference", action="store_true")
    checks.add_argument("--only-output-backpressure", action="store_true")
    parser.add_argument("--pid", type=int, help="server PID for RSS sampling")
    parser.add_argument("--audio-queue-bytes", type=int, default=65536)
    parser.add_argument("--stall-seconds", type=float, default=480)
    parser.add_argument("--log-file", help="server stderr log file to detect queue overflow promptly")
    args = parser.parse_args()
    HOST, PORT = args.host, args.port
    if args.only_seed:
        seed_check(HOST, PORT)
    elif args.only_realtime:
        realtime_check(HOST, PORT, args.pid)
    elif args.only_cancel_after_audio:
        cancellation_after_audio(HOST, PORT)
    elif args.only_concurrency:
        concurrent_client_check(HOST, PORT)
    elif args.only_disconnect_during_inference:
        disconnect_during_inference_check(HOST, PORT)
    elif args.only_output_backpressure:
        if args.pid is None:
            parser.error("--pid is required with --only-output-backpressure")
        output_backpressure_check(
            HOST, PORT, args.pid, args.audio_queue_bytes, args.stall_seconds, args.log_file
        )
    else:
        audio_check(HOST, PORT)
        cancellation_and_input_pressure(HOST, PORT)
        cancellation_after_audio(HOST, PORT)
        concurrent_client_check(HOST, PORT)
        disconnect_during_inference_check(HOST, PORT)
        disconnect_check(HOST, PORT)


if __name__ == "__main__":
    main()
