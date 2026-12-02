#!/bin/sh
# Run a built firmware in the WebAssembly QEMU, under Node (no browser).
# Usage: ./run-wasm-node.sh [name] [seconds]   Default: hello_world, 60 s.
# Node sees the host file system under /host. The UART goes to a file
# (.work/uart.log), because -serial stdio prints nothing under Node.
# MACHINE=bala2-fire runs our robot machine, as in run-native.sh.
set -eu
cd "$(dirname "$0")"
NAME="${1:-hello_world}"
SECS="${2:-60}"
MACHINE="${MACHINE:-esp32}"
EXTRA=""
[ "$MACHINE" = bala2-fire ] && EXTRA="-icount shift=3"
W="$PWD/.work"
cp "$W/fw/$NAME/build/flash.bin" "$W/fw/$NAME/build/flash.run.bin"
: > "$W/uart.log"
tail -f "$W/uart.log" &
TAIL=$!

# macOS has no timeout(1); perl alarm does the same.
perl -e 'alarm shift; exec @ARGV' "$SECS" node "$W/wasm/qemu-system-xtensa.js" \
  -L "/host$W/src/qemu/pc-bios" \
  -machine "$MACHINE" $EXTRA -m 4M \
  -drive "file=/host$W/fw/$NAME/build/flash.run.bin,if=mtd,format=raw" \
  -chardev "file,id=uart,path=/host$W/uart.log" -serial chardev:uart \
  -display none -monitor none || true
kill "$TAIL" 2>/dev/null || true
