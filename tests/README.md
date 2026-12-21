# `tests`

This directory contains focused automated checks for project-owned behavior.
It exists to validate small deterministic components without loading model
weights or requiring any user-supplied recordings.

- `test-protocol-core.cpp`: protocol bounds, lifecycle, and admission checks.

Build and run the test target as documented in
[`../docs/build-and-packaging.md`](../docs/build-and-packaging.md). Native
model-backed acceptance commands and their scope are in
[`../tools/README.md`](../tools/README.md).

Release checks use an always-active CHECK macro because some expressions
perform state transitions. The admission test covers maintenance exclusion,
owner validation and cancellation before and after the output fence. With
Python 3 available at configure time, server-loopback also starts a private
process with no models and checks CLI rejection, HTTP state, WebSocket upgrade
and clean shutdown. It ignores inherited SURA settings and the checkout's
environment file. Build all test executables and the server before CTest.

The initial CPU Release maintenance baseline passed these three tests using
`ctest --test-dir <build> --output-on-failure`.

The asset test copies only the licensed default WAV to a temporary directory.
It covers transcript precedence, cache identity, RVQ round trips, malformed
entries and truncated audio. The framing test checks byte order and clipping.
Both passed alongside the three baseline tests after extraction.

The runtime test exercises backend and scheduling configuration independently
and checks calls before initialization. The Release preset passed all six
tests. For diagnostics and coverage see the [quality guide](../docs/development/quality.md).

Admission also races two threads for inference and maintenance with a shared
start signal and holds the winning reservation through both joins. Loopback
checks CLI, environment and file precedence, credential exclusion from
metadata, protected routes, discovery, health and catalog responses.
