#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF'
Download the pinned CPU Base Q4_K_M model pair into a persistent model directory.

Usage: tools/download-default-model.sh [--models-dir DIR]

The default destination is ./models. Downloads are explicit, resumable, and
published only after byte-count, SHA-256, and GGUF-magic validation.
EOF
}

models_dir="models"
while (($#)); do
  case "$1" in
    --models-dir)
      (($# >= 2)) || { echo "missing value for --models-dir" >&2; exit 2; }
      models_dir="$2"
      shift 2
      ;;
    --help|-h)
      usage
      exit 0
      ;;
    *)
      echo "unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

command -v curl >/dev/null || { echo "curl is required" >&2; exit 1; }
command -v sha256sum >/dev/null || { echo "sha256sum is required" >&2; exit 1; }
command -v od >/dev/null || { echo "od is required" >&2; exit 1; }

repo="Serveurperso/Qwen3-TTS-GGUF"
revision="b7ee2e8c7459c3bea99da23e3d178125a7d1713c"
base="https://huggingface.co/${repo}/resolve/${revision}"
mkdir -p "$models_dir"

# Reuse the layout used by existing local Qwen GGUF setups. Do not fetch a
# second copy simply because the pair is nested one level below the volume.
nested_dir="$models_dir/Qwen3-TTS-0.6B-GGUF"
if [[ -f "$nested_dir/qwen-talker-0.6b-base-Q4_K_M.gguf" && \
      -f "$nested_dir/qwen-tokenizer-12hz-Q4_K_M.gguf" ]]; then
  models_dir="$nested_dir"
elif [[ "$models_dir" == "models" && \
        -f "../../models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf" && \
        -f "../../models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf" ]]; then
  models_dir="../../models/Qwen3-TTS-0.6B-GGUF"
fi

download_one() {
  local name="$1" expected_size="$2" expected_sha="$3"
  local destination="$models_dir/$name" partial="$models_dir/$name.partial"
  local actual_size magic actual_sha

  if [[ -f "$destination" ]]; then
    actual_size="$(wc -c < "$destination")"
    actual_sha="$(sha256sum "$destination" | cut -d ' ' -f 1)"
    if [[ "$actual_size" == "$expected_size" && "$actual_sha" == "$expected_sha" ]]; then
      printf 'verified existing %s\n' "$destination"
      return
    fi
    echo "existing file failed validation: $destination" >&2
    exit 1
  fi

  if [[ -f "$partial" ]] && (( $(wc -c < "$partial") > expected_size )); then
    echo "partial file exceeds expected size; remove it and retry: $partial" >&2
    exit 1
  fi

  actual_size=0
  [[ -f "$partial" ]] && actual_size="$(wc -c < "$partial")"
  if [[ "$actual_size" != "$expected_size" ]]; then
    echo "Downloading $name from pinned revision $revision"
    curl --fail --location --show-error --continue-at - \
      --output "$partial" "$base/$name?download=true"
  fi

  actual_size="$(wc -c < "$partial")"
  if [[ "$actual_size" != "$expected_size" ]]; then
    echo "size validation failed for $name: expected $expected_size, got $actual_size" >&2
    exit 1
  fi
  actual_sha="$(sha256sum "$partial" | cut -d ' ' -f 1)"
  if [[ "$actual_sha" != "$expected_sha" ]]; then
    echo "SHA-256 validation failed for $name" >&2
    exit 1
  fi
  magic="$(od -An -N4 -tc "$partial" | tr -d ' \n')"
  if [[ "$magic" != "GGUF" ]]; then
    echo "GGUF magic validation failed for $name" >&2
    exit 1
  fi
  mv "$partial" "$destination"
  printf 'Installed %s\n' "$destination"
}

download_one \
  "qwen-talker-0.6b-base-Q4_K_M.gguf" \
  "628905056" \
  "4b468ec7b1f62b90ef4ca316c0aa57deadfd54b2cf9651703ea753cedaf04226"
download_one \
  "qwen-tokenizer-12hz-Q4_K_M.gguf" \
  "254974752" \
  "cf3788b4d50aaa665fb6e57c170396aae03a3555fea52d2b5d0cda902d658039"

printf 'Model pair is ready under %s\n' "$models_dir"
