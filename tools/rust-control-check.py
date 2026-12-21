#!/usr/bin/env python3
"""Exercise Rust turn control on a ready local experimental server."""
import argparse
import json
from pathlib import Path
import runpy
import time

api = runpy.run_path(str(Path(__file__).with_name("websocket-acceptance.py")))
send = api["send_json"]
event = api["event"]


def start(s, tid):
    send(s, {"type": "start", "turn_id": tid, "delivery_mode": "realtime", "seed": 42})
    return event(s)


def accepted(s, tid):
    value = start(s, tid)
    assert value["type"] == "turn_accepted", value


def cancel(s, tid):
    before = time.monotonic()
    send(s, {"type": "cancel", "turn_id": tid})
    while True:
        value = event(s)
        if isinstance(value, bytes):
            continue
        assert value == {"type": "cancelled", "turn_id": tid}, value
        return time.monotonic() - before


def complete(s, tid):
    accepted(s, tid)
    send(s, {"type": "text", "turn_id": tid, "text": "Hello there."})
    send(s, {"type": "end", "turn_id": tid})
    frames = 0
    while True:
        value = event(s)
        if isinstance(value, bytes):
            length = int.from_bytes(value[5:7], "big")
            assert value[11:11 + length].decode() == tid, "audio crossed cancellation fence"
            frames += 1
        else:
            assert value == {"type": "turn_complete", "turn_id": tid}, value
            assert frames
            return


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, required=True)
    args = parser.parse_args()
    connect = lambda: api["connect"]("127.0.0.1", args.port)
    with connect() as a, connect() as b:
        accepted(a, "bounded")
        for _ in range(3):
            send(a, {"type": "text", "turn_id": "bounded", "text": "x" * 16384})
        send(a, {"type": "text", "turn_id": "bounded", "text": "overflow"})
        assert event(a)["code"] == "input_backpressure"
        assert start(b, "retry")["code"] == "busy"
        idle_cancel = cancel(a, "bounded")
        accepted(b, "retry")
        cancel(b, "retry")
        accepted(a, "prefill")
        send(a, {"type": "text", "turn_id": "prefill", "text": "Please speak this sentence clearly. " * 80})
        send(a, {"type": "end", "turn_id": "prefill"})
        time.sleep(.15)
        prefill_cancel = cancel(a, "prefill")
        complete(a, "after-prefill")
        accepted(a, "audio")
        send(a, {"type": "text", "turn_id": "audio", "text": "Please speak this sentence clearly. " * 8})
        send(a, {"type": "end", "turn_id": "audio"})
        assert isinstance(event(a), bytes)
        audio_cancel = cancel(a, "audio")
        complete(a, "after-audio")
        accepted(a, "disconnect")
        send(a, {"type": "text", "turn_id": "disconnect", "text": "Please speak this sentence clearly. " * 80})
        send(a, {"type": "end", "turn_id": "disconnect"})
        a.close()
        deadline = time.monotonic() + 120
        while True:
            result = start(b, "recovery")
            if result["type"] == "turn_accepted":
                break
            assert result["code"] == "busy", result
            assert time.monotonic() < deadline, "admission did not recover"
            time.sleep(.05)
        cancel(b, "recovery")
        complete(b, "after-disconnect")
    print(json.dumps({"idle_cancel_s": idle_cancel, "prefill_cancel_s": prefill_cancel,
                      "after_audio_cancel_s": audio_cancel, "recovery": "passed"}, indent=2))


if __name__ == "__main__":
    main()
