#!/usr/bin/env python3
"""Check the Rust milestone-2 server running with SURA_SEED=41."""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import struct
import wave

api = runpy.run_path(str(Path(__file__).with_name("websocket-acceptance.py")))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=False)
    results = []
    with api["connect"]("127.0.0.1", args.port) as connection:
        send = lambda value: api["send_json"](connection, value)
        event = lambda: api["event"](connection)
        for fields in ({"seed": True}, {"seed": -2}, {"seed": "41"},
                       {"delivery_mode": "dialogue"}, {"persona_id": "missing"}):
            send({"type": "start", "turn_id": "first", "delivery_mode": "realtime", **fields})
            assert event()["code"] == "invalid_message"
        audio = []
        for index, seed in enumerate((41, None, 42)):
            tid = f"rust-{index}"
            start = {"type": "start", "turn_id": tid, "delivery_mode": "realtime"}
            if seed is not None:
                start["seed"] = seed
            send(start)
            accepted = event()
            assert accepted["type"] == "turn_accepted", accepted
            assert accepted["seed"] == (41 if seed is None else seed), accepted
            send({"type": "text", "turn_id": tid, "text": "Hello "})
            send({"type": "text", "turn_id": tid, "text": "there."})
            send({"type": "end", "turn_id": tid})
            pcm = bytearray()
            sequence = 0
            while True:
                frame = event()
                if isinstance(frame, dict):
                    assert frame == {"type": "turn_complete", "turn_id": tid}, frame
                    break
                assert frame[:5] == b"SURA\x01"
                idlen, number = struct.unpack("!HI", frame[5:11])
                assert frame[11:11 + idlen].decode() == tid
                assert number == sequence
                data = frame[11 + idlen:]
                assert data and len(data) % 2 == 0
                pcm.extend(data)
                sequence += 1
            assert pcm
            with wave.open(str(args.output_dir / f"{tid}.wav"), "wb") as output:
                output.setparams((1, 2, 24000, 0, "NONE", "not compressed"))
                output.writeframes(pcm)
            audio.append(pcm)
            results.append({"turn_id": tid, "seed": accepted["seed"], "samples": len(pcm) // 2,
                            "frames": sequence, "sha256": hashlib.sha256(pcm).hexdigest()})
        assert audio[0] == audio[1], "seed override and inherited seed differ"
        assert audio[0] != audio[2], "different seed produced identical audio"
        send({"type": "start", "turn_id": "rust-0", "delivery_mode": "realtime"})
        assert event()["code"] == "duplicate_turn"
    report = json.dumps(results, indent=2)
    (args.output_dir / "results.json").write_text(report + "\n")
    print(report)


if __name__ == "__main__":
    main()
