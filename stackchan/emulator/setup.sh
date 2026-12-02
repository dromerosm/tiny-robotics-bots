#!/bin/sh
# Install esp-emu into .work/bin and pull the ESP-IDF Docker image.
set -eu
cd "$(dirname "$0")"
. ./versions.env

mkdir -p .work/bin
curl -fsSL "https://raw.githubusercontent.com/espressif/esp-emulator/v${ESP_EMU_VERSION}/install.sh" \
  | sh -s -- --version "$ESP_EMU_VERSION" --bin-dir "$PWD/.work/bin" --quiet
.work/bin/esp-emu --version

docker pull "$IDF_IMAGE"
