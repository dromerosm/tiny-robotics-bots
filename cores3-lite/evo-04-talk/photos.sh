#!/bin/sh
# Make the five slideshow photos and send them to the board.
#
#   photos.sh <folder with photos> [host]
#
# Takes the first five pictures in the folder (JPG, HEIC, PNG...), sorted by
# name, and makes each one 320 x 240:
#
# - With faces (frame.swift, macOS Vision): the largest 4:3 window around the
#   people, with room for hair and shoulders. If they do not fit (two heads one
#   above the other in a tall photo), they are shown whole on a blurred copy.
# - With no face: cropped in the middle to fill the screen, or, for a portrait
#   photo, shown whole on a blurred copy.
#
# Colors are turned into sRGB (iPhone photos are Display P3; the screen is
# close to sRGB), and the RGB565 is dithered (4 x 4 Bayer), so skies and skin
# show no bands. Then it goes to POST /photos?n=0..4 with the update token
# from CORES3_LITE_OTA_TOKEN (or ~/.secrets/cores3-lite.env). A PNG of each
# result is left next to the RGB565 file, to check by eye.
#
# macOS only: it uses sips and swiftc. The originals are not changed.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
src="${1:?usage: photos.sh <folder with photos> [host]}"
host="${2:-cores3-lite.local}"
out="$(cd "$src" && pwd)/../photocall-out"
mkdir -p "$out"
if [ -z "${CORES3_LITE_OTA_TOKEN:-}" ] && [ -f "$HOME/.secrets/cores3-lite.env" ]; then
  . "$HOME/.secrets/cores3-lite.env"
fi
: "${CORES3_LITE_OTA_TOKEN:?set CORES3_LITE_OTA_TOKEN (the board prints it on USB at boot)}"
srgb="/System/Library/ColorSync/Profiles/sRGB Profile.icc"
frame="$out/.frame"
swiftc -O "$here/frame.swift" -o "$frame"

n=0
for f in "$src"/*; do
  [ "$n" -lt 5 ] || break
  case "$(printf '%s' "$f" | tr '[:upper:]' '[:lower:]')" in
    *.jpg|*.jpeg|*.heic|*.png|*.tif|*.tiff|*.bmp) ;;
    *) continue ;;
  esac
  printf 'photo %d: %s: ' "$n" "$(basename "$f")"
  tmp="$out/photo$n.bmp"
  fg=""
  if "$frame" "$f" "$out/photo$n.png"; then
    sips -s format bmp "$out/photo$n.png" --out "$tmp" >/dev/null
  else
    [ $? -eq 2 ] || exit 1
    echo "no face, middle crop"
    sips -s format bmp --matchTo "$srgb" "$f" --out "$tmp" >/dev/null
    # The right way up: EXIF orientation 3, 6 and 8 are 180, 90 and 270 degrees.
    case "$(sips -g orientation "$f" 2>/dev/null | awk '/orientation/ {print $2}')" in
      3) sips -r 180 "$tmp" >/dev/null ;;
      6) sips -r 90 "$tmp" >/dev/null ;;
      8) sips -r 270 "$tmp" >/dev/null ;;
    esac
    w=$(sips -g pixelWidth "$tmp" | awk '/pixelWidth/ {print $2}')
    h=$(sips -g pixelHeight "$tmp" | awk '/pixelHeight/ {print $2}')
    if [ "$h" -gt "$w" ]; then
      fg="$out/fg$n.bmp" # portrait: whole, on a blurred copy
      cp "$tmp" "$fg"
      sips -Z 240 "$fg" >/dev/null
    fi
    # Scale so it covers 320 x 240, then cut the middle. For a portrait photo
    # this is the background: shrunk to 32 x 24 and back, which blurs it.
    if [ $((w * 240)) -gt $((h * 320)) ]; then
      nh=240; nw=$(( (w * 240 + h - 1) / h ))
    else
      nw=320; nh=$(( (h * 320 + w - 1) / w ))
    fi
    sips -z "$nh" "$nw" "$tmp" >/dev/null
    sips -c 240 320 "$tmp" >/dev/null
    if [ -n "$fg" ]; then
      sips -z 24 32 "$tmp" >/dev/null
      sips -z 240 320 "$tmp" >/dev/null
    fi
  fi
  python3 -I - "$tmp" "$out/photo$n.rgb565" "$fg" <<'EOF'
import struct, sys

def load(path):
    d = open(path, 'rb').read()
    off, = struct.unpack_from('<I', d, 10)
    w, h = struct.unpack_from('<ii', d, 18)
    bpp, = struct.unpack_from('<H', d, 28)
    assert bpp in (24, 32), bpp
    step, stride = bpp // 8, ((w * (bpp // 8)) + 3) & ~3
    rows = []
    for y in range(abs(h)):
        p = off + ((abs(h) - 1 - y) if h > 0 else y) * stride  # BMP rows go bottom up when h > 0
        rows.append([(d[p + x * step + 2], d[p + x * step + 1], d[p + x * step]) for x in range(w)])
    return w, abs(h), rows

w, h, img = load(sys.argv[1])
assert (w, h) == (320, 240), (w, h)
if len(sys.argv) > 3 and sys.argv[3]:
    img = [[(r * 55 // 100, g * 55 // 100, b * 55 // 100) for r, g, b in row] for row in img]  # darker
    fw, fh, fg = load(sys.argv[3])
    x0, y0 = (320 - fw) // 2, (240 - fh) // 2
    for y in range(fh):
        img[y0 + y][x0:x0 + fw] = fg[y]

# RGB565 keeps 5, 6 and 5 bits. A 4 x 4 Bayer pattern spreads the lost bits,
# so smooth areas (sky, skin) show no bands.
bayer = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]
out, px = bytearray(), bytearray()
for y, row in enumerate(img):
    for x, (r, g, b) in enumerate(row):
        t = bayer[y & 3][x & 3] / 16.0
        r5 = min(31, int(r / 255 * 31 + t))
        g6 = min(63, int(g / 255 * 63 + t))
        b5 = min(31, int(b / 255 * 31 + t))
        v = r5 << 11 | g6 << 5 | b5
        out += bytes((v >> 8, v & 0xFF))  # high byte first, as the screen wants
        px += bytes((b5 * 255 // 31, g6 * 255 // 63, r5 * 255 // 31))  # what the screen will show
open(sys.argv[2], 'wb').write(out)
open(sys.argv[1], 'wb').write(b'BM' + struct.pack('<IHHI', 54 + len(px), 0, 0, 54)
                             + struct.pack('<IiiHHIIiiII', 40, 320, -240, 1, 24, 0, len(px), 2835, 2835, 0, 0) + px)
EOF
  sips -s format png "$tmp" --out "$out/photo$n.png" >/dev/null
  rm -f "$tmp" "$fg"
  printf '  upload: '
  curl -s -m 60 -H "X-Token: $CORES3_LITE_OTA_TOKEN" --data-binary @"$out/photo$n.rgb565" \
    "http://$host/photos?n=$n" || echo "failed (is the board on, at $host?)"
  n=$((n + 1))
done
rm -f "$frame"
[ "$n" -gt 0 ] || { echo "no photos in $src"; exit 1; }
echo "previews (as the screen shows them) in $out"
