#!/bin/sh
# Build native qemu-system-xtensa (Linux, in Docker) as a baseline.
# With slirp, so run-native.sh can give the firmware a network (PORT=...).
# Output: .work/native/qemu-system-xtensa
set -eu
cd "$(dirname "$0")"
./fetch-qemu.sh
mkdir -p .work/native

docker run --rm -v "$PWD/.work:/work" -w /work debian:12 bash -c '
  set -e
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends build-essential git pkg-config \
    ninja-build python3 python3-venv libglib2.0-dev libpixman-1-dev \
    libgcrypt20-dev zlib1g-dev ca-certificates libslirp-dev >/dev/null
  mkdir -p native/build && cd native/build
  ../../src/qemu/configure --target-list=xtensa-softmmu --enable-gcrypt \
    --enable-slirp --disable-sdl --disable-gtk --disable-vnc --disable-docs \
    --disable-user --disable-capstone --disable-werror --disable-rust \
    --disable-tools >/dev/null
  ninja qemu-system-xtensa
  cp qemu-system-xtensa ../
'
ls -lh .work/native/qemu-system-xtensa
