#!/bin/sh
# Build qemu-system-xtensa as WebAssembly (Emscripten, in Docker), with the
# Wasm JIT backend. The source tree carries the recipe for the dependencies
# (glib, pixman, zlib, libffi, libgcrypt); we only build the xtensa target.
# Output: .work/wasm/ (qemu-system-xtensa.js and .wasm, the ESP32 ROMs, COPYING)
# Dependencies and objects live in the Docker volume tiny-robotics-qemu-wasm (a Linux
# file system: some tarballs do not extract on the macOS bind mount). Remove
# it with: docker volume rm tiny-robotics-qemu-wasm
set -eu
cd "$(dirname "$0")"
. ./versions.env
./fetch-qemu.sh
mkdir -p .work/wasm
WASM_VOLUME=tiny-robotics-qemu-wasm

docker run --rm -v "$PWD/.work:/work" \
  -v "$WASM_VOLUME:/work/src/qemu/build-wasm-deps" -w /work/src/qemu "$EMSDK_IMAGE" bash -c '
  set -euo pipefail
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends autoconf automake libtool \
    libltdl-dev pkg-config ninja-build python3-venv bzip2 xz-utils \
    libglib2.0-dev-bin >/dev/null
  JOBS=$(nproc) eink-qemu/wasm/build-deps.sh

  # Same flags as eink-qemu/wasm/build.sh (32-bit address mode, no Memory64
  # needed in the browser), but only the xtensa target.
  ROOT=$PWD
  SYSROOT=$ROOT/build-wasm-deps/sysroot-wasm64
  export EM_CACHE=$ROOT/build-wasm-deps/em-cache
  export PKG_CONFIG_PATH=$SYSROOT/lib/pkgconfig PKG_CONFIG_LIBDIR=$SYSROOT/lib/pkgconfig
  export EM_PKG_CONFIG_PATH=$PKG_CONFIG_PATH EM_PKG_CONFIG_LIBDIR=$PKG_CONFIG_PATH
  export CPATH=$SYSROOT/include
  CFLAGS="-O3 -pthread -DWASM_BIGINT -sMEMORY64=2 -sSUPPORT_LONGJMP=wasm"
  LDFLAGS="-pthread -sWASM_BIGINT -sASYNCIFY=1 -sMEMORY64=2 -sSUPPORT_LONGJMP=wasm -L$SYSROOT/lib"
  L="-O3 -g2 $LDFLAGS -sPROXY_TO_PTHREAD=1 -sFORCE_FILESYSTEM=1 -sALLOW_TABLE_GROWTH=1"
  L="$L -sALLOW_MEMORY_GROWTH=0 -sINITIAL_MEMORY=268435456 -sMAXIMUM_MEMORY=2147483648"
  L="$L -sSTACK_SIZE=8388608 -sASYNCIFY_STACK_SIZE=1048576"
  L="$L -sEXIT_RUNTIME=1 -sEXPORT_ES6=0 -sENVIRONMENT=web,worker,node -sASYNCIFY_IMPORTS=ffi_call_js"
  L="$L -sEXPORTED_RUNTIME_METHODS=addFunction,removeFunction,TTY,FS -lnodefs.js"
  L="$L --js-library $ROOT/eink-qemu/wasm/clock-origin.js --pre-js $ROOT/eink-qemu/wasm/net.js"
  [ -f eink-qemu/wasm/node-fs.js ] && L="$L --pre-js $ROOT/eink-qemu/wasm/node-fs.js"

  mkdir -p build-wasm-deps/qemu-build && cd build-wasm-deps/qemu-build
  emconfigure "$ROOT/configure" \
    --static --cpu=wasm64 --disable-tools --enable-wasm64-32bit-address-limit \
    --target-list=xtensa-softmmu \
    --disable-sdl --disable-opengl --enable-gcrypt --disable-slirp --disable-vnc \
    --disable-gtk --disable-docs --disable-user --disable-capstone --disable-werror \
    --disable-gnutls --disable-nettle --disable-rust --disable-plugins \
    --disable-strip --disable-pie --disable-debug-info \
    -Doptimization=3 -Dc_args="$CFLAGS" -Dcpp_args="$CFLAGS" \
    -Dc_link_args="$L" -Dcpp_link_args="$L"
  grep -q "^#define HOST_WASM64 1" config-host.h
  ! grep -q "^#define CONFIG_TCG_INTERPRETER 1" config-host.h
  ninja -j$(nproc) qemu-system-xtensa.js
  cp qemu-system-xtensa.js qemu-system-xtensa.wasm /work/wasm/
  # The ROMs and the license travel with the binary (the website serves them together).
  cp "$ROOT/pc-bios/esp32-v3-rom.bin" "$ROOT/pc-bios/esp32-v3-rom-app.bin" "$ROOT/COPYING" /work/wasm/
'
ls -lh .work/wasm/qemu-system-xtensa.*
