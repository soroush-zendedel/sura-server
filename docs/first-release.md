# First Linux release

The release workflow builds and verifies a Linux x86_64 binary archive from a
version tag on `main`, then publishes the archive and its SHA-256 file as a
GitHub release. The [README](../README.md) defines supported behavior. No
version tag or release has been published yet.

## Included scope

The Linux archive contains the native server, launcher, user installer,
project ggml libraries, bundled Boost JSON and OpenMP runtime libraries,
license notices, and the licensed default persona. It targets Ubuntu 24.04
x86_64 and systems with glibc 2.39 or newer. The system supplies glibc, the
dynamic loader, and standard C/C++ runtime libraries. Model weights are not
included and require the explicit pinned download command. Docker and Compose
remain placeholders, and full Sura-client integration is incomplete. Rust is
preserved on its experiment branch.

Project-owned code uses [Apache-2.0](../LICENSE). The [notice](../NOTICE),
vendored licenses, bundled runtime notices and voice terms travel with the
archive.

## Build and publish a version

The project is connected to <https://github.com/soroush-zendedel/sura-server>.
`main` is the default branch. The `experiment/rust-server` branch is also
published for the README's Rust checkpoint link.

Before the first release, confirm all GitHub Actions checks pass on `main`.
The Yalda special release uses tag `v0.1.0-yalda.1`, the GitHub title `yalda`,
and prerelease status. A `v1.0.0` tag creates a regular release. Pushing a
`v*` tag runs the full CI checks, packages and smoke-tests the archive, and
publishes it only when all required jobs pass. The workflow rejects a tag
whose commit is not in `main` history.

After the release changes are committed and pushed, the release command is:

```sh
git switch main
git pull --ff-only
git tag -a v0.1.0-yalda.1 -m "sura-server Yalda special release"
git push origin v0.1.0-yalda.1
```

Pushing that tag starts public release publication after CI passes. Replace
the example version with the version selected for the release.

The workflow builds with GCC on Ubuntu 24.04 with BLAS disabled. It resolves
the executable's non-glibc shared dependencies into the archive, includes
their package copyright notices, validates the archive checksum, starts the
packaged launcher, and installs the package into an isolated home. The
packaged installer then provisions the licensed default persona offline.

## Source archive

The source exporter validates required licenses and rejects generated
binaries, weights, local configuration, private recordings, assistant/cloud
directories, Rust experiment files and archive links. It writes a SHA-256
sidecar and refuses to overwrite output. It does not publish anything.

```sh
python3 tools/source-archive.py --ref main \
  --output build/dist/sura-server-source.tar.gz
python3 tools/source-archive.py --verify-only \
  --output build/dist/sura-server-source.tar.gz
```

The CI workflow builds and tests an extracted source archive. See
[CONTRIBUTING](../CONTRIBUTING.md) for local source-build checks. Benchmark
full archives remain separate, and their recordings are absent from the
source archive.

## Readiness record

The extracted source candidate built locally with GCC 13.3.0. All six CTest
checks passed. The source archive contains Apache-2.0, NOTICE, both vendored
MIT licenses, and the licensed default voice. Model-free server help ran.
Benchmark-export and source-archive checks, Python lint, scoped Markdown,
C++ formatting and source-document links were checked.

A local binary archive was generated from the existing GCC Release build,
checksum-verified, extracted, and installed in a temporary home. It bundled
the shared libraries discovered from the executable, carried dependency
copyright notices, and installed the default persona offline. The package
launcher and installed command both passed `--help`. This local archive is a
package smoke check, not a published release.

The pushed `main` commit `71d5a54` passed its Native checks workflow on GitHub.
The package and tag-triggered release changes described here are still local,
so their hosted checks and tagged release workflow have not run. No version
tag or public release exists. The next release step is to review and push these
changes, confirm their hosted checks pass, and then choose the first version
tag. Docker/Compose remain placeholders, and this does not claim completion of
the planned Docker product or full Sura-client integration.
