#!/usr/bin/env bash
# Installed as PACKAGE/sura-server. Configuration is data and is never sourced.
set -euo pipefail
package_dir="$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")"
if [[ "${1:-}" == "--uninstall" ]]; then
  shift
  uninstaller="$package_dir/tools/uninstall-linux.sh"
  [[ -f "$uninstaller" ]] || uninstaller="$(dirname -- "$package_dir")/tools/uninstall-linux.sh"
  [[ -f "$uninstaller" ]] || { echo "The uninstall helper is missing." >&2; exit 2; }
  exec bash "$uninstaller" "$@"
fi
native="$package_dir/bin/sura-server"
if [[ ! -x "$native" && -f "$package_dir/../CMakeLists.txt" ]]; then
  native="$package_dir/../build/release/sura-server"
fi
run_native() {
  if [[ -d "$package_dir/lib" ]]; then
    export LD_LIBRARY_PATH="$package_dir/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  fi
  exec "$native" "$@"
}
[[ -x "$native" ]] || { echo "Missing packaged executable: $native" >&2; exit 2; }
for argument in "$@"; do
  if [[ "$argument" == "--help" || "$argument" == "-h" ]]; then
    cat <<'HELP'
Linux launcher options
  --models-dir DIR     model folder (default ~/models)
  --personas-dir DIR   persona catalog folder (default ~/personas)
  --talker FILE        explicit talker GGUF
  --codec FILE         explicit codec GGUF
  --persona-wav FILE   explicit reference recording
  --persona-id ID      default persona (default default)
  --seed N            synthesis seed (-1 random, default -1)
  --setup-only        save configuration without starting the server
  --no-prompt         fail if required assets are unavailable
  --cache-dir DIR     override conditioning cache for this invocation
  --download-models   explicitly fetch/verify the pinned default TTS pair
  --clear-cache       remove generated conditioning files and exit
  --reset-config      remove saved setup and exit (environment is unchanged)
  --fresh-start       clear cache and setup, then run first-use setup
  --uninstall         remove sura-server, setup and cache (keep model data)
  --remove-models     with --uninstall, also remove the configured model folder
  --remove-personas   with --uninstall, also remove the configured persona folder
  --yes               skip confirmation for optional model/persona deletion
CLI values override environment, saved values and defaults.
Other arguments are passed to the native server.
HELP
    run_native --help
  fi
