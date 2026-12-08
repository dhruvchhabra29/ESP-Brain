#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
sdk=${1:-${IDF_PATH:-}}
if [ ! -f "$sdk/components/json/cJSON/cJSON.c" ]; then
    printf '%s\n' 'Provide the pinned ESP-IDF v5.5.6 checkout as the first argument or IDF_PATH.' >&2
    exit 2
fi
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
json="$sdk/components/json/cJSON"
"${CC:-cc}" -D_POSIX_C_SOURCE=200809L -DCJSON_NESTING_LIMIT=16 -std=c11 -Wall -Wextra -Werror \
    -I firmware/components/intelligence/include -I firmware/components/intelligence -I "$json" \
    firmware/components/intelligence/brain_intelligence.c firmware/components/intelligence/ai_mock.c \
    "$json/cJSON.c" tests/host/test_inference.c -o "$scratch/inference" -lm
"$scratch/inference"
