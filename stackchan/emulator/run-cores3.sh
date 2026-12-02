#!/bin/sh
# Run a merged ESP32-S3 image in esp-emu with a CoreS3 profile:
# 8 MB PSRAM and stub I2C devices for the CoreS3 and the StackChan base,
# so firmware gets past the chip checks at boot.
# Usage: ./run-cores3.sh path/to/merged.bin [extra esp-emu options]
# Set I2C_PORT to move the devices to another port (default 1, the internal bus).
set -eu
cd "$(dirname "$0")"

[ $# -ge 1 ] || { echo "usage: $0 firmware.bin [esp-emu options]" >&2; exit 1; }
FW="$1"
shift
P="${I2C_PORT:-1}"

exec .work/bin/esp-emu --chip esp32s3 --firmware "$FW" --psram-size 8M \
  --i2c-dev "$P:0x34,reg=0x03=0x4a,reg=0x01=0x00,reg=0xa4=0x50" \
  --i2c-dev "$P:0x58,reg=0x10=0x23" \
  --i2c-dev "$P:0x38,fill=0,reg=0xa3=0x64,reg=0xa6=0x01,reg=0xa8=0x11" \
  --i2c-dev "$P:0x69,reg=0x00=0x24,reg=0x21=0x01" \
  --i2c-dev "$P:0x23,reg=0x86=0x92,reg=0x87=0x05" \
  --i2c-dev "$P:0x21,reg=0x00=0x9b" \
  --i2c-dev "$P:0x51,fill=0" \
  --i2c-dev "$P:0x40" \
  --i2c-dev "$P:0x36" \
  --i2c-dev "$P:0x6f,fill=0,reg=0x02=0x41" \
  --i2c-dev "$P:0x68,fill=0" \
  "$@"
