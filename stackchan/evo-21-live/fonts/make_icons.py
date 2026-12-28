#!/usr/bin/env python3
"""Make main/icons.h: the screen's icons as antialiased masks (4 bits per
pixel), tinted when drawn (gfx_icon). Drawn here with lines and arcs on a
24 x 24 grid, 8 times bigger, then scaled down: no icon font, nothing to
download.

    uv run --with pillow fonts/make_icons.py [sheet.png]
"""
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

K = 8  # supersampling


class Pen:
    """Draws on a 24-unit grid; w is the stroke in units."""

    def __init__(self, px, w=2.0):
        self.s = px * K / 24.0
        self.img = Image.new("L", (px * K, px * K), 0)
        self.d = ImageDraw.Draw(self.img)
        self.w = w

    def p(self, x, y):
        return (x * self.s, y * self.s)

    def width(self, w=None):
        return max(1, round((w or self.w) * self.s))

    def line(self, pts, w=None, fill=255):
        pts = [self.p(*q) for q in pts]
        ww = self.width(w)
        self.d.line(pts, fill=fill, width=ww, joint="curve")
        r = ww / 2
        for x, y in (pts[0], pts[-1]):  # round caps
            self.d.ellipse((x - r, y - r, x + r, y + r), fill=fill)

    def arc(self, cx, cy, r, a0, a1, w=None, fill=255):
        """Arc in degrees, 0 = right, clockwise (PIL's way), round caps."""
        ww = self.width(w)
        box = (*self.p(cx - r, cy - r), *self.p(cx + r, cy + r))
        self.d.arc(box, a0, a1, fill=fill, width=ww)
        rr = ww / 2
        for a in (a0, a1):
            x, y = self.p(cx + r * math.cos(math.radians(a)), cy + r * math.sin(math.radians(a)))
            self.d.ellipse((x - rr, y - rr, x + rr, y + rr), fill=fill)

    def circle(self, cx, cy, r, w=None, fill=255):
        box = (*self.p(cx - r, cy - r), *self.p(cx + r, cy + r))
        self.d.ellipse(box, outline=fill, width=self.width(w))

    def disc(self, cx, cy, r, fill=255):
        self.d.ellipse((*self.p(cx - r, cy - r), *self.p(cx + r, cy + r)), fill=fill)

    def rrect(self, x0, y0, x1, y1, r, w=None, fill=255, solid=False):
        box = (*self.p(x0, y0), *self.p(x1, y1))
        if solid:
            self.d.rounded_rectangle(box, radius=r * self.s, fill=fill)
        else:
            self.d.rounded_rectangle(box, radius=r * self.s, outline=fill, width=self.width(w))

    def poly(self, pts, fill=255):
        self.d.polygon([self.p(*q) for q in pts], fill=fill)

    def cut(self, pts, w):
        """A gap (for the slash of an "off" icon)."""
        self.line(pts, w=w, fill=0)


def mic(g):
    g.rrect(8.5, 2, 15.5, 14.5, 3.5)
    g.arc(12, 10.5, 6.5, 0, 180)
    g.line([(12, 17), (12, 21)])
    g.line([(8.5, 21), (15.5, 21)])


def mic_off(g):
    mic(g)
    g.cut([(3, 3), (21, 21)], 4.5)
    g.line([(3.5, 3.5), (20.5, 20.5)])


def cam(g):
    g.rrect(2, 6, 16, 18, 2.5)
    g.poly([(16.5, 10.5), (22, 7), (22, 17), (16.5, 13.5)])


def cam_outline(g):
    g.rrect(2, 6, 16, 18, 2.5)
    g.line([(16.5, 10.5), (22, 7.5), (22, 16.5), (16.5, 13.5)])


def cam_off(g):
    cam_outline(g)
    g.cut([(3, 21), (21, 3)], 4.5)
    g.line([(3.5, 20.5), (20.5, 3.5)])


def info(g):
    g.circle(12, 12, 10)
    g.disc(12, 7.3, 1.4)
    g.line([(12, 11), (12, 17)], w=2.4)


def speaker(g):
    g.line([(3, 9.5), (7, 9.5), (12, 5), (12, 19), (7, 14.5), (3, 14.5), (3, 9.5)])


def volume(n):
    def f(g):
        speaker(g)
        for i in range(n):
            r = 4 + 4 * i
            g.arc(12, 12, r, -40, 40)

    return f


def phone_end(g):
    g.arc(12, 17, 9.5, 200, 340, w=4.2)
    g.rrect(1.5, 13, 6.5, 18.5, 2, solid=True)
    g.rrect(17.5, 13, 22.5, 18.5, 2, solid=True)


