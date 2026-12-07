#!/bin/sh
# Build the same checkout twice, in distinct output directories, with the pinned ESP-IDF.
set -eu
cd "$(dirname "$0")/.."
test -n "${IDF_PATH:-}"
if [ "$#" -ne 1 ]; then
    printf '%s\n' 'Usage: sh tests/release_build.sh /path/to/a/new/build-root' >&2
    exit 2
fi
mkdir "$1"
release_build_root=$(cd "$1" && pwd -P)
for variant in first second; do
    python "$IDF_PATH/tools/idf.py" -C firmware -B "$release_build_root/$variant" \
        "-DSDKCONFIG=$release_build_root/$variant.sdkconfig" -DIDF_TARGET=esp32s3 build
done
for image in esp_brain.bin bootloader/bootloader.bin partition_table/partition-table.bin; do
    cmp "$release_build_root/first/$image" "$release_build_root/second/$image"
done
python - "$release_build_root/first" <<'PY'
import hashlib
import sys
from pathlib import Path
root = Path(sys.argv[1])
for file in ("esp_brain.bin", "bootloader/bootloader.bin", "partition_table/partition-table.bin"):
    print(f"{hashlib.sha256((root / file).read_bytes()).hexdigest()}  {file}")
PY
