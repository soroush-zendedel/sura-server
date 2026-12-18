# `tests`

This directory contains focused automated checks for project-owned behavior.
It exists to validate small deterministic components without loading model
weights or requiring persona recordings.

- `test-protocol-core.cpp`: protocol bounds, lifecycle, and admission checks.

Build and run the test target as documented in
[`../docs/build-and-packaging.md`](../docs/build-and-packaging.md). Native
model-backed acceptance commands and their scope are in
[`../tools/README.md`](../tools/README.md).
