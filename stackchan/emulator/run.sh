#!/bin/sh
# Run a built example in esp-emu as an ESP32-S3.
# Usage: ./run.sh [name] [extra esp-emu options]
# Default: hello_world, stops after 20 s or when it prints "Restarting now."
set -eu
cd "$(dirname "$0")"

NAME="${1:-hello_world}"
[ $# -gt 0 ] && shift
BUILD=".work/$NAME/build"

if [ $# -eq 0 ]; then
  set -- --timeout 20s --exit-on "Restarting now."
fi

exec .work/bin/esp-emu --chip esp32s3 \
  --firmware "$BUILD/merged-binary.bin" \
  --elf "$BUILD/$NAME.elf" \
  "$@"
