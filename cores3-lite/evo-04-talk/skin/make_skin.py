#!/usr/bin/env python3
# Turn a folder of avatar layers into a skin for 04-talk.
#
#   make_skin.py <folder> <out.bin>
#
# The folder has skin.json and PNG files (knight.py writes one):
#
#   {"base": "base.png",                 the whole screen, 320 x 240
#    "eyes_rect": [x, y, w, h], "eyes": [8 PNGs, w x h each],
#    "mouth_rect": [x, y, w, h], "mouths": [2 to 8 PNGs, w x h each],
#    "icon": "icon.png"}                 the menu tile, up to 140 x 110, with alpha
#
# The eye frames, in this order: open, half, closed, left, right, up, dim,
# squint. The mouth frames go from shut to wide open. The two rects must not
# overlap. The base shows the face with the eyes and mouth as they look when
# no frame is drawn (dark slots work best).
#
# Out: a header (see skin.h) and the pixels as RGB565, high byte first (the
# screen's order), with 4 x 4 ordered dithering so gradients show no bands.
# Needs Pillow.
import json
import os
import struct
import sys

from PIL import Image

W, H = 320, 240
EYES = 8
MENU_BG = (0xEE, 0xEE, 0xEF)  # C_BG in gfx.h: the icon is put on it
BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def rgb565(img):
    img = img.convert("RGB")
    px = img.load()
    out = bytearray()
    for y in range(img.height):
        for x in range(img.width):
            r, g, b = px[x, y]
            t = BAYER[y % 4][x % 4] / 16.0 - 0.5
            r = min(255, max(0, round(r + t * 8)))
            g = min(255, max(0, round(g + t * 4)))
            b = min(255, max(0, round(b + t * 8)))
            v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
            out += struct.pack(">H", v)
    return out


def load(folder, name, size=None):
    img = Image.open(os.path.join(folder, name))
    if size and img.size != tuple(size):
        sys.exit(f"{name}: {img.size[0]} x {img.size[1]}, should be {size[0]} x {size[1]}")
    return img


def check_rect(name, r):
    x, y, w, h = r
    if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > W or y + h > H:
        sys.exit(f"{name} {r} is not inside the screen")


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: make_skin.py <folder> <out.bin>")
    folder, out = sys.argv[1], sys.argv[2]
    with open(os.path.join(folder, "skin.json")) as f:
        j = json.load(f)
    er, mr = j["eyes_rect"], j["mouth_rect"]
    check_rect("eyes_rect", er)
    check_rect("mouth_rect", mr)
    if not (er[0] + er[2] <= mr[0] or mr[0] + mr[2] <= er[0] or er[1] + er[3] <= mr[1]
            or mr[1] + mr[3] <= er[1]):
        sys.exit("eyes_rect and mouth_rect overlap")
    if len(j["eyes"]) != EYES:
        sys.exit(f"eyes: give {EYES} frames (open, half, closed, left, right, up, dim, squint)")
    if not 2 <= len(j["mouths"]) <= 8:
        sys.exit("mouths: give 2 to 8 frames")
    icon = load(folder, j["icon"]).convert("RGBA")
    if icon.width > 140 or icon.height > 110:
        sys.exit("icon: at most 140 x 110")
    tile = Image.new("RGBA", icon.size, MENU_BG + (255,))
    tile.alpha_composite(icon)

    data = rgb565(load(folder, j["base"], (W, H)))
    for e in j["eyes"]:
        data += rgb565(load(folder, e, er[2:]))
    for m in j["mouths"]:
        data += rgb565(load(folder, m, mr[2:]))
    data += rgb565(tile)
    # skin_hdr_t in skin.h: 32 bytes, little-endian.
    header = struct.pack("<4sIHH4H4HHH", b"SKN1", 32 + len(data), EYES, len(j["mouths"]), *er,
                         *mr, icon.width, icon.height)
    with open(out, "wb") as f:
        f.write(header + data)
    print(f"{out}: {32 + len(data)} bytes")


if __name__ == "__main__":
    main()
