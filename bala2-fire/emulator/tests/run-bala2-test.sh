#!/bin/sh
# Run tests/bala2_test.py against native QEMU in Docker.
# Usage: ./run-bala2-test.sh <image in .work/test> <scenario>
set -eu
cd "$(dirname "$0")/.."
docker run --rm -e PHYS="${PHYS:-}" -e TRACE=${TRACE:-} -e QEMU_EXTRA="${QEMU_EXTRA:-}" -v "$PWD/.work:/work" -v "$PWD/tests:/tests:ro" -w /work debian:12 bash -c "
  apt-get update -qq && apt-get install -y -qq --no-install-recommends libglib2.0-0 \
    libpixman-1-0 libgcrypt20 libslirp0 python3 >/dev/null 2>&1
  cp test/$1 /tmp/flash.bin
  python3 /tests/bala2_test.py native/qemu-system-xtensa src/qemu/pc-bios /tmp/flash.bin $2
"
