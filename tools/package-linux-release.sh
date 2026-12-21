#!/usr/bin/env bash
# Build a redistributable Linux x86_64 archive from an existing Release build.
set -euo pipefail
source_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
build_dir="$source_root/build/release"
version=""
output_dir="$source_root/build/dist"
while (($#)); do
  case "$1" in
    --build-dir|--version|--output-dir)
      (($# >= 2)) || { echo "Missing value for $1" >&2; exit 2; }
      case "$1" in
        --build-dir) build_dir="$2" ;;
        --version) version="$2" ;;
        --output-dir) output_dir="$2" ;;
      esac
      shift 2 ;;
    --help|-h)
      echo "Usage: tools/package-linux-release.sh --version VERSION [--build-dir DIR] [--output-dir DIR]"
      exit 0 ;;
    *) echo "Unknown package option: $1" >&2; exit 2 ;;
  esac
done
[[ "$build_dir" == /* ]] || build_dir="$PWD/$build_dir"
[[ "$output_dir" == /* ]] || output_dir="$PWD/$output_dir"
[[ "$version" =~ ^v[0-9]+\.[0-9]+\.[0-9]+([.-][A-Za-z0-9.-]+)?$ ]] || {
  echo "Use a version such as v0.1.0 or v0.1.0-alpha.1." >&2
  exit 2
}
[[ "$(uname -m)" == x86_64 ]] || { echo "Linux release packaging currently supports x86_64 only." >&2; exit 2; }
native="$build_dir/sura-server"
[[ -x "$native" ]] || { echo "Missing built executable: $native" >&2; exit 2; }
if ! command -v ldd >/dev/null || ! command -v dpkg-query >/dev/null; then
  echo "Linux packaging requires ldd and dpkg-query." >&2
  exit 2
fi
mkdir -p -- "$output_dir"
archive="$output_dir/sura-server-linux-x86_64-$version.tar.gz"
checksum="$archive.sha256"
deb_version="${version#v}"
deb_version="${deb_version//-/\~}"
deb="$output_dir/sura-server_${deb_version}_amd64.deb"
deb_checksum="$deb.sha256"
[[ ! -e "$archive" && ! -e "$checksum" && ! -e "$deb" && ! -e "$deb_checksum" ]] || {
  echo "Refusing to overwrite release output." >&2
  exit 2
}
stage_root="$(mktemp -d "${TMPDIR:-/tmp}/sura-linux-release.XXXXXX")"
archive_tmp="$output_dir/.$(basename -- "$archive").tmp.$$"
checksum_tmp="$output_dir/.$(basename -- "$checksum").tmp.$$"
deb_tmp="$output_dir/.$(basename -- "$deb").tmp.$$.deb"
deb_checksum_tmp="$output_dir/.$(basename -- "$deb_checksum").tmp.$$"
trap 'rm -rf -- "$stage_root"; rm -f -- "$archive_tmp" "$checksum_tmp" "$deb_tmp" "$deb_checksum_tmp"' EXIT
package_dir="$stage_root/sura-server-linux-x86_64-$version"
mkdir -p -- "$package_dir/bin" "$package_dir/lib" "$package_dir/tools" "$package_dir/licenses"
cp -- "$native" "$package_dir/bin/sura-server"
cp -- "$source_root/tools/linux-launcher.sh" "$package_dir/sura-server"
cp -- "$source_root/tools/install-linux.sh" "$package_dir/install.sh"
cp -- "$source_root/tools/download-default-model.sh" "$package_dir/tools/download-default-model.sh"
cp -- "$source_root/tools/uninstall-linux.sh" "$package_dir/tools/uninstall-linux.sh"
chmod 755 "$package_dir/sura-server" "$package_dir/install.sh" "$package_dir/bin/sura-server" "$package_dir/tools/download-default-model.sh" "$package_dir/tools/uninstall-linux.sh"
cp -- "$source_root/LICENSE" "$source_root/NOTICE" "$package_dir/licenses/"
cp -- "$source_root/third_party/qwentts.cpp/LICENSE" "$package_dir/licenses/qwentts-MIT.txt"
cp -- "$source_root/third_party/qwentts.cpp/ggml/LICENSE" "$package_dir/licenses/ggml-MIT.txt"
mkdir -p -- "$package_dir/personas/default"
cp -- "$source_root/personas/catalog.json" "$package_dir/personas/catalog.json"
cp -- "$source_root/personas/default/neutral.wav" "$source_root/personas/default/neutral.txt" "$source_root/personas/default/LICENSE.md" "$package_dir/personas/default/"

system_soname() {
  case "$1" in
    libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|libresolv.so*|libgcc_s.so*|libstdc++.so*|ld-linux*.so*) return 0 ;;
    *) return 1 ;;
  esac
}
license_for_library() {
  local library="$1" owner package copyright
  library="$(readlink -f -- "$library")"
  owner="$(dpkg-query -S "$library" 2>/dev/null | head -n 1 || true)"
  [[ -n "$owner" ]] || { echo "Cannot identify package license for runtime library: $library" >&2; return 2; }
  package="${owner%%:*}"
  copyright="/usr/share/doc/$package/copyright"
  [[ -f "$copyright" ]] || { echo "Missing runtime copyright file: $copyright" >&2; return 2; }
  cp -- "$copyright" "$package_dir/licenses/runtime-$package-copyright"
}
ldd "$native" > "$stage_root/native.ldd" 2>&1 || { cat "$stage_root/native.ldd" >&2; exit 2; }
if grep -q 'not found' "$stage_root/native.ldd"; then
  cat "$stage_root/native.ldd" >&2
  echo "The build has unresolved runtime libraries." >&2
  exit 2
fi
while read -r soname arrow resolved rest; do
  [[ "$arrow" == "=>" && -f "$resolved" ]] || continue
  if system_soname "$soname"; then continue; fi
  cp -L -- "$resolved" "$package_dir/lib/$soname"
  case "$soname" in
    libggml*.so*) ;;
    *) license_for_library "$resolved" ;;
  esac
done < "$stage_root/native.ldd"

cat > "$package_dir/INSTALL.txt" <<EOF
sura-server $version for Linux x86_64

This archive targets Ubuntu 24.04 x86_64 and compatible systems with glibc
2.39 or newer. Project and non-glibc shared libraries are included. The
system must provide glibc, the dynamic loader, and standard Linux facilities.

Install for the current user:
  tar -xzf sura-server-linux-x86_64-$version.tar.gz
  cd sura-server-linux-x86_64-$version
  ./install.sh
  sura-server --help

The installer places the command under ~/.local/bin and installs the licensed
default persona offline under ~/personas. Existing models and recordings are
preserved. Model weights are not included. Fetch the pinned default pair only
when wanted with: sura-server --download-models

The included licenses/ directory contains project, engine, bundled voice and
redistributed runtime notices. See README.md in the source repository for
the supported server behavior and docs/linux-launcher.md for configuration.
EOF
touch "$package_dir/.sura-server-bundle"

# Confirm every non-glibc dependency resolves from the package itself.
dependency_output="$(LD_LIBRARY_PATH="$package_dir/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ldd "$package_dir/bin/sura-server")"
if grep -q 'not found' <<< "$dependency_output"; then
  printf '%s\n' "$dependency_output" >&2
  echo "The package still has unresolved runtime libraries." >&2
  exit 2
fi
while read -r soname arrow resolved rest; do
  [[ "$arrow" == "=>" ]] || continue
  system_soname "$soname" && continue
  [[ "$resolved" == "$package_dir/lib/"* && -f "$resolved" ]] || {
    echo "Runtime dependency was not resolved from the package: $soname -> $resolved" >&2
    exit 2
  }
done <<< "$dependency_output"
LD_LIBRARY_PATH="$package_dir/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$package_dir/sura-server" --help >/dev/null

# Exercise the extracted archive's installer in an isolated home.
smoke_home="$stage_root/install-home"
mkdir -p -- "$smoke_home"
source_date_epoch="${SOURCE_DATE_EPOCH:-$(date +%s)}"
tar --sort=name --mtime="@$source_date_epoch" --owner=0 --group=0 --numeric-owner \
  -C "$stage_root" -cf - "$(basename -- "$package_dir")" | gzip -n -9 > "$archive_tmp"
extracted_root="$stage_root/archive-check"
mkdir -p -- "$extracted_root"
tar -xzf "$archive_tmp" -C "$extracted_root"
extracted_package="$extracted_root/$(basename -- "$package_dir")"
LD_LIBRARY_PATH="$extracted_package/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  "$extracted_package/sura-server" --help >/dev/null
env -i HOME="$smoke_home" SHELL=/bin/bash PATH="$PATH" \
  "$extracted_package/install.sh" --prefix "$smoke_home/.local" --no-path-update >/dev/null
env -i HOME="$smoke_home" LD_LIBRARY_PATH="$smoke_home/.local/lib/sura-server/lib" \
  "$smoke_home/.local/bin/sura-server" --help >/dev/null
[[ -f "$smoke_home/personas/catalog.json" && -f "$smoke_home/personas/default/neutral.wav" ]]
deb_root="$stage_root/deb-root"
mkdir -p -- "$deb_root/DEBIAN" "$deb_root/usr/lib/sura-server" "$deb_root/usr/bin" \
  "$deb_root/usr/share/doc/sura-server/licenses"
cp -a -- "$package_dir/." "$deb_root/usr/lib/sura-server/"
touch "$deb_root/usr/lib/sura-server/.sura-server-deb"
cp -- "$package_dir/INSTALL.txt" "$deb_root/usr/share/doc/sura-server/"
cp -a -- "$package_dir/licenses/." "$deb_root/usr/share/doc/sura-server/licenses/"
cat > "$deb_root/usr/share/doc/sura-server/README.Debian" <<EOF
Install this package on Ubuntu 24.04 x86_64 or compatible systems:
  sudo apt install ./$(basename -- "$deb")

The bundled default persona works offline. Model weights are not included.
Run 'sura-server --download-models' to explicitly get the pinned default pair.
Uninstall with 'sudo apt remove sura-server'. This keeps user configuration,
cache, models and personas. The --uninstall launcher command directs Debian
package users to apt so dpkg can maintain package state.
EOF
ln -s ../lib/sura-server/sura-server "$deb_root/usr/bin/sura-server"
cat > "$deb_root/DEBIAN/control" <<EOF
Package: sura-server
Version: $deb_version
Section: sound
Priority: optional
Architecture: amd64
Maintainer: Sura Server maintainers <noreply@github.com>
Depends: libc6 (>= 2.39), libstdc++6, libgcc-s1, bash, coreutils, util-linux, curl
Description: CPU Qwen text-to-speech server
 Standalone CPU server with WebSocket speech generation and local setup.
EOF
dpkg-deb --build --root-owner-group "$deb_root" "$deb_tmp" >/dev/null
dpkg-deb --info "$deb_tmp" >/dev/null
deb_check="$stage_root/deb-check"
mkdir -p -- "$deb_check"
dpkg-deb --extract "$deb_tmp" "$deb_check"
[[ -f "$deb_check/usr/lib/sura-server/.sura-server-deb" &&
   -L "$deb_check/usr/bin/sura-server" &&
   -f "$deb_check/usr/share/doc/sura-server/INSTALL.txt" ]]
LD_LIBRARY_PATH="$deb_check/usr/lib/sura-server/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  "$deb_check/usr/lib/sura-server/sura-server" --help >/dev/null
deb_home="$stage_root/deb-home"
deb_models="$stage_root/deb-models"
mkdir -p -- "$deb_home" "$deb_models"
printf GGUF > "$deb_models/qwen-talker-0.6b-base-Q4_K_M.gguf"
printf GGUF > "$deb_models/qwen-tokenizer-12hz-Q4_K_M.gguf"
env -i HOME="$deb_home" XDG_CONFIG_HOME="$deb_home/.config" \
  SURA_MODELS_DIR="$deb_models" PATH="$PATH" \
  "$deb_check/usr/bin/sura-server" --setup-only >/dev/null
grep -Fq "SURA_PERSONAS_DIR=\"$deb_check/usr/lib/sura-server/personas\"" \
  "$deb_home/.config/sura-server/.env"
if deb_uninstall_output="$("$deb_check/usr/bin/sura-server" --uninstall 2>&1)"; then
  echo "Debian package uninstall must use apt." >&2
  exit 2
fi
grep -Fq 'sudo apt remove sura-server' <<< "$deb_uninstall_output"
archive_hash="$(sha256sum "$archive_tmp" | awk '{print $1}')"
printf '%s  %s\n' "$archive_hash" "$(basename -- "$archive")" > "$checksum_tmp"
deb_hash="$(sha256sum "$deb_tmp" | awk '{print $1}')"
printf '%s  %s\n' "$deb_hash" "$(basename -- "$deb")" > "$deb_checksum_tmp"
mv -- "$archive_tmp" "$archive"
mv -- "$checksum_tmp" "$checksum"
mv -- "$deb_tmp" "$deb"
mv -- "$deb_checksum_tmp" "$deb_checksum"
echo "Created $archive"
echo "Created $checksum"
echo "Created $deb"
echo "Created $deb_checksum"
