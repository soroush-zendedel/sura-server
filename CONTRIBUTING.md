# Contributing to sura-server

The [README](README.md) defines supported behavior, scope and acceptance.
Start with the [source map](src/README.md) to locate a change. The project is
a standalone Linux C++17 service. No parent Python package is required.

## First build

On Ubuntu 24.04, install the compiler, CMake, Ninja, Boost.System and
Boost.JSON. Python 3 enables the loopback integration test.

```sh
sudo apt install build-essential cmake ninja-build libboost-system-dev libboost-json-dev python3
cmake --preset release
cmake --build --preset release
ctest --preset release
build/release/sura-server --help
```

Use the [GCC or Clang presets](docs/build-and-packaging.md#choose-gcc-or-clang)
to build and test with a specific compiler.

All six checks run without weights or downloads. The asset test uses the
bundled licensed neutral WAV. Presets intentionally disable optional BLAS for
a portable CPU baseline. The [standard build](docs/build-and-packaging.md)
keeps the existing BLAS default. Build outside the preset directories for
custom configurations.

## Make a change

1. Read the [architecture](docs/architecture/overview.md) and the relevant
   [interface](docs/interface-reference.md). Reproduce the issue or describe
   the intended result. Add a focused regression test.
2. Follow the [coding guide](docs/development/quality.md). Keep mechanical
   edits separate from behavior changes. Leave vendored code untouched.
3. Build, run the focused test, then run CTest. For streaming changes, include
   the relevant [live acceptance checks](tools/README.md). State which tests
   need models, special hardware or a running server.
4. Update requirements and the interface reference together for any CLI,
   protocol, configuration or Docker change. Link new guides from the README
   and [documentation map](docs/README.md). Record significant choices in
   [decision records](docs/decisions/README.md).
5. Review the diff and untracked files. Keep credentials, generated files,
   personal voices, model weights, machine-specific paths and local caches
   out of patches. Follow the [security guide](SECURITY.md) for private reports.

Include observed behavior, test results and limitations in the pull request.
For performance changes include the CPU set, model, backend, execution mode,
thread counts, frame width and before/after measurements. Use the existing
[benchmark procedures](tools/README.md). Resume only incomplete selected
backend runs. Do not mix backend and scheduling changes in a comparison.