done
# XDG base variables must be absolute. Invalid relative values use HOME defaults.
xdg_base() {
  local key="$1" suffix="$2" value="${!1:-}"
  if [[ "$value" == /* ]]; then
    REPLY="$value"
  else
    [[ -n "${HOME:-}" ]] || { echo "$key or HOME must identify an absolute path." >&2; exit 2; }
    REPLY="$HOME/$suffix"
  fi
}
xdg_base XDG_CONFIG_HOME .config
config_dir="$REPLY/sura-server"
config_file="$config_dir/.env"
xdg_base XDG_CACHE_HOME .cache
cache_dir="$REPLY/sura-server/conditioning"
download_models=false
clear_cache=false
reset_config=false
fresh_start=false
setup_only=false
no_prompt=false
arguments=()
while (($#)); do
  case "$1" in
    --download-models) download_models=true; shift ;;
    --clear-cache) clear_cache=true; shift ;;
    --reset-config) reset_config=true; shift ;;
    --fresh-start) clear_cache=true; reset_config=true; fresh_start=true; shift ;;
    --setup-only) setup_only=true; shift ;;
    --no-prompt) no_prompt=true; shift ;;
    --env-file)
      echo "Use the per-user launcher configuration or run bin/sura-server directly with --env-file." >&2
      exit 2 ;;
    --models-dir|--personas-dir|--talker|--codec|--persona-wav|--persona-id|--seed|--cache-dir)
      (($# >= 2)) || { echo "Missing value for $1" >&2; exit 2; }
      case "$1" in
        --models-dir) SURA_MODELS_DIR="$2"; unset SURA_TALKER SURA_CODEC ;;
        --personas-dir) SURA_PERSONAS_DIR="$2"; unset SURA_PERSONA_WAV ;;
        --talker) SURA_TALKER="$2" ;;
        --codec) SURA_CODEC="$2" ;;
        --persona-wav) SURA_PERSONA_WAV="$2" ;;
        --persona-id) SURA_PERSONA_ID="$2" ;;
        --seed) SURA_SEED="$2" ;;
        --cache-dir) SURA_CACHE_DIR="$2" ;;
      esac
      shift 2 ;;
    *) arguments+=("$1"); shift ;;
  esac
done
trim() {
  local value="$1"
  value="${value#"${value%%[![:space:]]*}"}"
  value="${value%"${value##*[![:space:]]}"}"
  REPLY="$value"
}
# Shared locks survive exec into the server. Maintenance needs exclusive access
# so cache/configuration cannot be removed while a launcher-started server uses it.
umask 077
mkdir -p -- "$config_dir"
command -v flock >/dev/null || { echo "The Linux launcher requires flock (util-linux)." >&2; exit 2; }
exec {session_lock}>"$config_dir/session.lock"
if $clear_cache || $reset_config; then
  flock --exclusive --nonblock "$session_lock" ||
    { echo "Stop launcher-started servers before clearing cache or configuration." >&2; exit 2; }
else
  flock --shared --nonblock "$session_lock" ||
    { echo "Configuration maintenance is in progress. Retry when it finishes." >&2; exit 2; }
fi
cache_supplied=false
[[ ! -v SURA_CACHE_DIR ]] || cache_supplied=true
models_dir_supplied=false
personas_dir_supplied=false
[[ ! -v SURA_MODELS_DIR ]] || models_dir_supplied=true
[[ ! -v SURA_PERSONAS_DIR ]] || personas_dir_supplied=true
# Respect even empty inherited values. Empty required values are subsequently
# treated as missing and can be supplied interactively.
if [[ -f "$config_file" ]]; then
  while IFS= read -r line || [[ -n "$line" ]]; do
    trim "$line"; line="$REPLY"
    [[ -z "$line" || "$line" == \#* || "$line" != *=* ]] && continue
    line="${line#export }"
    trim "${line%%=*}"; key="$REPLY"
    trim "${line#*=}"; value="$REPLY"
    if $reset_config && [[ "$key" != SURA_CACHE_DIR ]]; then
      continue
    fi
    case "$key" in
      SURA_MODELS_DIR|SURA_TALKER|SURA_CODEC|SURA_PERSONAS_DIR|SURA_PERSONA_WAV|SURA_PERSONA_ID|SURA_SEED|SURA_CACHE_DIR)
        if { [[ "$key" == SURA_TALKER || "$key" == SURA_CODEC ]] && $models_dir_supplied; } ||
           { [[ "$key" == SURA_PERSONA_WAV ]] && $personas_dir_supplied; }; then
          continue
        fi
        if [[ ! -v "$key" ]]; then
          if [[ "$value" == \"*\" || "$value" == \'*\' ]]; then
            value="${value:1:${#value}-2}"
          fi
          if [[ "$key" == SURA_CACHE_DIR && "$value" != /* ]]; then
            value="$config_dir/$value"
          fi
          printf -v "$key" '%s' "$value"
        fi ;;
    esac
  done < "$config_file"
fi
ask() {
  local label="$1" fallback="${2:-}"
  if $no_prompt || [[ ! -t 0 ]]; then
    echo "$label is missing or invalid. Set the corresponding SURA_* environment variable or run in a terminal." >&2
    exit 2
  fi
  printf '%s' "$label" >&2
  [[ -z "$fallback" ]] || printf ' [%s]' "$fallback" >&2
  printf ' > ' >&2
  IFS= read -r REPLY || { echo "Setup cancelled." >&2; exit 2; }
  REPLY="${REPLY:-$fallback}"
}
absolute() {
  local input="$1"
  # Match literal user-entered tilde prefixes before expanding them ourselves.
  # shellcheck disable=SC2088
  [[ "$input" != "~" && "$input" != "~/"* ]] || input="${HOME:?}${input:1}"
  [[ "$input" == /* ]] || input="$PWD/$input"
  REPLY="$input"
}
if $clear_cache; then
  absolute "${SURA_CACHE_DIR:-$cache_dir}"
  selected_cache="$REPLY"
  if [[ -e "$selected_cache" && ! -d "$selected_cache" ]]; then
    echo "Cache path is not a directory: $selected_cache" >&2
    exit 2
  fi
  removed=0
  shopt -s nullglob
  for entry in "$selected_cache"/*; do
    name="${entry##*/}"
    if [[ "$name" =~ ^[0-9a-f]{64}\.(spk|rvq|json)(\.tmp-[0-9]+)?$ ]] &&
       [[ -f "$entry" || -L "$entry" ]]; then
      rm -f -- "$entry"
      removed=$((removed + 1))
    fi
  done
  shopt -u nullglob
  printf 'Removed %s conditioning cache files from %s\n' "$removed" "$selected_cache"
fi
if $reset_config; then
  rm -f -- "$config_file"
  printf 'Removed saved configuration %s\n' "$config_file"
  if ! $cache_supplied; then
    unset SURA_CACHE_DIR
  fi
  # A saved cache override must not reappear after resetting the saved setup.
  # Explicit process/CLI overrides still take effect for this fresh launch.
fi
if { $clear_cache || $reset_config; } && ! $fresh_start; then
  exit 0
fi
model_file() {
  absolute "$1"; local path="$REPLY"
  [[ -f "$path" && -r "$path" ]] && [[ "$(head -c 4 -- "$path")" == GGUF ]]
}
model_pair() {
  [[ -n "$1" ]] || return 1
  absolute "$1"; local directory="$REPLY" candidate
  for candidate in "$directory" "$directory/Qwen3-TTS-0.6B-GGUF"; do
    if model_file "$candidate/qwen-talker-0.6b-base-Q4_K_M.gguf" &&
       model_file "$candidate/qwen-tokenizer-12hz-Q4_K_M.gguf"; then
      return 0
    fi
  done
  return 1
}
download_default_models() {
  local downloader="$package_dir/tools/download-default-model.sh"
  [[ -f "$downloader" ]] || downloader="$package_dir/download-default-model.sh"
  [[ -f "$downloader" ]] || { echo "The pinned model downloader is missing from this installation." >&2; exit 2; }
  absolute "$SURA_MODELS_DIR"; SURA_MODELS_DIR="$REPLY"
  echo "Downloading/verifying the pinned Qwen 0.6B model pair (883879808 bytes, about 843 MiB)." >&2
  bash "$downloader" --models-dir "$SURA_MODELS_DIR"
}
SURA_MODELS_DIR="${SURA_MODELS_DIR:-${HOME:?HOME or SURA_MODELS_DIR is required}/models}"
default_personas="${HOME:?HOME or SURA_PERSONAS_DIR is required}/personas"
if [[ -f "$package_dir/.sura-server-deb" && -r "$package_dir/personas/catalog.json" ]]; then
  default_personas="$package_dir/personas"
fi
SURA_PERSONAS_DIR="${SURA_PERSONAS_DIR:-$default_personas}"
if [[ -n "${SURA_TALKER:-}" || -n "${SURA_CODEC:-}" ]]; then
  if $download_models; then
    echo "--download-models selects the pinned directory pair. Use --models-dir to select the pinned directory pair instead of explicit talker/codec paths." >&2
    exit 2
  fi
  for key in SURA_TALKER SURA_CODEC; do
    while ! model_file "${!key:-}"; do
      ask "$key GGUF file"
      printf -v "$key" '%s' "$REPLY"
    done
    absolute "${!key}"; printf -v "$key" '%s' "$REPLY"
  done
else
  if $download_models; then
    download_default_models
  fi
  while ! model_pair "${SURA_MODELS_DIR:-}"; do
    ask "TTS models missing. Type download to fetch the pinned pair (~843 MiB), or enter SURA_MODELS_DIR" "$SURA_MODELS_DIR"
    if [[ "$REPLY" == download ]]; then
      download_default_models
    else
      SURA_MODELS_DIR="$REPLY"
    fi
  done
  absolute "$SURA_MODELS_DIR"; SURA_MODELS_DIR="$REPLY"
fi
persona_folder() {
  [[ -n "$1" && -r "$1/catalog.json" && -r "$1/${SURA_PERSONA_ID:-default}/neutral.wav" ]]
}
if [[ -n "${SURA_PERSONAS_DIR:-}" ]]; then
  absolute "$SURA_PERSONAS_DIR"; SURA_PERSONAS_DIR="$REPLY"
fi
if [[ -n "${SURA_PERSONA_WAV:-}" ]]; then
  absolute "$SURA_PERSONA_WAV"; SURA_PERSONA_WAV="$REPLY"
  while [[ ! -r "$SURA_PERSONA_WAV" || ! -f "$SURA_PERSONA_WAV" ]]; do
    ask "SURA_PERSONA_WAV reference recording"; absolute "$REPLY"; SURA_PERSONA_WAV="$REPLY"
  done
  absolute "$SURA_PERSONA_WAV"; SURA_PERSONA_WAV="$REPLY"
  SURA_PERSONAS_DIR="${SURA_PERSONAS_DIR:-$package_dir/personas}"
else
  while ! persona_folder "${SURA_PERSONAS_DIR:-}"; do
    ask "SURA_PERSONAS_DIR persona catalog folder" "$SURA_PERSONAS_DIR"
    absolute "$REPLY"; SURA_PERSONAS_DIR="$REPLY"
  done
fi
absolute "$SURA_PERSONAS_DIR"; SURA_PERSONAS_DIR="$REPLY"
valid_seed() {
  local seed="$1" LC_ALL=C
  [[ "$seed" == -1 ]] && return 0
  [[ "$seed" =~ ^[0-9]+$ && "${#seed}" -le 19 ]] || return 1
  # Compare equal-width decimal strings to avoid shell arithmetic overflow.
  # shellcheck disable=SC2071
  [[ "${#seed}" -lt 19 || "$seed" < 9223372036854775807 || "$seed" == 9223372036854775807 ]]
}
if [[ -z "${SURA_SEED:-}" ]]; then
  SURA_SEED=-1
fi
while ! valid_seed "${SURA_SEED:-}"; do
  ask "SURA_SEED (-1 for random delivery)" "-1"
  SURA_SEED="$REPLY"
done
for key in SURA_TALKER SURA_CODEC SURA_MODELS_DIR SURA_PERSONAS_DIR SURA_PERSONA_WAV SURA_PERSONA_ID SURA_SEED; do
  if [[ -v "$key" ]]; then
    [[ "${!key}" != *$'\n'* && "${!key}" != *$'\r'* ]] || { echo "Configuration values must be single-line." >&2; exit 2; }
    export "${key?}"
  fi
done
# Native administration writes .env in its current directory, so use the same
# per-user directory for reads and updates. Preserve other native settings.
umask 077
mkdir -p -- "$config_dir" "$cache_dir"
temporary="$(mktemp "$config_dir/.env.setup.XXXXXX")"
trap 'rm -f -- "$temporary"' EXIT
if [[ -f "$config_file" ]]; then
  while IFS= read -r line || [[ -n "$line" ]]; do
    trim "${line%%=*}"; key="${REPLY#export }"
    case "$key" in
      SURA_TALKER|SURA_CODEC|SURA_MODELS_DIR|SURA_PERSONAS_DIR|SURA_PERSONA_WAV|SURA_PERSONA_ID|SURA_SEED) ;;
      *) printf '%s\n' "$line" >> "$temporary" ;;
    esac
  done < "$config_file"
