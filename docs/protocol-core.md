# Transport-independent protocol core

This guide describes the C++ state component added for the protocol-core
phase. Project requirements and acceptance criteria remain authoritative in
the [main README](../README.md). The component is used by the local WebSocket
service; its separately documented wire format is in
[websocket-protocol.md](websocket-protocol.md).

## Scope

`ProtocolCore` is a per-connection state machine. It handles service
readiness, turn ID reuse, bounded text buffering, input end, cancellation
state, completion, and failure. Give all connection cores for one resident
model a shared `InferenceAdmission` to enforce one active inference across
those connections; its lock makes cross-connection admission safe when
handlers run on different threads. Calls on each individual `ProtocolCore`
must still be serialized. The component does not parse messages, own a socket,
resolve personas, invoke inference, or send audio.

## Turn flow

```text
loading --ready--> ready --start(id)--> active
                                      |  text* / take_text()
                                      |  end_input() --> input_ended
                                      |                  drain text --> complete()
                                      |  cancel() --> cancel_pending
                                      |                output fence --> cancelled
                                      |  failure() --> failed
```

Only one turn can be active per core, and a shared admission gate allows one
active turn across all connections using that gate. Completed IDs remain
reserved for the connection lifetime, preventing reuse. Once the configured
ID-history limit is reached, new turns are rejected rather than allowing
session memory to grow without bound. A busy `start` does not reserve the
rejected ID.

## Default limits

| Limit | Default | Meaning |
| --- | ---: | --- |
| Turn ID bytes | 128 | Maximum byte length accepted for one ID. The core does not validate UTF-8. |
| Text chunk bytes | 16 KiB | Maximum size accepted by one `append_text` call. |
| Pending text bytes | 64 KiB | Maximum queued, not-yet-consumed text. |
| Total text bytes per turn | 1 MiB | Cumulative limit, including text already consumed by the inference adapter. |
| Turn IDs per connection | 1,024 | Maximum accepted IDs retained to reject reuse. |

These are current core defaults. The local transport applies these bounds and
serializes wire-level errors. They are internal implementation limits and are
not independently configurable through the current CLI.

## Cancellation and output fencing

`request_cancel()` discards pending text and changes the turn to
`cancel_pending`. It does **not** acknowledge cancellation. The inference and
transport adapter may call `acknowledge_cancel_after_output_fence()` only after
queued and in-flight audio has been discarded or delivered and no more audio
can be sent for that turn. This preserves the README requirement that a
successful cancel acknowledgement is followed by no audio for that turn.

## Verification

The focused unit executable is `test-protocol-core`; run it with:

```sh
cmake -S . -B /tmp/sura-server-protocol -DCMAKE_BUILD_TYPE=Debug \
  -DSURA_ENABLE_BLAS=OFF -DBUILD_TESTING=ON
cmake --build /tmp/sura-server-protocol --target test-protocol-core --parallel
ctest --test-dir /tmp/sura-server-protocol -R "^protocol-core$" --output-on-failure
```

This test covers readiness gating, validation, busy and duplicate IDs, text
limits/draining, input closure, completion, and the cancellation output-fence
transition. It does not exercise qwentts inference, sockets, concurrent
turns under actual socket load, or binary audio framing. The test does verify
that two connection cores sharing a gate cannot both start inference and that
the second can be admitted after the first turn releases the gate.

Verified on 2026-12-18 with GNU 13.3.0: the CPU-only Debug configuration built
`sura-runtime`, `qwen-tts`, `test-abi-c`, and `test-protocol-core`; CTest passed
the protocol-core case (1/1), and the standalone ABI probe exited zero. No
model synthesis or backend matrix was run in this acceptance pass.
