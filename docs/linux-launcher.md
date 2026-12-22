# Linux first-run configuration

The [README](../README.md) defines product requirements. This guide describes
the Bash launcher and Linux release package. The package layout has a root
`sura-server` launcher and native executable at `bin/sura-server`. The package
targets Ubuntu 24.04 x86_64 and systems with glibc 2.39 or newer. It bundles
ggml, Boost JSON and OpenMP shared libraries, license notices, and the default
persona. The `.deb` uses apt for installation and removal. The operating
system supplies glibc, the dynamic loader and standard C/C++ runtime
libraries. The current release is
[`v0.1.2`](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.1.2)
and contains the CPU tar archive and Debian package. The `v0.2.0` release adds
a separate OpenBLAS archive (with its runtime bundled) and
`sura-server-openblas` Debian package (with an APT dependency on
`libopenblas0-pthread`). Release `v0.2.1` adds demo and benchmark artifacts
without changing the launcher. The OpenBLAS launcher defaults to BLAS and honors
`SURA_BACKEND` or an explicit `--backend` override. Debian installs and
removes through apt; tar archives support the per-user installer described
here.

Install an already-built native server for the current user

```sh
./tools/install-linux.sh
sura-server
```

The installer uses `~/.local/lib/sura-server` for program files and creates
`~/.local/bin/sura-server`. From a source checkout it copies the compiled
executable, project ggml libraries, notices, launcher, pinned downloader and
licensed default persona. The release archive also supplies Boost JSON and
OpenMP libraries. The system must provide glibc and the standard C/C++ runtime.

When user bin is absent from PATH, the default-prefix installer adds an
idempotent marked PATH block to `~/.profile` and the Bash or Zsh startup file.
It prints the PATH export needed in the current terminal. `--no-path-update`
disables startup-file edits. `--prefix DIR` selects another installation
prefix and prints its PATH command. `--build-dir DIR` selects another compiled
build, including a Clang build. It never replaces an unrelated command.
Updates preserve user asset folders, configuration and cache.

The installer copies the bundled catalog and default recording to
`SURA_PERSONAS_DIR`, default `~/personas`, without internet access or
overwriting existing files. It copies the voice license and transcript there
only when the recording matches the bundled voice.

A source checkout can also use the same launcher after the ordinary Release build

```sh
./tools/linux-launcher.sh
```

## Default locations

| Purpose | Default |
| --- | --- |
| Models | `~/models` |
| Personas | `~/personas` |
| Saved setup | `~/.config/sura-server/.env` |
| Conditioning cache | `~/.cache/sura-server/conditioning` |

The short asset paths are deliberate user-facing defaults. They can hold large
collections on another drive through an explicit path override or an existing
directory symlink. The launcher does not move or overwrite existing assets. Model downloads
require the explicit opt-in described below.
The model folder may also contain unrelated LLM files.

The model lookup checks the named talker/codec pair directly inside the
selected folder, then inside `Qwen3-TTS-0.6B-GGUF/`. It does not recursively
discover unrelated models. The default names are
`qwen-talker-0.6b-base-Q4_K_M.gguf` and
`qwen-tokenizer-12hz-Q4_K_M.gguf`. Explicit `--talker` and `--codec`
paths support other compatible filenames. The launcher checks readable GGUF
headers. Native initialization validates actual model compatibility.

A persona folder contains `catalog.json` and
`<persona-id>/neutral.wav`, with default persona ID `default`.
The launcher checks those paths. The server validates catalog content, audio
format and additional profiles. An explicit reference WAV override is also
supported.

