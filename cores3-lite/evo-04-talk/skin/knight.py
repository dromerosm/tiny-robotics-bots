#!/usr/bin/env python3
"""Make the avatar layers for 04-talk from knight.jpg.

    knight.py <out folder>

knight.jpg is our own picture of an armoured knight's helmet, made with
OpenAI's image model (gpt-image-2.6-flare) from the prompt in
knight-prompt.txt, on 2026-12-03. Its lenses and its breathing grille are
dark. This script lights them: red lenses that look around, blink and squint,
and a grille that glows with the voice. It writes what make_skin.py packs:
base.png, eyes_<name>.png (8), mouth_<n>.png (6), icon.png and skin.json.
Needs Pillow.
"""
import json
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
W, H = 320, 240
# The part of the 1024 x 1024 picture that goes on the screen (4:3), a bit
# below the top, so the grille ends above the status line.
CROP = (0, 40, 1024, 808)
K = W / (CROP[2] - CROP[0])  # picture to screen: 0.3125

# In picture pixels, inside CROP: the two lenses and the grille.
LENSES = [(373, 345), (653, 345)]
LENS_R = 60
GRILLE = [(460, 467), (567, 467), (593, 653), (440, 653)]  # top left, clockwise

# Where the frames go on the screen: x, y, w, h. They must not overlap.
EYES_RECT = (84, 74, 152, 66)
MOUTH_RECT = (128, 140, 66, 72)
EYES = [  # name, how open (0..1), top cut (0..1), gaze x, gaze y, brightness
    ("open", 1.0, 0.0, 0, 0, 1.0),
    ("half", 0.45, 0.0, 0, 0, 1.0),
    ("closed", 0.08, 0.0, 0, 0, 0.8),
    ("left", 1.0, 0.0, -1, 0, 1.0),
    ("right", 1.0, 0.0, 1, 0, 1.0),
    ("up", 1.0, 0.0, 0, -1, 1.0),
    ("dim", 1.0, 0.0, 0, 0, 0.3),
    ("squint", 1.0, 0.55, 0, 0.3, 1.0),
]
MOUTHS = 6

CORE = (255, 236, 200)
RED = (255, 62, 28)
HALO = (215, 28, 16)


def dark_mask(img, limit):
    """White where the picture is darker than limit: the lens glass, the slots."""
    return img.convert("L").point(lambda v: 255 if v < limit else 0)


def solid(color, size):
    return Image.new("RGB", size, color)


def glow(img, lit, color, blur, strength):
    """A soft halo around the lit part, added on top."""
    halo = lit.filter(ImageFilter.GaussianBlur(blur)).point(lambda v: min(255, int(v * strength)))
    img.paste(color, (0, 0), halo)


def eyes(img, open_, cut, gx, gy, bright):
    if bright <= 0:
        return
    glass = dark_mask(img, 46)
    lit = Image.new("L", img.size, 0)
    d = ImageDraw.Draw(lit)
    for cx, cy in LENSES:
        # The lit part: a band of the lens, like a shutter (blink, squint).
        top = cy - LENS_R * open_ + 2 * LENS_R * cut * open_
        d.ellipse((cx - LENS_R, cy - LENS_R, cx + LENS_R, cy + LENS_R), fill=255)
        d.rectangle((cx - LENS_R, cy - LENS_R - 2, cx + LENS_R, top), fill=0)
        d.rectangle((cx - LENS_R, cy + LENS_R * open_, cx + LENS_R, cy + LENS_R + 2), fill=0)
    lit = ImageChops.multiply(lit, glass).filter(ImageFilter.GaussianBlur(1.5))
    lit = lit.point(lambda v: int(v * bright))
    glow(img, lit, HALO, 22, 0.9 * bright)
    img.paste(RED, (0, 0), lit)
    # The hot core: a soft spot that moves where the eye looks.
    core = Image.new("L", img.size, 0)
    cd = ImageDraw.Draw(core)
    for cx, cy in LENSES:
        x, y = cx + gx * LENS_R * 0.38, cy + gy * LENS_R * 0.38
        r = LENS_R * 0.42
        cd.ellipse((x - r, y - r * 0.8, x + r, y + r * 0.8), fill=int(255 * bright))
    core = ImageChops.multiply(core.filter(ImageFilter.GaussianBlur(14)), lit)
    img.paste(CORE, (0, 0), core.point(lambda v: min(255, v * 2)))


