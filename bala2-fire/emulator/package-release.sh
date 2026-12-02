#!/bin/sh
# Pack the WebAssembly QEMU (classic ESP32, for BALA2 Fire) into one release
# asset: qemu-esp32-wasm.tar.gz. Build it first with ./build-wasm.sh.
#
#   ./package-release.sh [output folder]     (default: .work/release)
#
# The archive has these files, with no folder around them:
#   qemu-system-xtensa.js, qemu-system-xtensa.wasm   the emulator
#   esp32-v3-rom.bin, esp32-v3-rom-app.bin           Espressif's ESP32 ROMs
#   COPYING                                          QEMU's license (GPLv2)
#   SOURCE.txt                                       the exact source and recipe
set -eu
cd "$(dirname "$0")"
. ./versions.env
IN=.work/wasm
OUT="${1:-.work/release}"
FILES="qemu-system-xtensa.js qemu-system-xtensa.wasm esp32-v3-rom.bin esp32-v3-rom-app.bin COPYING"

for f in $FILES; do
  [ -f "$IN/$f" ] || { echo "missing $IN/$f: run ./build-wasm.sh first" >&2; exit 1; }
done

# The build id comes from the content. The site uses it as a folder name, so
# browsers never mix cached files from two builds.
if command -v sha256sum >/dev/null 2>&1; then
  id="$(cat "$IN/qemu-system-xtensa.wasm" "$IN/qemu-system-xtensa.js" | sha256sum | cut -c1-12)"
else
  id="$(cat "$IN/qemu-system-xtensa.wasm" "$IN/qemu-system-xtensa.js" | shasum -a 256 | cut -c1-12)"
fi

# QEMU is GPLv2: point to the exact source and include the build recipe.
{
  cat <<TXT
QEMU for the classic ESP32, compiled to WebAssembly
====================================================

This archive holds QEMU, compiled to WebAssembly. The ESP32 emulator on
https://robotics.diegoromero.es/emulator/ runs it.
QEMU is free software under the GNU General Public License, version 2.
The license text is in COPYING in this archive (the website serves it
as LICENSE.txt, next to this file).

Source code
-----------
We build the binary from this exact commit:

  Repository: ${QEMU_REPO%.git}
  Commit:     $QEMU_COMMIT
  Browse:     ${QEMU_REPO%.git}/tree/$QEMU_COMMIT
  Download:   ${QEMU_REPO%.git}/archive/$QEMU_COMMIT.tar.gz

The repository is our fork of eink-qemu (https://github.com/serialx/eink-qemu).
That tree is upstream QEMU 11.1.2 with Espressif's ESP32 models
(from https://github.com/espressif/qemu) and Kohei Tokunaga's WebAssembly
backend (from https://github.com/ktock/qemu-wasm). The ROM files are
Espressif's ESP32 ROM images, from the same tree (pc-bios/).

Our changes
-----------
The commit above is on our branch bala2-fire-devices. Compared with eink-qemu
(commit b19981b3633f7b3a87bd3be8118e2af46de9ebdc) it adds:

- A machine for M5Stack's BALA2 Fire robot, "bala2-fire": the "esp32"
  machine plus the robot's board (hw/xtensa/esp32.c). The "esp32" machine
  itself stays as it was.
- A GPIO model for the classic ESP32, used only by that machine
  (hw/gpio/esp32_gpio.c), with the robot's three buttons.
- Models of the chips on the robot's I2C bus: the MPU-6886 IMU
  (hw/misc/mpu6886.c), the IP5306 power chip (hw/misc/ip5306.c) and the
  BALA2 motor base, with a model of how the robot moves (hw/misc/bala2_fire.c).
- Register stubs that let the Wi-Fi driver start on that machine (no radio).
- In the ESP32 I2C controller (hw/i2c/esp32_i2c.c): command lists that wait
  for the CPU to fill or drain the FIFO, as the chip does.
- With -icount (accel/tcg): a shorter round-robin time slice, and a switch
  the bala2-fire machine sets so guest timers stay on time on a slow host.

The site runs the "bala2-fire" machine. See the commit history of the
branch for every change.

How it is built
---------------
Toolchain: Docker image $EMSDK_IMAGE (Emscripten).
Build id: $id

These are the two files that drive the build, from
bala2-fire/emulator/ in https://github.com/dromerosm/tiny-robotics-bots.

TXT
  echo "--- versions.env ---"
  cat versions.env
  echo
  echo "--- build-wasm.sh ---"
  cat build-wasm.sh
} > "$IN/SOURCE.txt"

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
# GNU tar (CI): fixed order, owner and date, so the same build packs the same.
if tar --version 2>/dev/null | grep -q 'GNU tar'; then
  tar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 \
    -C "$IN" -cf - $FILES SOURCE.txt | gzip -n > "$OUT/qemu-esp32-wasm.tar.gz"
else
  tar -C "$IN" -cf - $FILES SOURCE.txt | gzip -n > "$OUT/qemu-esp32-wasm.tar.gz"
fi
echo "QEMU build $id -> $OUT/qemu-esp32-wasm.tar.gz"
