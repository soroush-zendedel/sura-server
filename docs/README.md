# Documentation map

This directory contains implementation guides, interface references,
investigations, plans, and measured results. Product requirements and
acceptance criteria remain authoritative in the [main README](../README.md).

## Work on the server

- [First build and contribution workflow](../CONTRIBUTING.md)
- [Source map](../src/README.md) and [turn diagrams](architecture/overview.md)
- [Code quality, API docs and debugging](development/quality.md)
- [Architecture decisions](decisions/README.md) and [dependency inventory](development/dependencies.md)
- [Maintenance plan and local verification](code-quality-and-maintainability-plan.md)
- [Rust server experiment](rust-server-experiment.md) — proposed scope, implementation steps and acceptance checks
- [Security and reporting](../SECURITY.md), [community expectations](../CODE_OF_CONDUCT.md) and [changes](../CHANGELOG.md)

## Use and operate the project

- [Interface reference](interface-reference.md): implemented CLI, runtime,
  HTTP endpoints, and configuration.
- [WebSocket protocol](websocket-protocol.md): messages, ordering, limits, and
  audio framing.
- [Real-time playback plan](realtime-playback-plan.md): status and acceptance
  for WebSocket playback and the WebRTC gateway prototype.
- [WebRTC gateway](webrtc-gateway.md): local browser playback setup and the
  adapter relationship to the existing WebSocket API.
- [Real-time playback buffering issue](realtime-playback-buffering-issue.md):
  problem statement, likely producer/consumer causes, required measurements,
  and constraints for choosing a fix.
- [Audio and message synchronization](audio-message-sync-plan.md): current
  playback-clock fix and long-term shared-clock rendering design.
- [Dialogue and real-time delivery modes](dialogue-delivery-mode-plan.md):
  proposed per-turn delivery policy, segment buffering, protocol decisions,
  bounds, and acceptance criteria.
- [Asset operations](asset-operations.md): models, persona files, transcripts,
  and conditioning cache behavior.
- [Build and packaging](build-and-packaging.md): dependencies, CMake targets,
  and Docker status.

## Understand implementation and constraints

- [Protocol core](protocol-core.md): transport-independent state and bounds.
- [qwentts capabilities](qwentts-capabilities.md): pinned engine API and
  verified limits.
- [Native resource audit](native-resource-audit.md): resource ownership and
  limits across the engine and service.
- [Performance review](performance-review.md): source-reviewed opportunities.
- [Optional performance controls](optional-performance-controls.md) and
  [streaming parallelism](streaming-parallelism-design.md): controls and
  implementation status for talker/codec execution.

## Plans, investigations, and measurements

- [Reference transcript echoing](reference-transcript-echoing-report.md):
  source trace and speaker-only versus ICL comparison.
- [Noticed observations](noticed-observations.md): user-reported operational
  observations, including CPU activity and live terminal output during
  playback checks.
- [Mid-turn profile switching](mid-turn-profile-switching-plan.md): status and
  remaining acceptance work.
- [Backend benchmarks](backend-benchmarks.md): measured results; commands are
  in [`../tools/README.md`](../tools/README.md).
- [Released binary backend capability audit](release-backend-capabilities.md):
  backend and execution modes present in the published Linux packages.
- Backend plans: [oneMKL](onemkl-backend-plan.md), [BLIS](blis-backend-plan.md),
  and [MCP integration](mcp-integration-plan.md).
- [Quick notes](quick-notes.md): short terminology explanations.

When a behavior is implemented, update the main README and
[interface reference](interface-reference.md) together. Keep proposals marked
as proposals and recorded user listening reports distinct from reproducible
checks.

- [Future Rust engine scopes](rust-engine-scopes.md) describes the two paused
  engine experiments and their acceptance boundaries.

- [First native source release](first-release.md) records scope, packaging and merge readiness.

- [Linux first-run configuration](linux-launcher.md) covers short asset paths, overrides and saved setup.
