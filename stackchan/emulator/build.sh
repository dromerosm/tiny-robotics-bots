#!/bin/sh
# Build an ESP-IDF example for ESP32-S3 inside Docker.
# Usage: ./build.sh [example path under $IDF_PATH/examples]
# Default: get-started/hello_world. Output: .work/<name>/build/merged-binary.bin
set -eu
cd "$(dirname "$0")"
. ./versions.env

EXAMPLE="${1:-get-started/hello_world}"
NAME="$(basename "$EXAMPLE")"
mkdir -p .work

docker run --rm -v "$PWD/.work:/work" -w /work "$IDF_IMAGE" bash -c "
  set -e
  rm -rf '$NAME'
  cp -r \"\$IDF_PATH/examples/$EXAMPLE\" '$NAME'
  cd '$NAME'
  idf.py set-target esp32s3
  idf.py build
  idf.py merge-bin
"
ls -lh ".work/$NAME/build/merged-binary.bin"
