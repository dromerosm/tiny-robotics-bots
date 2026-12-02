#!/bin/sh
# Build an ESP-IDF example for the classic ESP32 (BALA2 Fire's chip) in Docker.
# Usage: ./build-fw.sh [example path under $IDF_PATH/examples]
# Default: get-started/hello_world. Output: .work/fw/<name>/build/flash.bin
# (a full 16 MB flash image, like the Fire). sdkconfig.fire sets the board.
set -eu
cd "$(dirname "$0")"
. ./versions.env

EXAMPLE="${1:-get-started/hello_world}"
NAME="$(basename "$EXAMPLE")"
mkdir -p .work/fw

cp sdkconfig.fire .work/fw/
docker run --rm -v "$PWD/.work/fw:/work" -w /work "$IDF_IMAGE" bash -c "
  set -e
  rm -rf '$NAME'
  cp -r \"\$IDF_PATH/examples/$EXAMPLE\" '$NAME'
  cd '$NAME'
  # Trimmed examples leave out esp_psram, so the PSRAM option would be lost.
  sed -i 's/MINIMAL_BUILD ON/MINIMAL_BUILD OFF/' CMakeLists.txt
  D=../sdkconfig.fire
  [ -f sdkconfig.defaults ] && D=\"sdkconfig.defaults;\$D\"
  export SDKCONFIG_DEFAULTS=\"\$D\"
  idf.py set-target esp32
  idf.py build
  idf.py merge-bin --fill-flash-size 16MB -o flash.bin
"
ls -lh ".work/fw/$NAME/build/flash.bin"
