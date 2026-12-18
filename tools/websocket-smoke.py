#!/usr/bin/env python3
"""Check the local sura-server WebSocket handshake and readiness response."""

import argparse
import base64
import json
import os
import socket
import struct


def read_exact(connection, count):
    data = bytearray()
    while len(data) < count:
        part = connection.recv(count - len(data))
        if not part:
            raise RuntimeError("server disconnected during the WebSocket exchange")
        data.extend(part)
    return bytes(data)


def send_frame(connection, opcode, payload):
    payload = payload if isinstance(payload, bytes) else payload.encode("utf-8")
    mask = os.urandom(4)
    length = len(payload)
    header = bytearray((0x80 | opcode, 0x80 | min(length, 127)))
    if length >= 126:
        header[1] = 0x80 | (126 if length <= 0xFFFF else 127)
        header.extend(struct.pack("!H" if length <= 0xFFFF else "!Q", length))
    connection.sendall(header + mask + bytes(value ^ mask[i & 3] for i, value in enumerate(payload)))


def receive_frame(connection):
    first, second = read_exact(connection, 2)
    length = second & 0x7F
    if length == 126:
        length = struct.unpack("!H", read_exact(connection, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", read_exact(connection, 8))[0]
    return first & 0x0F, read_exact(connection, length)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1129)
    parser.add_argument("--path", default="/v1/tts")
    args = parser.parse_args()
    with socket.create_connection((args.host, args.port), timeout=5) as connection:
        connection.settimeout(5)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        host = f"{args.host}:{args.port}"
        request = (
            f"GET {args.path} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Protocol: sura.tts.v1\r\n\r\n"
        )
        connection.sendall(request.encode("ascii"))
        headers = bytearray()
        while not headers.endswith(b"\r\n\r\n"):
            headers.extend(read_exact(connection, 1))
        if b"101 Switching Protocols" not in headers:
            raise RuntimeError(f"WebSocket upgrade failed: {headers.decode(errors='replace')}")
        if b"Sec-WebSocket-Protocol: sura.tts.v1" not in headers:
            raise RuntimeError("server did not select the sura.tts.v1 subprotocol")

        opcode, payload = receive_frame(connection)
        event = json.loads(payload.decode("utf-8"))
        if opcode != 1 or event.get("protocol_version") != 1:
            raise RuntimeError(f"unexpected initial event: {event}")
        if event.get("type") == "not_ready":
            print("WebSocket v1 handshake passed; service reports not_ready")
            return
        if event.get("type") != "ready" or event.get("sample_rate") != 24000 or event.get("encoding") != "s16le":
            raise RuntimeError(f"unexpected readiness event: {event}")

        send_frame(connection, 1, json.dumps({"type": "start", "turn_id": ""}))
        opcode, payload = receive_frame(connection)
        event = json.loads(payload.decode("utf-8"))
        if opcode != 1 or event.get("type") != "error" or event.get("code") != "invalid":
            raise RuntimeError(f"unexpected validation response: {event}")
        send_frame(connection, 8, struct.pack("!H", 1000))
        print("WebSocket v1 handshake, ready event, and control validation passed")


if __name__ == "__main__":
    main()
