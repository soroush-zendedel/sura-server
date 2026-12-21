#!/usr/bin/env bash
# Install a source-built server or Linux release archive for the current user.
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
if [[ -x "$script_dir/bin/sura-server" && -f "$script_dir/.sura-server-bundle" ]]; then
  package_mode=true
  source_root="$script_dir"
  native="$script_dir/bin/sura-server"
else
  package_mode=false
  source_root="$(cd -- "$script_dir/.." && pwd -P)"
  native=""
fi
prefix="${HOME:?HOME is required}/.local"
build_dir="$source_root/build/release"
update_path=true
while (($#)); do
  case "$1" in
    --prefix|--build-dir)
      (($# >= 2)) || { echo "Missing value for $1" >&2; exit 2; }
      case "$1" in --prefix) prefix="$2" ;; --build-dir) build_dir="$2" ;; esac
      shift 2 ;;
    --no-path-update) update_path=false; shift ;;
    --help|-h)
      echo "Usage: tools/install-linux.sh [--build-dir DIR] [--prefix DIR] [--no-path-update]"
      echo "Default prefix is ~/.local. Install compiled files, then create bin/sura-server."
      exit 0 ;;
    *) echo "Unknown installer option: $1" >&2; exit 2 ;;
  esac
done
[[ "$prefix" == /* ]] || prefix="$PWD/$prefix"
[[ "$build_dir" == /* ]] || build_dir="$PWD/$build_dir"
if ! $package_mode; then native="$build_dir/sura-server"; fi
[[ -x "$native" ]] || { echo "Build sura-server first: $native" >&2; exit 2; }
install_dir="$prefix/lib/sura-server"
command_path="$prefix/bin/sura-server"
if [[ -e "$command_path" || -L "$command_path" ]]; then
  [[ -L "$command_path" && "$(readlink -- "$command_path")" == "$install_dir/sura-server" ]] ||
    { echo "Refusing to replace an unrelated command: $command_path" >&2; exit 2; }
fi
if [[ -e "$install_dir" && ! -f "$install_dir/.sura-server-install" ]]; then
  echo "Refusing to replace an unrecognized installation: $install_dir" >&2
  exit 2
fi
umask 022
mkdir -p -- "$prefix/lib" "$prefix/bin"
staging="$(mktemp -d "$prefix/lib/.sura-server-install.XXXXXX")"
trap 'rm -rf -- "$staging"' EXIT
mkdir -p -- "$staging/bin" "$staging/lib" "$staging/licenses" "$staging/personas/default" "$staging/tools"
cp -- "$native" "$staging/bin/sura-server"
if $package_mode; then
  cp -- "$source_root/sura-server" "$staging/sura-server"
  cp -- "$source_root/tools/download-default-model.sh" "$staging/tools/download-default-model.sh"
  cp -- "$source_root/tools/uninstall-linux.sh" "$staging/tools/uninstall-linux.sh"
  cp -a -- "$source_root/lib/." "$staging/lib/"
  if [[ -f "$source_root/.sura-server-openblas" ]]; then
    cp -- "$source_root/.sura-server-openblas" "$staging/.sura-server-openblas"
  fi
else
  cp -- "$source_root/tools/linux-launcher.sh" "$staging/sura-server"
  cp -- "$source_root/tools/download-default-model.sh" "$staging/tools/download-default-model.sh"
  cp -- "$source_root/tools/uninstall-linux.sh" "$staging/tools/uninstall-linux.sh"
fi
chmod 755 "$staging/sura-server" "$staging/bin/sura-server"
# Package mode checks its bundled libraries; source mode checks local runtime
# availability before copying the project ggml libraries.
if $package_mode; then
  LD_LIBRARY_PATH="$source_root/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    ldd "$native" > "$staging/dependencies.txt" 2>&1 || {
      grep -q 'not a dynamic executable\|statically linked' "$staging/dependencies.txt" ||
        { cat "$staging/dependencies.txt" >&2; exit 2; }
    }
else
  ldd "$native" > "$staging/dependencies.txt" 2>&1 || {
    grep -q 'not a dynamic executable\|statically linked' "$staging/dependencies.txt" ||
      { cat "$staging/dependencies.txt" >&2; exit 2; }
  }
fi
if grep -q 'not found' "$staging/dependencies.txt"; then
  echo "Install the missing runtime dependencies before installing sura-server." >&2
  exit 2
fi
if ! $package_mode; then
  while read -r name arrow resolved rest; do
    if [[ "$name" == libggml*.so* && "$arrow" == "=>" && -f "$resolved" ]]; then
      cp -L -- "$resolved" "$staging/lib/$name"
    fi
  done < "$staging/dependencies.txt"
fi
rm -- "$staging/dependencies.txt"
if $package_mode; then
  cp -a -- "$source_root/personas/." "$staging/personas/"
  cp -a -- "$source_root/licenses/." "$staging/licenses/"
else
  for asset in catalog.json default/neutral.wav default/LICENSE.md default/neutral.txt; do
    [[ ! -f "$source_root/personas/$asset" ]] || cp -- "$source_root/personas/$asset" "$staging/personas/$asset"
  done
  cp -- "$source_root/LICENSE" "$source_root/NOTICE" "$staging/licenses/"
  cp -- "$source_root/third_party/qwentts.cpp/LICENSE" "$staging/licenses/qwentts-MIT.txt"
  cp -- "$source_root/third_party/qwentts.cpp/ggml/LICENSE" "$staging/licenses/ggml-MIT.txt"
fi
printf 'sura-server user installation v1\n' > "$staging/.sura-server-install"
backup=""
if [[ -e "$install_dir" ]]; then
  backup="$(mktemp -d "$prefix/lib/.sura-server-previous.XXXXXX")"
  rmdir -- "$backup"
  mv -- "$install_dir" "$backup"
fi
if ! mv -- "$staging" "$install_dir"; then
  [[ -z "$backup" ]] || mv -- "$backup" "$install_dir"
  exit 2
fi
trap - EXIT
ln -sfn -- "$install_dir/sura-server" "$command_path"
[[ -z "$backup" ]] || rm -rf -- "$backup"
# Provision the licensed bundled persona offline. Existing user assets win.
personas_dir="${SURA_PERSONAS_DIR:-$HOME/personas}"
mkdir -p -- "$personas_dir/default"
for asset in catalog.json default/neutral.wav default/LICENSE.md default/neutral.txt; do
  case "$asset" in
    default/LICENSE.md|default/neutral.txt)
      # Never attach the bundled voice's terms or transcript to a different
      # user recording that already occupies default/neutral.wav.
      cmp -s -- "$personas_dir/default/neutral.wav" "$install_dir/personas/default/neutral.wav" || continue ;;
  esac
  target="$personas_dir/$asset"
  if [[ ! -e "$target" && ! -L "$target" && -f "$install_dir/personas/$asset" ]]; then
    # Exclusive creation preserves a file another process might create after
    # the existence check, without depending on cp's changing no-clobber mode.
    (set -o noclobber; cat -- "$install_dir/personas/$asset" > "$target")
  fi
done
printf 'Default persona is available under %s (existing files preserved).\n' "$personas_dir"
printf 'Installed %s\n' "$command_path"
case ":$PATH:" in
  *":$prefix/bin:"*) echo "Run sura-server. Existing models, personas, setup and cache are preserved." ;;
  *)
    if $update_path && [[ "$prefix" == "$HOME/.local" ]]; then
      # shellcheck disable=SC2016
      path_block='# sura-server user PATH
case ":$PATH:" in
  *":$HOME/.local/bin:"*) ;;
  *) export PATH="$HOME/.local/bin:$PATH" ;;
esac'
      startup_files=("$HOME/.profile")
      case "${SHELL:-/bin/bash}" in
        */bash) startup_files+=("$HOME/.bashrc") ;;
        */zsh) startup_files+=("${ZDOTDIR:-$HOME}/.zshrc") ;;
      esac
      for startup in "${startup_files[@]}"; do
        if [[ ! -f "$startup" ]] || ! grep -Fq '# sura-server user PATH' "$startup"; then
          printf '\n%s\n' "$path_block" >> "$startup"
        fi
      done
      echo "User-bin PATH startup entries are configured."
      echo "Open a new terminal to run sura-server by name."
    fi
    printf 'For this existing terminal, run:\n'
    # Print a literal shell variable for the user to evaluate in their shell.
    # shellcheck disable=SC2016
    printf 'export PATH=%q:"$PATH"\n' "$prefix/bin"
    ;;
esac
