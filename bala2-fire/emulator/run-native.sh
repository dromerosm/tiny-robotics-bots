#!/bin/sh
# Run a built firmware in native QEMU (Linux, in Docker) as an ESP32.
# Usage: ./run-native.sh [name] [seconds]   Default: hello_world, 20 s.
#
# With PORT=8099 the firmware gets a network over QEMU's Ethernet card
# (open_eth), and its port 80 is at http://127.0.0.1:8099 on this computer.
# The firmware must use that card: QEMU has no Wi-Fi radio for this chip.
#
# MACHINE=bala2-fire runs our robot machine (buttons, IMU, power chip, motor
# base and physics; see the README) with instruction counting, as the site
# does. The default is Espressif's plain "esp32" machine.
set -eu
cd "$(dirname "$0")"
NAME="${1:-hello_world}"
SECS="${2:-20}"
PUBLISH=""
NET="-nic none"
MACHINE="${MACHINE:-esp32}"
EXTRA=""
[ "$MACHINE" = bala2-fire ] && EXTRA="-icount shift=3"
if [ -n "${PORT:-}" ]; then
  PUBLISH="-p 127.0.0.1:$PORT:$PORT"
  NET="-nic user,model=open_eth,hostfwd=tcp:0.0.0.0:$PORT-:80"
fi

# shellcheck disable=SC2086
docker run --rm $PUBLISH -v "$PWD/.work:/work" -w /work debian:12 bash -c "
  apt-get update -qq && apt-get install -y -qq --no-install-recommends \
    libglib2.0-0 libpixman-1-0 libgcrypt20 libslirp0 >/dev/null
  timeout $SECS native/qemu-system-xtensa -nographic -machine $MACHINE $EXTRA -m 4M \
    -L src/qemu/pc-bios $NET \
    -drive file=fw/$NAME/build/flash.bin,if=mtd,format=raw || true
"
