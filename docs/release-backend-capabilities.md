# Released binary backend capability audit

This report checks the Linux amd64 binary published in
[`v0.1.2`](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.1.2).
The README defines supported product behavior; this file records the package
inspection and build configuration behind the backend claim.

## Result

The release contains **one inference backend: CPU**. It supports two execution
modes for talker and codec work:

| Backend | Execution mode | In v0.1.2 package? | Notes |
| --- | --- | --- | --- |
| CPU | Overlap | Yes | Default. Talker generation and codec decoding can run concurrently. |
| CPU | Serialized | Yes | Codec execution is synchronous with talker generation. |
| OpenBLAS | Overlap or serialized | No | Host benchmark build exists; needs a separate packaged build configured with OpenBLAS. |
| oneMKL | Overlap or serialized | No | Host model-backed checks exist; needs a separate packaged build configured for Intel oneMKL. |
| BLIS | Overlap or serialized | No | Experimental host build and benchmarks exist; packaging and thread-policy review remain open. |

Overlap and serialized are execution modes, not additional math backends.
OpenBLAS, oneMKL, and BLIS are alternative build-time vendors for the generic
BLAS backend; one executable does not switch among those vendors at runtime.
The server's selectors are `cpu` and `blas`. The broader `mkl` and `blis`
aliases documented for the development `qwen-tts` CLI do not add server
selectors.

## Evidence

The `v0.1.2` tag workflow packages from the `release-gcc` CMake preset. That
preset inherits `SURA_ENABLE_BLAS=false`; the release job does not override it
or install a BLAS development package. The separate native CI matrix enables
OpenBLAS for one test build, but it does not use that build to create release
assets.

I downloaded the published Debian package and checked it on 2026-12-22:

- `dpkg-deb -f` reports package `sura-server`, version `0.1.2`, architecture
  `amd64`, and no OpenBLAS, oneMKL, or BLIS dependency.
- The package's `ldd` output resolves the bundled Boost JSON and ggml shared
  libraries plus `libgomp`; it contains no BLAS library.
- The binary runs `--help`. Its usage text lists the general `cpu|blas`
  option, but that text is not proof BLAS is compiled in. The server reports
  available backends from the build-time `SURA_SERVER_HAS_BLAS` setting.
- The Debian asset's published SHA-256 sidecar matched the downloaded package.

The tagged preset, release workflow, package dependency list, and source code
provide reproducible evidence for the build capability. No model-backed
inference was run as part of this package inspection.

## Host libraries and packaging implications

The published package declares `libc6 (>= 2.39)`, `libstdc++6`, `libgcc-s1`,
`bash`, `coreutils`, `util-linux`, and `curl`. The package bundles the
non-glibc runtime libraries discovered by `ldd`, so an end user does not need
to install OpenBLAS for this CPU-only binary.

An OpenBLAS release build would need the development package in the build
environment and explicit CMake settings such as
`-DSURA_ENABLE_BLAS=ON -DGGML_BLAS_VENDOR=OpenBLAS`. The package tool is
designed to collect non-glibc shared libraries from the built executable, but
an OpenBLAS release still needs its own packaging and runtime smoke check. The
same applies to oneMKL and BLIS, with their own build environments and
licensing/runtime checks. A regular developer build and model-free CI run are
not enough to claim a distributable backend asset.

## Prepared `v0.2.0` backend packages

The planned tag is `v0.2.0` and the requested GitHub release title is
`yalda-midnight`. The workflow now maps exactly that tag to the requested title.
No tag or release has been created; these changes remain subject to review and
the user's commit.

The release workflow prepares four backend assets plus a checksum for each:

- CPU tar archive and CPU `.deb` named with the `sura-server` package.
- OpenBLAS tar archive with the OpenBLAS shared library bundled.
- OpenBLAS `.deb` named `sura-server-openblas`, depending on Ubuntu's
  `libopenblas0-pthread` package.

The Debian package flavors conflict and replace one another because both own
`/usr/bin/sura-server`. Each package writes its Debian package name into its
marker so `sura-server --uninstall` gives the correct `apt remove` command.
The OpenBLAS launcher defaults to the `blas` backend unless `SURA_BACKEND` is
set in the process environment or saved configuration; an explicit
`--backend cpu` also overrides that default.

Local focused verification on Ubuntu 24.04:

- Configured independent GCC Release build trees using the `release-gcc` and
  new `release-openblas` presets. The CPU build used
  `SURA_ENABLE_BLAS=OFF`; the OpenBLAS preset uses `SURA_ENABLE_BLAS=ON` and
  `GGML_BLAS_VENDOR=OpenBLAS`. CMake found OpenBLAS 0.3.26.
- All six CTest checks passed for each build.
- Built both package flavors with `tools/package-linux-release.sh`. The CPU
  archive and `.deb` passed launcher, installer, checksum and offline-persona
  checks. The OpenBLAS archive passed the same checks and includes
  `libopenblas.so.0`; its `.deb` omits that library, declares
  `libopenblas0-pthread`, resolves the host library, and passes launcher and
  install checks.
- Installed the local OpenBLAS `.deb` in a clean Ubuntu 24.04 Docker
  container using `apt install ./sura-server-openblas_0.2.0_amd64.deb`. APT
  fetched `libopenblas0-pthread` from Ubuntu's Universe repository and its
  runtime dependencies. `sura-server --help` ran, and `ldd` resolved
  `libopenblas.so.0` from `/usr/lib/x86_64-linux-gnu`, not the Sura package.
- Extracted the OpenBLAS tar archive in a clean Ubuntu 24.04 container with
  `libstdc++6` installed but no OpenBLAS package. The packaged launcher ran
  `--help`, and `ldd` resolved `libopenblas.so.0` from the archive's `lib/`
  directory.
- `tests/test-linux-launcher.py` passed 17 checks, including the OpenBLAS
  default and process/config/CLI override behavior. `tests/test-linux-install.py`
  passed 8 checks.

Release CI repeats the two isolated builds and package smoke paths before
publication. Its clean Ubuntu container checks install the `.deb` with APT
and run the OpenBLAS archive without the host OpenBLAS package. This local
check used no model weights and did not measure speech quality or performance.
OpenBLAS remains an optional backend; the recorded benchmark on the earlier
test host was slower than CPU for that workload.