def moon(g):
    """A crescent's outline: a disc less another, then less itself made thinner."""
    size = g.img.size
    full = Image.new("L", size, 0)
    ImageDraw.Draw(full).ellipse((*g.p(3, 3), *g.p(21, 21)), fill=255)
    bite = Image.new("L", size, 0)
    ImageDraw.Draw(bite).ellipse((*g.p(8.5, 0.5), *g.p(24, 16)), fill=255)
    crescent = ImageChops.subtract(full, bite)
    k = g.width() | 1
    inner = crescent.filter(ImageFilter.MinFilter(k if k < 50 else 49))
    g.img.paste(ImageChops.subtract(crescent, inner), (0, 0))


def cloud(g):
    g.arc(8, 14, 4.5, 90, 270)
    g.arc(12.5, 10, 5.5, 200, 330)
    g.arc(17.5, 14.5, 4, 270, 90)
    g.line([(8, 18.5), (17.5, 18.5)])


def cloud_off(g):
    cloud(g)
    g.cut([(4, 21), (20, 3)], 4.0)
    g.line([(4.5, 20.5), (19.5, 3.5)])


def power(g):
    g.arc(12, 13, 8.5, -55, 235)
    g.line([(12, 2.5), (12, 11)])


def retry(g):
    g.arc(12, 12, 8.5, -60, 250)
    g.poly([(17.2, 1.8), (19.8, 8.6), (12.8, 8.2)])


def check(g):
    g.line([(5, 12.5), (10, 17), (19, 7)], w=3)


def chevron_l(g):
    g.line([(15, 4), (8, 12), (15, 20)], w=2.6)


def chevron_r(g):
    g.line([(9, 4), (16, 12), (9, 20)], w=2.6)


def wifi(n):
    """The dot and n of the 3 arcs."""

    def f(g):
        g.disc(12, 19, 1.8)
        for i in range(n):
            g.arc(12, 19.5, 5 + 4.5 * i, 225, 315, w=2.4)

    return f


def signal(g):
    for i, h in enumerate((5, 9, 13, 17)):
        x = 4 + i * 5
        g.line([(x, 20), (x, 20 - h)], w=3)


def globe(g):
    g.circle(12, 12, 9.5)
    g.line([(2.5, 12), (21.5, 12)])
    g.d.ellipse((*g.p(7.5, 2.5), *g.p(16.5, 21.5)), outline=255, width=g.width())


def server(g):
    g.rrect(3, 3.5, 21, 11, 2.5)
    g.rrect(3, 13, 21, 20.5, 2.5)
    for y in (7.2, 16.7):
        g.disc(15.5, y, 1.2)
        g.disc(18, y, 1.2)


def chip(g):
    g.rrect(6, 6, 18, 18, 2)
    for t in (9, 12, 15):
        g.line([(t, 2.5), (t, 5)], w=1.8)
        g.line([(t, 19), (t, 21.5)], w=1.8)
        g.line([(2.5, t), (5, t)], w=1.8)
        g.line([(19, t), (21.5, t)], w=1.8)


def clock(g):
    g.circle(12, 12, 9.5)
    g.line([(12, 6.5), (12, 12), (15.5, 15)])


def ram(g):
    g.rrect(2, 6, 22, 16, 2)
    for x in (7, 11, 15):
        g.line([(x, 9), (x, 12.5)], w=1.8)
    for x in (5, 9, 13, 17, 20):
        g.line([(x, 16.5), (x, 19.5)], w=1.6)


def wave(g):
    for x, h in ((3, 3), (7, 7), (11, 10), (15, 7), (19, 4), (21.5, 2)):
        g.line([(x, 12 - h), (x, 12 + h)], w=2.2)


def battery(g):
    g.rrect(2, 7, 19.5, 17, 2.5)
    g.rrect(20.5, 10, 22.5, 14, 1, solid=True)
    g.rrect(4.5, 9.5, 13, 14.5, 1, solid=True)


def plug(g):
    g.line([(9, 2.5), (9, 7)])
    g.line([(15, 2.5), (15, 7)])
    g.rrect(5.5, 7, 18.5, 14, 3)
    g.line([(12, 14), (12, 21.5)])


def bolt(g):
    g.poly([(13.5, 2), (5, 13.5), (11, 13.5), (10, 22), (19, 10), (13, 10)])


def sun(g):
    g.circle(12, 12, 4.5)
    for i in range(8):
        a = math.radians(i * 45)
        g.line([(12 + 7.5 * math.cos(a), 12 + 7.5 * math.sin(a)),
                (12 + 10 * math.cos(a), 12 + 10 * math.sin(a))], w=2)


def home(g):
    g.line([(2.5, 11.5), (12, 3), (21.5, 11.5)])
    g.line([(5.5, 9.5), (5.5, 20.5), (18.5, 20.5), (18.5, 9.5)])
    g.line([(10, 20.5), (10, 14.5), (14, 14.5), (14, 20.5)], w=1.8)


def gear(g):
    g.circle(12, 12, 6.8, w=2.2)
    g.circle(12, 12, 2.6, w=2.0)
    for i in range(8):
        a = math.radians(i * 45 + 22.5)
        g.line([(12 + 7.5 * math.cos(a), 12 + 7.5 * math.sin(a)),
                (12 + 9.8 * math.cos(a), 12 + 9.8 * math.sin(a))], w=3.4)


