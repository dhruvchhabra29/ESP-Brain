#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
set --
case "$(uname -s)" in
    Darwin*) ;;
    MINGW*|MSYS*) ;;
    *) set -- -lcrypto -lm ;;
esac
"${CC:-cc}" -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Werror \
    -I firmware/components/storage/include \
    firmware/components/storage/record_store.c firmware/components/storage/contribution.c firmware/components/storage/vault.c \
    firmware/components/storage/brain_guard.c firmware/components/storage/brain_context.c \
    firmware/components/storage/brain_keeper.c firmware/components/storage/brain_health.c \
    firmware/components/storage/brain_cache.c \
    firmware/components/storage/brain_vector.c firmware/components/storage/brain_embedding.c \
    tests/host/test_record_store.c \
    "$@" -o "$scratch/record_store"
"$scratch/record_store" "$scratch"
