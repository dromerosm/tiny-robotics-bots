#!/bin/sh
# Make the five Photocall photos and send them to the board.
#
#   photos.sh <folder with photos> [host]
#
# Takes the first five pictures in the folder (JPG, HEIC, PNG...), sorted by
# name. Each one is turned the right way up (EXIF orientation), cropped to
# fill 320 x 240 with no stretching, and turned into RGB565 in the screen's
# byte order (153600 bytes). Then it goes to POST /photos?n=0..4 with the
# update token from CORES3_LITE_OTA_TOKEN (or ~/.secrets/cores3-lite.env).
# A PNG of each result is left next to the RGB565 file, to check by eye.
#
# macOS only: it uses sips. The originals are not changed.
set -eu
src="${1:?usage: photos.sh <folder with photos> [host]}"
host="${2:-cores3-lite.local}"
out="$(cd "$src" && pwd)/../photocall-out"
mkdir -p "$out"
if [ -z "${CORES3_LITE_OTA_TOKEN:-}" ] && [ -f "$HOME/.secrets/cores3-lite.env" ]; then
  . "$HOME/.secrets/cores3-lite.env"
fi
: "${CORES3_LITE_OTA_TOKEN:?set CORES3_LITE_OTA_TOKEN (the board prints it on USB at boot)}"

n=0
for f in "$src"/*; do
  [ "$n" -lt 5 ] || break
  case "$(printf '%s' "$f" | tr '[:upper:]' '[:lower:]')" in
    *.jpg|*.jpeg|*.heic|*.png|*.tif|*.tiff|*.bmp) ;;
    *) continue ;;
  esac
  tmp="$out/photo$n.bmp"
  sips -s format bmp "$f" --out "$tmp" >/dev/null
  # The right way up: EXIF orientation 3, 6 and 8 are 180, 90 and 270 degrees.
  case "$(sips -g orientation "$f" 2>/dev/null | awk '/orientation/ {print $2}')" in
    3) sips -r 180 "$tmp" >/dev/null ;;
    6) sips -r 90 "$tmp" >/dev/null ;;
    8) sips -r 270 "$tmp" >/dev/null ;;
  esac
  w=$(sips -g pixelWidth "$tmp" | awk '/pixelWidth/ {print $2}')
  h=$(sips -g pixelHeight "$tmp" | awk '/pixelHeight/ {print $2}')
  # Scale so it covers 320 x 240, then cut the middle.
  if [ $((w * 240)) -gt $((h * 320)) ]; then
    nh=240; nw=$(( (w * 240 + h - 1) / h ))
  else
    nw=320; nh=$(( (h * 320 + w - 1) / w ))
  fi
  sips -z "$nh" "$nw" "$tmp" >/dev/null
  sips -c 240 320 "$tmp" >/dev/null
  python3 -I - "$tmp" "$out/photo$n.rgb565" <<'EOF'
import struct, sys
d = open(sys.argv[1], 'rb').read()
off, = struct.unpack_from('<I', d, 10)
w, h = struct.unpack_from('<ii', d, 18)
bpp, = struct.unpack_from('<H', d, 28)
assert (w, abs(h)) == (320, 240) and bpp in (24, 32), (w, h, bpp)
step = bpp // 8
stride = (w * step + 3) & ~3
out = bytearray()
for y in range(240):
    row = (239 - y) if h > 0 else y  # BMP rows go bottom up when h > 0
    p = off + row * stride
    for x in range(320):
        b, g, r = d[p + x * step], d[p + x * step + 1], d[p + x * step + 2]
        v = (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
        out += bytes((v >> 8, v & 0xFF))  # high byte first, as the screen wants
open(sys.argv[2], 'wb').write(out)
EOF
  sips -s format png "$tmp" --out "$out/photo$n.png" >/dev/null
  rm -f "$tmp"
  printf 'photo %d: %s -> ' "$n" "$(basename "$f")"
  curl -s -m 60 -H "X-Token: $CORES3_LITE_OTA_TOKEN" --data-binary @"$out/photo$n.rgb565" \
    "http://$host/photos?n=$n" || echo "upload failed (is the board on, at $host?)"
  n=$((n + 1))
done
[ "$n" -gt 0 ] || { echo "no photos in $src"; exit 1; }
echo "previews in $out"
