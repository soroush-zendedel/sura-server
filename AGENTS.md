# `sura-server` documentation scope

This directory is the standalone project area for `sura-server`, the planned
CPU Qwen inference service. Its `README.md` is the single source of truth for
the architecture, current Sura feature parity, protocol, implementation phases,
and acceptance criteria. Additional how-to guides may live in `docs/` and must
link back to the README for project requirements. The service is a
separate C++ Docker application built around the existing `qwentts.cpp`
inference engine. The client application remains `sura`.

## Product boundary

- `sura-server` owns Qwen model loading, persona conditioning, inference turns,
  generated audio, and its private WebSocket protocol.
- `sura` connects to an explicitly configured server endpoint and owns
  host-dependent playback, saving, forwarding, and integrations.
- Keep `qwentts.cpp` unchanged in the initial server implementation unless
  source/API inspection proves a required feature cannot be implemented
  around its existing public API. Record proposed engine changes for review.
- Keep the server CPU-only. Do not add GPU/Vulkan/CUDA or unrelated model
  formats/backends to this project scope.
- Treat runtime efficiency as a product goal. This C++ migration replaces the
  prior Python/NumPy/package-based runtime, so do not reintroduce Python or
  NumPy into the server's runtime path. Preserve the native `qwentts.cpp` path
  and avoid unnecessary audio copies, allocations, serialization, and queueing.
- For CPU inference, use physical cores and exclude simultaneous
  multithreading (SMT/hyperthread) siblings. Do not equate logical CPU count
  with the desired inference thread count. Resolve physical cores from the
  CPUs actually available to the process, including Docker cpuset/quota limits;
  provide an explicit override and report the selected physical CPU set/count.
- Measure end-to-end first-audio latency, real-time factor, throughput under
  the documented concurrency policy, and peak memory on recorded hardware and
  settings. Compare against the same-model Sura baseline where available;
  optimize measured bottlenecks and record any tradeoffs rather than assuming
  that C++ alone guarantees better performance.
- Keep CPU thread counts and buffering bounded/configurable. Avoid oversubscribing
  CPU threads across concurrent turns, and preserve output correctness and
  cancellation guarantees when changing performance-sensitive code.
- Keep the server endpoint private to the Docker network by default. Never
  assume unauthenticated access is safe outside that boundary.

## Runtime and protocol requirements

- Model and persona assets live under documented container paths and persist
  through Docker named volumes. Do not require bind mounts for the normal
  experience; users may choose them for direct host access.
- Load a compatible bundled model when available. Model downloads must be
  explicit, pinned, validated, and stored persistently; ordinary startup must
  not unexpectedly download large weights.
- Use explicit turn IDs and bounded input/output queues. Document message
  ordering, audio format, concurrency, readiness, errors, and disconnects.
- Verify the pinned `qwentts.cpp` API before documenting streaming or
  cancellation guarantees. Do not claim native cancellation unless it is
  confirmed by source inspection and a focused runtime check. If cancellation
  only discards output after native inference returns, state that limit.
- Preserve the licensed bundled default persona and keep personal/local voice
  recordings out of public source and images unless explicitly selected.

## Documentation rules

- Keep product requirements and acceptance criteria in `README.md`. Put
  procedural guides in `docs/`, link them from `README.md`, and state which
  document is authoritative for each topic.
- Mark undecided behavior as open. Do not present example names, ports, paths,
  API fields, or download commands as supported until implemented and verified.
- When implementation adds or changes user-visible configuration, protocol,
  CLI, or Docker behavior, update the main README and
  `docs/interface-reference.md` in the same work.
- Record focused verification commands and results in the relevant server
  documentation. Preserve the difference between reproducible checks and
  user-reported live checks.
- Keep user-facing requirements and supported behavior in `README.md`,
  interface details in `docs/interface-reference.md`, procedures and plans in
  `docs/`, benchmark comparisons in `docs/backend-benchmarks.md`, portable run
  summaries and artifact inventories in `benchmarks/runs/`, and
  benchmark command usage in `tools/README.md`. Link each guide from the main
  README when users need it.
- In benchmark code and reports, keep backend selection (CPU, OpenBLAS,
  oneMKL, BLIS) separate from execution mode (overlap or serialized). Require
  an explicit backend selector for matrix runs, run only the requested
  backend, and do not rerun already completed backends unless inputs, build,
  or measurement method intentionally changed. Preserve existing output and
  resume only the selected backend's incomplete runs.

## Working rules

- This directory is intended to develop independently. Do not import or copy
  runtime behavior through dependencies on the parent Sura Python package.
- Observe repository-wide rules from the root `AGENTS.md` when working inside
  this checkout; this project's requirements and acceptance criteria live in
  its own `README.md`.
- Inspect Git status and preserve existing changes. Do not stage or commit;
  the user owns commits.
- Work one documented phase at a time and leave changes reviewable.
- Do not add model weights, user recordings, virtual environments, compiled
  outputs, caches, or local paths to source artifacts.
- Keep release publication subject to the root release contract.
