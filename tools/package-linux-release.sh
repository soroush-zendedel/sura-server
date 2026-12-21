#!/usr/bin/env bash
# Build a redistributable Linux x86_64 archive from an existing Release build.
set -euo pipefail
source_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
build_dir="$source_root/build/release"
version=""
backend="cpu"
output_dir="$source_root/build/dist"
while (($#)); do
  case "$1" in
    --build-dir|--version|--backend|--output-dir)
      (($# >= 2)) || { echo "Missing value for $1" >&2; exit 2; }
      case "$1" in
        --build-dir) build_dir="$2" ;;
        --version) version="$2" ;;
        --backend) backend="$2" ;;
        --output-dir) output_dir="$2" ;;
      esac
      shift 2 ;;
    --help|-h)
      echo "Usage: tools/package-linux-release.sh --version VERSION [--backend cpu|openblas] [--build-dir DIR] [--output-dir DIR]"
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
[[ "$backend" == cpu || "$backend" == openblas ]] || {
  echo "Release backend must be cpu or openblas." >&2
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
package_name=sura-server
install_dir_name=sura-server
asset_suffix=""
if [[ "$backend" == openblas ]]; then
  package_name=sura-server-openblas
  install_dir_name=sura-server-openblas
  asset_suffix=-openblas
fi
archive="$output_dir/sura-server-linux-x86_64-$version$asset_suffix.tar.gz"
checksum="$archive.sha256"
deb_version="${version#v}"
deb_version="${deb_version//-/\~}"
deb="$output_dir/${package_name}_${deb_version}_amd64.deb"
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
package_dir="$stage_root/sura-server-linux-x86_64-$version$asset_suffix"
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
if [[ "$backend" == openblas ]]; then
  if ! grep -Eq 'libggml-blas\.so' "$stage_root/native.ldd" ||
      ! grep -Eq 'libopenblas\.so(\.[0-9]+)*[[:space:]]*=>' "$stage_root/native.ldd"; then
    echo "The OpenBLAS release requires ggml BLAS linked to libopenblas.so." >&2
    exit 2
  fi
else
  if grep -Eq 'libggml-blas\.so' "$stage_root/native.ldd"; then
    echo "The CPU release requires a binary built without BLAS." >&2
    exit 2
  fi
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
if [[ "$backend" == openblas ]]; then
  touch "$package_dir/.sura-server-openblas"
fi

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
if [[ "$backend" == openblas ]]; then
  [[ -f "$smoke_home/.local/lib/sura-server/.sura-server-openblas" ]] || {
    echo "The OpenBLAS user install lost its backend marker." >&2
    exit 2
  }
fi
deb_root="$stage_root/deb-root"
mkdir -p -- "$deb_root/DEBIAN" "$deb_root/usr/lib/$install_dir_name" "$deb_root/usr/bin"
cp -a -- "$package_dir/." "$deb_root/usr/lib/$install_dir_name/"
printf '%s\n' "$package_name" > "$deb_root/usr/lib/$install_dir_name/.sura-server-deb"
if [[ "$backend" == openblas ]]; then
  # Debian resolves OpenBLAS through Depends; archives retain the bundled DSO.
  rm -- "$deb_root/usr/lib/$install_dir_name/lib/libopenblas.so.0"
fi
mkdir -p -- "$deb_root/usr/share/doc/$package_name/licenses"
cp -- "$package_dir/INSTALL.txt" "$deb_root/usr/share/doc/$package_name/"
cp -a -- "$package_dir/licenses/." "$deb_root/usr/share/doc/$package_name/licenses/"
if [[ "$backend" == openblas ]]; then
  cat > "$deb_root/usr/share/doc/$package_name/README.Debian" <<EOF
Install this package on Ubuntu 24.04 x86_64 or compatible systems:
  sudo apt install ./$(basename -- "$deb")

APT installs libopenblas0-pthread from the Ubuntu repositories. The launcher
uses the OpenBLAS backend by default; set SURA_BACKEND=cpu or pass --backend
cpu to use the built-in CPU backend. Remove it with:
  sudo apt remove $package_name
EOF
else
cat > "$deb_root/usr/share/doc/sura-server/README.Debian" <<EOF
Install this package on Ubuntu 24.04 x86_64 or compatible systems:
  sudo apt install ./$(basename -- "$deb")

The bundled default persona works offline. Model weights are not included.
Run 'sura-server --download-models' to explicitly get the pinned default pair.
Uninstall with 'sudo apt remove sura-server'. This keeps user configuration,
cache, models and personas. The --uninstall launcher command directs Debian
package users to apt so dpkg can maintain package state.
EOF
fi
ln -s "../lib/$install_dir_name/sura-server" "$deb_root/usr/bin/sura-server"
package_depends='libc6 (>= 2.39), libstdc++6, libgcc-s1, bash, coreutils, util-linux, curl'
package_conflicts=sura-server-openblas
if [[ "$backend" == openblas ]]; then
  package_depends+=', libopenblas0-pthread'
  package_conflicts=sura-server
fi
cat > "$deb_root/DEBIAN/control" <<EOF
Package: $package_name
Version: $deb_version
Section: sound
Priority: optional
Architecture: amd64
Maintainer: Sura Server maintainers <noreply@github.com>
Depends: $package_depends
Conflicts: $package_conflicts
Replaces: $package_conflicts
Description: $backend Qwen text-to-speech server
 Standalone $backend server with WebSocket speech generation and local setup.
EOF
dpkg-deb --build --root-owner-group "$deb_root" "$deb_tmp" >/dev/null
dpkg-deb --info "$deb_tmp" >/dev/null
deb_check="$stage_root/deb-check"
mkdir -p -- "$deb_check"
dpkg-deb --extract "$deb_tmp" "$deb_check"
[[ -f "$deb_check/usr/lib/$install_dir_name/.sura-server-deb" &&
   -L "$deb_check/usr/bin/sura-server" &&
   -f "$deb_check/usr/share/doc/$package_name/INSTALL.txt" ]]
if [[ "$backend" == openblas ]]; then
  [[ ! -e "$deb_check/usr/lib/$install_dir_name/lib/libopenblas.so.0" ]] || {
    echo "The OpenBLAS .deb must use the declared Ubuntu runtime dependency." >&2
    exit 2
  }
  dpkg-deb --field "$deb_tmp" Depends | grep -Fq 'libopenblas0-pthread'
  deb_dependency_output="$(LD_LIBRARY_PATH="$deb_check/usr/lib/$install_dir_name/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ldd "$deb_check/usr/lib/$install_dir_name/bin/sura-server")"
  grep -Eq 'libopenblas\.so(\.[0-9]+)*[[:space:]]*=> /' <<< "$deb_dependency_output" || {
    echo "The OpenBLAS .deb does not resolve its APT-provided runtime." >&2
    exit 2
  }
  if grep -Fq "$deb_check/usr/lib/$install_dir_name/lib/libopenblas" <<< "$deb_dependency_output"; then
    echo "The OpenBLAS .deb unexpectedly resolves OpenBLAS from its private lib directory." >&2
    exit 2
  fi
fi
LD_LIBRARY_PATH="$deb_check/usr/lib/$install_dir_name/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  "$deb_check/usr/lib/$install_dir_name/sura-server" --help >/dev/null
deb_home="$stage_root/deb-home"
deb_models="$stage_root/deb-models"
mkdir -p -- "$deb_home" "$deb_models"
printf GGUF > "$deb_models/qwen-talker-0.6b-base-Q4_K_M.gguf"
printf GGUF > "$deb_models/qwen-tokenizer-12hz-Q4_K_M.gguf"
env -i HOME="$deb_home" XDG_CONFIG_HOME="$deb_home/.config" \
  SURA_MODELS_DIR="$deb_models" PATH="$PATH" \
  "$deb_check/usr/bin/sura-server" --setup-only >/dev/null
grep -Fq "SURA_PERSONAS_DIR=\"$deb_check/usr/lib/$install_dir_name/personas\"" \
  "$deb_home/.config/sura-server/.env"
if deb_uninstall_output="$("$deb_check/usr/bin/sura-server" --uninstall 2>&1)"; then
  echo "Debian package uninstall must use apt." >&2
  exit 2
fi
grep -Fq "sudo apt remove $package_name" <<< "$deb_uninstall_output"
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