def mouth(img, n):
    if n == 0:
        return
    o = n / (MOUTHS - 1)
    slots = dark_mask(img, 30).filter(ImageFilter.GaussianBlur(1))
    shape = Image.new("L", img.size, 0)
    ImageDraw.Draw(shape).polygon(GRILLE, fill=255)
    # The voice lights the middle slots first, then more, up and down.
    band = Image.new("L", img.size, 0)
    top, bottom = GRILLE[0][1], GRILLE[2][1]
    mid, half = (top + bottom) / 2, (bottom - top) / 2 * (0.3 + 0.7 * o)
    bd = ImageDraw.Draw(band)
    for y in range(int(top), int(bottom) + 1):
        f = max(0.0, 1 - abs(y - mid) / half) if half else 0
        bd.line((0, y, img.size[0], y), fill=int(255 * min(1, f * 1.6) * (0.3 + 0.7 * o)))
    lit = ImageChops.multiply(ImageChops.multiply(slots, shape), band)
    glow(img, lit, HALO, 10, 0.45 * o)
    img.paste(RED, (0, 0), lit)


def to_screen(img):
    small = img.resize((W, H), Image.LANCZOS)
    # Darker at the bottom, so the status line reads well.
    shade = Image.new("L", (W, H), 0)
    sd = ImageDraw.Draw(shade)
    for y in range(196, H):
        sd.line((0, y, W, y), fill=int(150 * (y - 196) / (H - 196)))
    small.paste((0, 0, 0), (0, 0), shade)
    return small


def crop(img, r):
    x, y, w, h = r
    return img.crop((x, y, x + w, y + h))


def inside(img, base, r):
    """img, but only inside r: base everywhere else (so frames never spill)."""
    out = base.copy()
    out.paste(crop(img, r), r[:2])
    return out


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    pic = Image.open(os.path.join(HERE, "knight.jpg")).convert("RGB").crop(CROP)
    base = to_screen(pic)
    base.save(os.path.join(out, "base.png"))
    names = []
    for name, open_, cut, gx, gy, bright in EYES:
        f = pic.copy()
        eyes(f, open_, cut, gx, gy, bright)
        crop(inside(to_screen(f), base, EYES_RECT), EYES_RECT).save(
            os.path.join(out, f"eyes_{name}.png"))
        names.append(f"eyes_{name}.png")
    mouths = []
    for n in range(MOUTHS):
        f = pic.copy()
        mouth(f, n)
        crop(inside(to_screen(f), base, MOUTH_RECT), MOUTH_RECT).save(
            os.path.join(out, f"mouth_{n}.png"))
        mouths.append(f"mouth_{n}.png")
    # The menu icon: the head with its eyes lit, in a rounded square.
    f = pic.copy()
    eyes(f, 1.0, 0.0, 0, 0, 1.0)
    head = f.crop((160, 0, 864, 704)).resize((84, 84), Image.LANCZOS).convert("RGBA")
    m = Image.new("L", head.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, 83, 83), radius=12, fill=255)
    head.putalpha(m)
    head.save(os.path.join(out, "icon.png"))
    with open(os.path.join(out, "skin.json"), "w") as fh:
        json.dump({"base": "base.png", "eyes_rect": EYES_RECT, "eyes": names,
                   "mouth_rect": MOUTH_RECT, "mouths": mouths, "icon": "icon.png"}, fh, indent=1)


if __name__ == "__main__":
    main()
