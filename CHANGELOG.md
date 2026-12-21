# Changelog

## Unreleased

- Prepared CPU and OpenBLAS Linux archive and Debian package variants. The
  OpenBLAS archive carries its runtime; its Debian package depends on Ubuntu's
  `libopenblas0-pthread` package and selects BLAS by default.
- Added the `v0.2.0` release title `yalda-midnight` to the tag workflow.

## v0.1.2

- Added a Debian amd64 package to Linux releases, with offline bundled persona
  resolution and apt-managed installation and removal.

## v0.1.1

- Added a user uninstaller with explicit, confirmed options for removing
  configured models and personas.

## v0.1.0-yalda.1 — yalda prerelease

- Added a verified Linux x86_64 release archive and tag-triggered GitHub
  release workflow. The archive bundles the launcher, installer, non-glibc
  runtime libraries, licenses and offline default persona; model weights stay
  separate.

- Added Linux per-user installation, offline default persona provisioning,
  short model/persona paths, first-run setup, explicit pinned model download,
  configurable seed, and cache/configuration maintenance flags.

- Added configurable synthesis seeds through `SURA_SEED` and WebSocket starts.
- Added GCC/Clang build presets and recorded controlled compiler comparisons.
- Organized historical benchmark metadata and local portable audio bundles.
- Added Apache-2.0 project licensing, separate distribution notices and a
  native source-preview export workflow. Docker remains planned.
- Preserved the Rust server experiment separately while C++ development continues.

- Split server startup, configuration, persona handling, audio framing,
  HTTP, WebSocket controls and inference work into separate C++ files.
- Added model-free tests, including Release protocol checks and loopback
  readiness. Added development presets, static checks and API documentation.
- Added contributor guidance and architecture diagrams. See the
  [maintenance record](docs/code-quality-and-maintainability-plan.md) for
  verification scope and limitations.
