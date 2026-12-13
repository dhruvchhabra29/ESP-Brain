#!/usr/bin/env bash
# ESP Brain development environment activation script.
#
# Usage:
#   source esp-env.sh          # activate in current shell
#   ./esp-env.sh idf.py -C firmware build   # run a single command
#
# Machine-specific paths are read from ESP_ENV_IDF_PATH, ESP_ENV_IDF_PYTHON_ENV,
# ESP_ENV_XTENSA_TOOLCHAIN, and ESP_ENV_SERIAL_PORT with sensible defaults.
set -euo pipefail

# --- Machine-specific paths (override via environment) ---
: "${ESP_ENV_IDF_PATH:=${HOME}/esp/esp-idf-v5.5.6}"
: "${ESP_ENV_IDF_PYTHON_ENV:=${HOME}/.espressif/python_env/idf5.5_py3.9_env}"
: "${ESP_ENV_XTENSA_TOOLCHAIN:=${HOME}/.espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin}"
: "${ESP_ENV_SERIAL_PORT:=/dev/cu.usbmodem5AB90796581}"

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# --- Validate required resources exist ---
for path in "$ESP_ENV_IDF_PATH" "$ESP_ENV_IDF_PYTHON_ENV" "$ESP_ENV_XTENSA_TOOLCHAIN"; do
  if [ ! -e "$path" ]; then
    echo "error: required path not found: $path" >&2
    echo "  Set ESP_ENV_IDF_PATH, ESP_ENV_IDF_PYTHON_ENV, ESP_ENV_XTENSA_TOOLCHAIN accordingly." >&2
    return 1 2>/dev/null || exit 1
  fi
done

# --- ESP-IDF v5.5.6 ---
export IDF_PATH="$ESP_ENV_IDF_PATH"
export IDF_TARGET=esp32s3

# --- IDF Python environment (Python 3.9.6) ---
export IDF_PYTHON_ENV_PATH="$ESP_ENV_IDF_PYTHON_ENV"
export PATH="$ESP_ENV_IDF_PYTHON_ENV/bin:$ESP_ENV_XTENSA_TOOLCHAIN:$IDF_PATH/tools:$PATH"

# --- Remove conflicting PYTHONPATH (Hermes venv Python 3.14 shadows IDF Python 3.9) ---
unset PYTHONPATH

echo "ESP Brain environment activated:"
echo "  IDF_PATH=$IDF_PATH"
echo "  IDF_TARGET=$IDF_TARGET"
echo "  Python: $(python --version 2>&1) ($(which python))"
echo "  idf.py: $(idf.py --version 2>&1 | head -1)"
echo "  Serial port: $ESP_ENV_SERIAL_PORT"
echo "  Repo: $REPO_ROOT"

# If invoked with arguments, run them and exit; otherwise leave shell activated.
if [ "$#" -gt 0 ]; then
  exec "$@"
fi