def minus(g):
    g.line([(5, 12), (19, 12)])


def plus(g):
    g.line([(5, 12), (19, 12)])
    g.line([(12, 5), (12, 19)])


def up(g):
    g.line([(12, 20), (12, 5)])
    g.line([(6, 10.5), (12, 4.5), (18, 10.5)])


def down(g):
    g.line([(12, 4), (12, 19)])
    g.line([(6, 13.5), (12, 19.5), (18, 13.5)])


# name -> (draw, size in px, stroke in grid units)
ICONS = {
    "mic_big": (mic, 46, 2.0),
    "mic_ring": (mic, 40, 1.9),
    "mic": (mic, 24, 2.1),
    "mic_off": (mic_off, 24, 2.1),
    "cam": (cam, 24, 2.1),
    "cam_off": (cam_off, 24, 2.1),
    "info": (info, 24, 2.0),
    "home": (home, 24, 2.0),
    "gear": (gear, 24, 2.0),
    "back": (chevron_l, 24, 2.4),
    "minus": (minus, 20, 2.6),
    "plus": (plus, 20, 2.6),
    "vol0": (volume(0), 24, 2.0),
    "vol1": (volume(1), 24, 2.0),
    "vol2": (volume(2), 24, 2.0),
    "vol3": (volume(3), 24, 2.0),
    "end": (phone_end, 26, 2.0),
    "moon": (moon, 52, 1.8),
    "cloud_off": (cloud_off, 52, 1.9),
    "power": (power, 24, 2.4),
    "power_big": (power, 34, 2.4),
    "retry": (retry, 24, 2.6),
    "check": (check, 14, 3.0),
    "chev_l": (chevron_l, 18, 2.6),
    "chev_r": (chevron_r, 18, 2.6),
    "wifi0": (wifi(0), 16, 2.4),
    "wifi1": (wifi(1), 16, 2.4),
    "wifi2": (wifi(2), 16, 2.4),
    "wifi3": (wifi(3), 16, 2.4),
    "r_wifi": (wifi(3), 20, 2.4),
    "r_signal": (signal, 20, 3.0),
    "r_globe": (globe, 20, 1.9),
    "r_server": (server, 20, 1.9),
    "r_chip": (chip, 20, 1.9),
    "r_clock": (clock, 20, 2.0),
    "r_ram": (ram, 20, 1.8),
    "r_cam": (cam_outline, 20, 2.0),
    "r_wave": (wave, 20, 2.2),
    "r_battery": (battery, 20, 1.8),
    "r_plug": (plug, 20, 2.0),
    "r_bolt": (bolt, 20, 2.0),
    "r_sun": (sun, 20, 2.0),
    "r_mic": (mic, 20, 2.1),
    "r_speaker": (volume(2), 20, 2.0),
    "r_up": (up, 20, 2.2),
    "r_down": (down, 20, 2.2),
}


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out = [
        "// Made by fonts/make_icons.py. Do not edit by hand.",
        "// clang-format off",
        "#pragma once",
        "",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    uint8_t w, h;",
        "    const uint8_t *data; // 4-bit coverage, 2 pixels per byte, high nibble first",
        "} icon_t;",
        "",
    ]
    total = 0
    sheet = []
    for name, (draw, px, w) in ICONS.items():
        g = Pen(px, w)
        draw(g)
        img = g.img.resize((px, px), Image.LANCZOS)
        nib = [min(15, round(v / 17)) for v in img.tobytes()]
        if len(nib) % 2:
            nib.append(0)
        data = bytes(nib[i] << 4 | nib[i + 1] for i in range(0, len(nib), 2))
        total += len(data)
        out.append(f"static const uint8_t icon_{name}_data[] = {{")
        for i in range(0, len(data), 24):
            out.append("    " + ", ".join(f"0x{b:02X}" for b in data[i : i + 24]) + ",")
        out.append("};")
        out.append(f"static const icon_t icon_{name} = {{{px}, {px}, icon_{name}_data}};")
        out.append("")
        sheet.append(img)
    out.append("// clang-format on")
    with open(os.path.join(here, "..", "main", "icons.h"), "w") as f:
        f.write("\n".join(out) + "\n")
    print(f"icons.h: {len(ICONS)} icons, {total} bytes")
    if len(sys.argv) > 1:  # a contact sheet, 3x, to look at them
        big = Image.new("L", (12 * 60 * 3, ((len(sheet) + 11) // 12) * 60 * 3), 0)
        for i, img in enumerate(sheet):
            big.paste(img.resize((img.width * 3, img.height * 3), Image.NEAREST),
                      ((i % 12) * 180 + 10, (i // 12) * 180 + 10))
        big.save(sys.argv[1])


if __name__ == "__main__":
    main()
