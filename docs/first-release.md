# First Linux release

The release workflow builds and verifies Linux x86_64 tar.gz and Debian `.deb`
packages from a version tag on `main`, then publishes each package and its
SHA-256 file as a GitHub release. The initial Yalda prerelease is [`yalda`
(`v0.1.0-yalda.1`)](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.1.0-yalda.1).
The current regular release is [`v0.1.2`](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.1.2). It publishes both a tar.gz archive and an amd64 Debian package, each with a SHA-256 sidecar.
The [README](../README.md) defines supported behavior.

## Included scope

Both packages contain the native server, license notices and licensed default
persona. The tar.gz includes the launcher and user installer. The `.deb`
installs under `/usr/lib/sura-server`, provides `/usr/bin/sura-server`, and
uses the bundled persona offline. Both bundle project ggml, Boost JSON and
OpenMP runtime libraries. Install the `.deb` with `sudo apt install ./sura-server_VERSION_amd64.deb`; remove it with `sudo apt remove sura-server`. They target Ubuntu 24.04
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

The Yalda special release uses tag `v0.1.0-yalda.1`, GitHub title `yalda`, and
prerelease status. For future releases, confirm all GitHub Actions checks pass
on `main`, then push an annotated `v*` tag at a reviewed `main` commit. A
`v1.0.0` tag creates a regular release. The workflow rejects tags outside
`main` history and publishes only when the full checks, packaging and archive
smoke tests pass.

For example, a later regular version could be tagged with:

```sh
git switch main
git pull --ff-only
git tag -a v0.1.3 -m "sura-server v0.1.3"
git push origin v0.1.3
```

Pushing a version tag starts public release publication after CI passes.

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

The pushed `main` commit `4609dd6` passed all Native checks on GitHub. The
`v0.1.0-yalda.1` tagged run passed its build, quality, source-preview and Linux
release jobs. The `v0.1.1` run also passed all required jobs and published a
regular release with the uninstaller. Its archive and checksum were downloaded;
the checksum matched, and an install/uninstall smoke check passed. The `v0.1.2`
run passed the full matrix and packaging smoke checks, then published the tar.gz
and `.deb` plus checksums. Docker/Compose
remain placeholders, and this does not claim completion of the planned Docker
product or full Sura-client integration.