fi
for key in SURA_TALKER SURA_CODEC SURA_MODELS_DIR SURA_PERSONAS_DIR SURA_PERSONA_WAV SURA_PERSONA_ID SURA_SEED; do
  [[ ! -v "$key" ]] || printf '%s="%s"\n' "$key" "${!key}" >> "$temporary"
done
mv -f -- "$temporary" "$config_file"
trap - EXIT
absolute "${SURA_CACHE_DIR:-$cache_dir}"
export SURA_CACHE_DIR="$REPLY"
if $setup_only; then
  printf 'Saved configuration to %s\n' "$config_file"
  exit 0
fi
if $fresh_start; then
  flock --shared "$session_lock"
fi
cd -- "$config_dir"
default_backend_args=()
if [[ -f "$package_dir/.sura-server-openblas" && ! -v SURA_BACKEND ]]; then
  backend_is_saved=false
  if [[ -f "$config_file" ]]; then
    while IFS= read -r line || [[ -n "$line" ]]; do
      trim "${line%%=*}"
      if [[ "${REPLY#export }" == SURA_BACKEND ]]; then
        backend_is_saved=true
        break
      fi
    done < "$config_file"
  fi
  if ! $backend_is_saved; then
    default_backend_args=(--backend blas)
  fi
fi
run_native --env-file "$config_file" "${default_backend_args[@]}" "${arguments[@]}"
