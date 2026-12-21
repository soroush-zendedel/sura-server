#!/usr/bin/env bash
# Remove one marked per-user sura-server installation.
set -euo pipefail
install_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
prefix="$(dirname -- "$(dirname -- "$install_dir")")"
command_path="$prefix/bin/sura-server"
remove_models=false
remove_personas=false
yes=false
while (($#)); do
  case "$1" in
    --remove-models) remove_models=true; shift ;;
    --remove-personas) remove_personas=true; shift ;;
    --yes|-y) yes=true; shift ;;
    --help|-h)
      echo "Usage: sura-server --uninstall [--remove-models] [--remove-personas] [--yes]"
      echo "Models and personas are kept unless their removal flags are supplied."
      exit 0 ;;
    *) echo "Unknown uninstall option: $1" >&2; exit 2 ;;
  esac
done
[[ -f "$install_dir/.sura-server-install" ]] || {
  if [[ -f "$install_dir/.sura-server-deb" ]]; then
    package_name="$(head -n 1 -- "$install_dir/.sura-server-deb" 2>/dev/null || true)"
    case "$package_name" in
      sura-server|sura-server-openblas) ;;
      *) package_name=sura-server ;;
    esac
    echo "This installation came from a Debian package. Use: sudo apt remove $package_name" >&2
    exit 2
  fi
  echo "Refusing to remove an unrecognized installation: $install_dir" >&2
  exit 2
}
home="${HOME:?HOME is required}"
config_base="${XDG_CONFIG_HOME:-$home/.config}"
cache_base="${XDG_CACHE_HOME:-$home/.cache}"
[[ "$config_base" == /* ]] || config_base="$home/.config"
[[ "$cache_base" == /* ]] || cache_base="$home/.cache"
config_dir="$config_base/sura-server"
config_file="$config_dir/.env"
cache_dir="$cache_base/sura-server"
models_dir="${SURA_MODELS_DIR:-$home/models}"
personas_dir="${SURA_PERSONAS_DIR:-$home/personas}"
read_saved_path() {
  local wanted="$1" line key value
  REPLY=""
  [[ -f "$config_file" ]] || return 0
  while IFS= read -r line || [[ -n "$line" ]]; do
    line="${line#export }"
    [[ "$line" == *=* ]] || continue
    key="${line%%=*}"; value="${line#*=}"
    if [[ "$key" == "$wanted" ]]; then
      value="${value#\"}"; value="${value%\"}"
      value="${value#\'}"; value="${value%\'}"
      [[ "$value" == /* ]] || value="$home/$value"
      REPLY="$value"
      return 0
    fi
  done < "$config_file"
}
if ! [[ -v SURA_MODELS_DIR ]]; then read_saved_path SURA_MODELS_DIR; models_dir="${REPLY:-$models_dir}"; fi
if ! [[ -v SURA_PERSONAS_DIR ]]; then read_saved_path SURA_PERSONAS_DIR; personas_dir="${REPLY:-$personas_dir}"; fi
confirm_remove() {
  local label="$1" path="$2"
  [[ -d "$path" ]] || return 0
  path="$(realpath -m -- "$path")"
  local protected
  for protected in / "$home" "$prefix" "$install_dir" "$config_dir" "$cache_dir"; do
    if [[ "$path" == "$protected" || "$protected" == "$path/"* ]]; then
      echo "Refusing to remove a protected directory as $label: $path" >&2
      exit 2
    fi
  done
  if $yes; then return 0; fi
  [[ -t 0 ]] || { echo "$label removal needs a terminal or --yes: $path" >&2; exit 2; }
  printf 'Remove the entire %s directory %s? [y/N] ' "$label" "$path" >&2
  local answer
  IFS= read -r answer || exit 2
  [[ "$answer" == y || "$answer" == Y || "$answer" == yes || "$answer" == YES ]] || {
    echo "Uninstall cancelled." >&2
    exit 2
  }
}
if $remove_models; then confirm_remove "models" "$models_dir"; fi
if $remove_personas; then confirm_remove "personas" "$personas_dir"; fi
if [[ -e "$config_dir/session.lock" ]]; then
  exec {uninstall_lock}>"$config_dir/session.lock"
  flock --exclusive --nonblock "$uninstall_lock" || {
    echo "Stop sura-server before uninstalling it." >&2
    exit 2
  }
fi
if [[ -L "$command_path" ]]; then
  [[ "$(readlink -- "$command_path")" == "$install_dir/sura-server" ]] && rm -- "$command_path"
fi
rm -rf -- "$install_dir" "$config_dir" "$cache_dir"
if $remove_models && [[ -d "$models_dir" ]]; then rm -rf -- "$models_dir"; fi
if $remove_personas && [[ -d "$personas_dir" ]]; then rm -rf -- "$personas_dir"; fi
remove_path_block() {
  local file="$1" temporary
  [[ -f "$file" ]] || return 0
  grep -Fq '# sura-server user PATH' "$file" || return 0
  temporary="$(mktemp "${file}.XXXXXX")"
  awk '/^# sura-server user PATH$/ { skip=1; next } skip && /^esac$/ { skip=0; next } !skip { print }' "$file" > "$temporary"
  cat -- "$temporary" > "$file"
  rm -- "$temporary"
}
remove_path_block "$home/.profile"
remove_path_block "$home/.bashrc"
remove_path_block "${ZDOTDIR:-$home}/.zshrc"
echo "sura-server was uninstalled. Models and personas were kept unless their removal flags were used."
