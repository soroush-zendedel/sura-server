# Code quality and debugging

Follow the [README](../../README.md) for product criteria and
[CONTRIBUTING](../../CONTRIBUTING.md) for prerequisites. Run commands from
the project root. Developer tools are optional and stay outside the server.

## Local checks

Install Doxygen, ShellCheck and Python venv support using your system
package manager. Use the same LLVM 18.1.8 tools as CI. Install before
configuring so CMake discovers the optional targets.

```sh
python3 -m venv build/quality
. build/quality/bin/activate
python3 -m pip install -r tools/requirements-quality.txt
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
cmake --build --preset debug --target format-check lint docs
ruff check tools/*.py tests/*.py
shellcheck tools/*.sh
python3 tools/check-doc-links.py
pymarkdown -d MD013 scan CONTRIBUTING.md SECURITY.md docs/architecture docs/development docs/decisions
```

Open `build/debug/api/html/index.html` for the C++ reference. Doxygen reads
public headers and treats documentation warnings as errors. Use the
[interface reference](../interface-reference.md) for the network service.

Use `cmake --build --preset debug --target format` to rewrite **all**
project C++ files under src, include and tests. For one file use
`clang-format -i src/main.cpp`. Review the diff before committing.
CI additionally runs Hadolint on the placeholder Dockerfile and enables
BLAS for its Release build.
The lint target needs a compilation database and testing enabled.
Clang-Tidy checks a focused set of correctness and performance rules.
Ruff checks Python syntax and common invalid names. The link checker
validates inline relative file links in project Markdown tracked or visible
to Git. It skips generated benchmark outputs, remote URLs and fragments.

## Working conventions

- Use C++17, four spaces, PascalCase types, snake_case functions and locals,
  trailing underscores for private state and names such as `kMaxConnections`
  for constants. Give counts explicit units such as bytes, frames or samples.
- Keep internal headers beside their implementation. Add public headers only
  for interfaces that callers should depend on. Prefer RAII and values.
  Use shared ownership when posted work actually extends a lifetime.
- Give public APIs Doxygen comments. Explain ordering, ownership, failure,
  lock scope and blocking behavior where they affect the caller. For an
  unresolved TODO include a reason and a way to verify completion.
- Keep socket and protocol mutations on the session strand. Reserve output
  space before posting frames. Release the reservation on every discard path.
  Preserve the output fence. See the [turn trace](../architecture/overview.md).
- Put tests in tests and reusable developer commands in tools. Exercise
  both success and failure. Use CHECK for expressions with side effects.
  Avoid sleeps for synchronization when an event can establish readiness.
- Preserve the engine snapshot and separate backend selection from execution
  mode. Measure changes to copies, buffering or concurrency with real audio.

## Diagnostic builds

Replace `debug` in the configure, build and test commands with one preset.
Each uses an independent ignored directory and two build jobs by default.
Use `-j1` on small hosts. Instrumentation applies to project targets only.

| Preset | Use |
| --- | --- |
| debug | Source stepping and the compilation database |
| release | Optimized CPU baseline and live checks |
| asan | Invalid memory access and lifetime mistakes |
| ubsan | Undefined operations with fail-fast diagnostics |
| tsan | Race detection on compatible hosts |
| coverage | GCC coverage counters for model-free CTest |
| profile | RelWithDebInfo with frame pointers |

For a fast protocol-only iteration after configuration run

```sh
cmake --build --preset debug --target test-protocol-core test-admission
ctest --preset debug -R '^(protocol-core|admission)$'
```

Install gcovr for an HTML report. Start with a fresh coverage directory
when comparing runs because counters accumulate between invocations.

```sh
cmake --preset coverage
cmake --build --preset coverage
ctest --preset coverage
gcovr --root . --filter src/ --filter include/ --print-summary --html-details build/coverage/report.html build/coverage
```

## Debug a failure

1. Save the commit from `git rev-parse HEAD`, compiler version and preset.
   Use `ctest --preset debug -V -R server-loopback` for the local process
   transcript. Keep model logs and private settings out of reports.
2. If the listener is alive but unready, check the selected model pair,
   required neutral WAV and catalog. Startup never fetches missing weights.
3. For an ordering problem break at `Session::handle_json`,
   `Session::worker_finished` and `Session::maybe_finish_cancel`. Track one
   turn ID through the [event reference](../websocket-protocol.md). A busy
   response may indicate maintenance or another admitted turn.
4. For latency, use the [realtime probe](../../tools/README.md) on an idle
   host. Separate time to first audio from total generation time. Profile
   the same workload with the profile preset and a local CPU profiler.
   Sanitizer builds are unsuitable for comparing performance.
5. If a sanitizer exits before main with an unexpected memory mapping,
   report the toolchain and host limitation. Use a compatible runner without
   changing host protections. Such a run provides no race evidence.

## ThreadSanitizer on Ubuntu 24.04

If GCC ThreadSanitizer aborts before main with an unexpected memory mapping,
try Clang 20 with matching compiler-rt. The [maintenance record](../code-quality-and-maintainability-plan.md)
covers the local comparison. With the Ubuntu packages `clang-20` and
`libclang-rt-20-dev` available, use a separate build directory so CMake
keeps the existing GCC configuration intact.

```sh
CC=clang-20 CXX=clang++-20 cmake --preset tsan -B build/tsan-clang20
cmake --build build/tsan-clang20 -j 4
ctest --test-dir build/tsan-clang20 --output-on-failure
ctest --test-dir build/tsan-clang20 -R '^admission$' --repeat until-fail:10
```

### Live inference with ThreadSanitizer

The normal preset instruments project targets. For live weights, build the
native engine and ggml with the same sanitizer. The following adds flags to
all Release C and C++ translation units in a separate diagnostic build.

```sh
CC=clang-20 CXX=clang++-20 cmake --preset tsan -B build/tsan-live \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_FLAGS_RELEASE='-O2 -g1 -DNDEBUG -fsanitize=thread' \
  -DCMAKE_CXX_FLAGS_RELEASE='-O2 -g1 -DNDEBUG -fsanitize=thread'
cmake --build build/tsan-live --target sura-server -j4
```

Use the [local server setup](../build-and-packaging.md) with the resulting
binary and a private loopback port. Set `TSAN_OPTIONS=halt_on_error=1:exitcode=66`
for the server process. Use only a licensed test profile. Run the
[realtime probe](../../tools/README.md#realtime-regression-probe) separately.
Allow extra time and memory. Inspect stderr and the server exit status even
if the client reports a disconnect.

A partially instrumented live run reported concurrent memcpy calls in
`ggml_compute_forward_mul_mat` during voice conditioning. The
[ggml CPU barrier](../../third_party/qwentts.cpp/ggml/src/ggml-cpu/ggml-cpu.c)
uses a sanitizer-aware atomic operation when compiled with TSan. The
project-only preset cannot observe those internal synchronization operations.
Recheck such reports with the full build before attributing them to a defect.
