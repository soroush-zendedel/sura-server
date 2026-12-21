# Architecture decision records

The [README](../../README.md) is authoritative. These records explain
existing choices and tradeoffs. See the [architecture guide](../architecture/overview.md)
for execution details. Add a numbered record for a consequential change.
Include status, problem, choice, alternatives, consequences and evidence.
Link a replacement when a previous decision is superseded.

## 001 Native CPU inference

**Accepted.** Model initialization and inference need predictable ownership
and a small runtime. Link the pinned qwentts C API from a C++17 adapter.
This keeps playback, integrations and Python tools outside the server.
An additional inference process would add a transfer boundary. Keeping a
resident native context requires explicit lifetime and serialization.
See the [capability review](../qwentts-capabilities.md).

## 002 Private WebSocket transport

**Accepted.** Control events and ordered binary audio share a persistent
connection. Explicit IDs let a client correlate errors and terminal events.
Independent HTTP requests would need a separate way to route cancellation
and partial output. The shared stream requires bounded queues and ordered
writes. See [protocol framing](../websocket-protocol.md).

## 003 One inference admission per model

**Accepted.** Multiple network sessions share one resident context. Reject
competing starts as busy and keep the rejected ID reusable. Queueing turns
would increase waiting time and require another cancellation policy.
Maintenance also takes this gate. Admission remains held while cancellation
is pending. See the [admission test](../../tests/test-admission.cpp).

## 004 Bounded audio and explicit delivery modes

**Accepted.** Dialogue clients need complete segment metadata. Realtime
clients need early chunks. Keep both paths behind one wire format. Buffering
a whole turn would increase peak memory and delay playback. Per-segment
and session limits mean slow consumers can terminate a turn. See the
[dialogue plan](../dialogue-delivery-mode-plan.md) and
[framing test](../../tests/test-framing.cpp).

## 005 Cached voice conditioning

**Accepted.** Reuse validated conditioning when reference and model identity
match. Re-extracting every profile on each startup costs CPU time. Persistence
adds invalidation and privacy responsibilities. Keep extracted files private
and test corruption handling. See [asset operations](../asset-operations.md).

## 006 Physical cores and scheduling

**Product requirement with open verification.** Use available physical cores
and respect container limits. Counting logical processors can oversubscribe
SMT siblings. Keep backend and overlap choices separate. The adapter passes
zero counts through to the engine for automatic selection. Automatic selection
under every quota and cpuset still needs evidence. Record explicit affinity
for reproducible tests. See [measurements](../backend-benchmarks.md).