Configuration and cache bases follow `XDG_CONFIG_HOME` and `XDG_CACHE_HOME`
when set to absolute paths. Relative XDG values use the HOME fallback.
The configuration/cache placement follows the
[XDG base directory specification](https://specifications.freedesktop.org/basedir/latest/).
Asset folders use the short home paths above. `XDG_DATA_HOME` does not change them.

## Startup and precedence

CLI setup flags take precedence over process environment variables, which
take precedence over saved setup, then defaults. Valid supplied settings are
never requested again. The launcher checks the resolved asset paths first
and prompts only for missing or invalid required paths on an interactive
terminal. Enter another path, select the explicit model download, or populate
the displayed location and press Enter. Ctrl-D cancels setup. In unattended use, missing assets produce
an error with exit status 2. `--no-prompt` enforces the same behavior in a
terminal.

If no seed is configured, `SURA_SEED=-1` selects random delivery without a
prompt. A fixed seed must be in `0..9223372036854775807`. Invalid seeds can
be corrected interactively and fail in unattended mode.

```sh
export SURA_MODELS_DIR="$HOME/models"
export SURA_PERSONAS_DIR="$HOME/personas"
export SURA_SEED=42
./tools/linux-launcher.sh
```

CLI overrides can point to a larger shared storage device

```sh
./tools/linux-launcher.sh --models-dir /mnt/storage/models \
  --personas-dir /mnt/storage/personas --seed 42
./tools/linux-launcher.sh --setup-only
```

The mount paths are examples and must already contain the required assets.
The launcher forwards other native options such as `--port` and `--threads`.
`--help` prints launcher and native usage without setup.

## Optional model download

When the expected pair is missing, an interactive startup offers a choice
between entering another model directory and typing `download`. The latter
explicitly downloads the pinned Qwen 0.6B Base Q4_K_M talker/codec pair into
the selected folder. The pair totals 883,879,808 bytes, about 843 MiB.

```sh
sura-server --download-models
sura-server --download-models --models-dir /mnt/storage/models --setup-only
```

The downloader uses revision `b7ee2e8c7459c3bea99da23e3d178125a7d1713c`
of `Serveurperso/Qwen3-TTS-GGUF`. It requires curl and validates each file's
pinned byte count, SHA-256 and GGUF header before publishing it. Transfers
resume through `.partial` files. Existing files are verified and retained.
A mismatching existing file causes an error without being replaced.
Ordinary startup does not download anything, and unattended startup needs
`--download-models` to opt in. Explicit talker/codec paths cannot be combined
with the directory-based download option.

The licensed default persona is installed offline. No persona download
is needed for the default voice.

## Clear cache and reset setup

Stop launcher-started servers using this configuration before maintenance.
These commands acquire an exclusive lock and fail if a running launcher
instance holds the configuration open.

```sh
sura-server --clear-cache
sura-server --reset-config
sura-server --fresh-start
```

`--clear-cache` removes generated conditioning files from the effective
cache directory and exits. `--cache-dir DIR`, then `SURA_CACHE_DIR`, then
saved settings select that directory before the normal default. It deletes
only top-level 64-character hexadecimal cache names ending in `.spk`,
`.rvq` or `.json`, including native `.tmp-N` variants. It does not recursively
remove folders or unrelated files.

`--reset-config` removes only the per-user `.env` and exits. All saved native
settings in it, including any saved administration key, are reset. The cache,
models, recordings and shell startup files remain intact.

`--fresh-start` clears the cache and saved setup, then continues into setup.
Combine it with `--setup-only` to save fresh choices without inference.
Inherited environment variables and CLI overrides still apply. Existing valid
assets at the default paths are reused. The operation does not guarantee
a prompt if all required paths are already valid.

The commands use the same launcher through `tools/linux-launcher.sh` in a
source checkout. They do not stop a running server automatically. The lock
covers launcher-started instances, including installed commands, and does not
track low-level native processes started independently.

## Uninstall

Use the installed command to remove the app:

```sh
sura-server --uninstall
```

This removes the installed program, command link, saved setup, conditioning
cache and the PATH block added by the installer. Models and personas remain.
To request removal of either configured asset folder, add
`--remove-models` or `--remove-personas`. Each requested folder is displayed
and requires an interactive confirmation. In a script, `--yes` confirms those
explicit removal flags. The entire selected folder is removed, so model
folders that also contain other LLM files should be kept or cleaned manually.
Uninstall fails if a launcher-started server is active.

For a system `.deb` installation, use `sudo apt remove sura-server`; apt owns
those program files. This preserves user configuration, cache, models and
personas.

## Persistence and native integration

Resolved setup values are saved atomically with file mode 0600. They are
parsed as data and exported into the native server process on each launch.
Configuration text is never executed as a shell script. These exports do not
modify the parent terminal, shell profile or system-wide environment.

Exporting a new environment value or supplying a CLI override updates the
saved default on that launch. Directory overrides supersede saved explicit
model/voice file choices. An explicitly supplied model pair or reference WAV
still takes priority over its directory setting.

The server starts in the per-user configuration directory so its existing
administrative settings persistence uses the same `.env`. Existing unrelated
native settings in that file are preserved. Relative asset paths supplied to
the launcher are made absolute before changing directories. The cache defaults
to the per-user cache directory and remains overridable with `SURA_CACHE_DIR`.

The low-level native executable retains its existing defaults and arbitrary
`--env-file` support. The launcher owns the per-user file and rejects a custom
`--env-file`. Run the native executable directly for that workflow. Shared
launcher locks protect maintenance from active servers. Coordinate
manual configuration edits when multiple instances share the same saved file.

## Verification

`python3 tests/test-linux-launcher.py` passed sixteen checks covering interactive
first use, existing environment, persisted reuse, short default locations,
XDG configuration placement, CLI precedence, seed overrides, unattended errors,
explicit model pairs, help and configuration text containing shell syntax.
Five installer checks cover command lookup through the symlink, updates,
offline persona copying, existing recording preservation, PATH setup, package
archive installation and refusing an unrelated command. Bash syntax,
ShellCheck and Python lint passed.
The pinned downloader verified the already available real model pair without
network transfers.

A focused local check staged the launcher with the existing native executable,
the compatible model pair and only the licensed default voice. Inherited
model/persona paths and seed 42 started the server without a prompt.
`GET /v1/info` reported readiness and `turn_options.default_seed=42`.
The Linux package's extracted install and startup smoke checks are recorded in
the [release readiness guide](first-release.md).

The Linux archive builder is `tools/package-linux-release.sh`. The GitHub
workflow runs it for a `v*` tag that points into `main`, checks the archive's
SHA-256, starts its packaged launcher, and runs the included installer in an
isolated home. Only after the build, quality, and source-preview jobs pass
does the workflow publish the archive and checksum to the matching GitHub
release. See the [release preparation guide](first-release.md).
