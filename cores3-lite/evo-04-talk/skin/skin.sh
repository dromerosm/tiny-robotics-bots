#!/bin/sh
# Make a private avatar skin and send it to the board, or go back to the
# built-in knight.
#
#   skin/skin.sh <folder> [host]     the layers in <folder> (see make_skin.py)
#   skin/skin.sh --delete [host]     the built-in knight again
#
# The skin goes to the board's "skin" partition over Wi-Fi, never into git.
# Needs python3 with Pillow (set PYTHON to use another one) and the update
# token in CORES3_LITE_OTA_TOKEN (or ~/.secrets/cores3-lite.env).
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
src="${1:?usage: skin.sh <folder> | --delete [host]}"
host="${2:-cores3-lite.local}"
if [ -z "${CORES3_LITE_OTA_TOKEN:-}" ] && [ -f "$HOME/.secrets/cores3-lite.env" ]; then
  . "$HOME/.secrets/cores3-lite.env"
fi
: "${CORES3_LITE_OTA_TOKEN:?set CORES3_LITE_OTA_TOKEN (the board prints it on USB at boot)}"
if [ "$src" = "--delete" ]; then
  curl -sS -m 30 -X POST -H "X-Token: $CORES3_LITE_OTA_TOKEN" "http://$host/skin?delete=1"
  exit 0
fi
out="$(mktemp -d)/skin.bin"
"${PYTHON:-python3}" "$here/make_skin.py" "$src" "$out"
curl -sS -m 120 -H "X-Token: $CORES3_LITE_OTA_TOKEN" --data-binary @"$out" "http://$host/skin"
