#!/usr/bin/env python3
"""Make main/font_inter.h: Inter as antialiased bitmaps (4 bits per pixel)
for gfx_text, one font for each text scale the apps use.

    pip install pillow fonttools
    python3 fonts/make_fonts.py /path/to/Inter-4.001/extras/ttf

Inter (https://github.com/rsms/inter) is under the SIL Open Font License,
see fonts/OFL.txt. We used Inter 4.001 (Inter-Regular.ttf,
Inter-SemiBold.ttf, Inter-Bold.ttf). The digits use Inter's tabular figures
(the tnum feature), so numbers do not move when they change.
"""
import io
import os
import sys

from fontTools.ttLib import TTFont
from PIL import ImageFont

# scale -> (weight, size in px). The old 5x7 font put capitals in 7 * scale
# rows from the top of the text box; each size puts Inter's capitals in about
# the same place, so the layouts keep working.
SIZES = {
    1: ("SemiBold", 11),
    2: ("Regular", 17),
    4: ("SemiBold", 34),
    6: ("Bold", 52),
    12: ("SemiBold", 96),
}
ASCII = "".join(chr(c) for c in range(32, 127))
# 07-kitchen: scale 6 gets a colon at its end, so the glyphs before it stay as
# they were in 03-apps, and scale 12 is new: the digits of the clock and the
# timers, read from across the kitchen.
# The degree sign is not ASCII: the apps write it as character 127 (GFX_DEG
# in gfx.h), which no text uses. Scale 6 also gets a minus, for "-2" degrees.
DEGREE = "\x7f"
CHARS = {
    1: ASCII + DEGREE,
    2: ASCII + DEGREE,
    4: ASCII + DEGREE,
    6: " ?0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:-" + DEGREE,
    12: " 0123456789:",
}
# In these scales the colon stands between digits, as in a clock, so it is
# moved up to the middle of their height. Inter's own colon sits on the
# baseline, for lowercase text.
CLOCK_COLON = {6, 12}


def tabular(path):
    """The font with its digits mapped to the tabular ones."""
    font = TTFont(path)
    subst = {}
    for record in font["GSUB"].table.FeatureList.FeatureRecord:
        if record.FeatureTag == "tnum":
            for i in record.Feature.LookupListIndex:
                for sub in font["GSUB"].table.LookupList.Lookup[i].SubTable:
                    subst.update(getattr(sub, "mapping", {}))
    for table in font["cmap"].tables:
        for code in range(ord("0"), ord("9") + 1):
            if code in table.cmap and table.cmap[code] in subst:
                table.cmap[code] = subst[table.cmap[code]]
    out = io.BytesIO()
    font.save(out)
    out.seek(0)
    return out


def make(ttf_dir, scale):
    weight, px = SIZES[scale]
    path = os.path.join(ttf_dir, f"Inter-{weight}.ttf")
    font = ImageFont.truetype(tabular(path), px, layout_engine=ImageFont.Layout.BASIC)
    ttf = TTFont(path)
    cap = ttf["OS/2"].sCapHeight * px / ttf["head"].unitsPerEm
    baseline = round((7 * scale - cap) / 2 + cap)
    glyphs, data = [], bytearray()
    for ch in CHARS[scale]:
        drawn = "\u00b0" if ch == DEGREE else ch
        mask, (dx, dy) = font.getmask2(drawn, mode="L", anchor="ls")
        w, h = mask.size
        if ch == ":" and scale in CLOCK_COLON:
            dy = -round((cap + h) / 2)
        nibbles = [round(mask.getpixel((x, y)) / 17) for y in range(h) for x in range(w)]
        if len(nibbles) % 2:
            nibbles.append(0)
        glyphs.append((ch, len(data), w, h, round(font.getlength(drawn)), dx, dy))
        data += bytes(nibbles[i] << 4 | nibbles[i + 1] for i in range(0, len(nibbles), 2))
    return weight, px, baseline, glyphs, data


def main():
    ttf_dir = sys.argv[1]
    here = os.path.dirname(os.path.abspath(__file__))
    out = [
        "// Made by fonts/make_fonts.py from Inter 4.001 (SIL Open Font License,",
        "// fonts/OFL.txt). Do not edit by hand.",
        "// clang-format off",
        "#pragma once",
        "",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    uint32_t offset;   // into the font's data, 2 pixels per byte, high nibble first",
        "    uint8_t w, h;      // bitmap size",
        "    uint8_t advance;   // pen moves this much after the character",
        "    int8_t dx, dy;     // bitmap's top left, from the pen on the baseline",
        "} font_glyph_t;",
        "",
        "typedef struct {",
        "    const char *chars;  // the characters, in the order of glyphs",
        "    const font_glyph_t *glyphs;",
        "    const uint8_t *data;",
        "    uint8_t baseline;   // from the top of the text box",
        "} font_t;",
        "",
    ]
    fonts = []
    total = 0
    for scale in sorted(SIZES):
        weight, px, baseline, glyphs, data = make(ttf_dir, scale)
        total += len(data) + 9 * len(glyphs)
        name = f"inter_{scale}"
        out.append(f"// scale {scale}: Inter {weight} {px} px, {len(glyphs)} characters")
        out.append(f"static const uint8_t {name}_data[] = {{")
        for i in range(0, len(data), 24):
            out.append("    " + ", ".join(f"0x{b:02X}" for b in data[i : i + 24]) + ",")
        out.append("};")
        out.append(f"static const font_glyph_t {name}_glyphs[] = {{")
        for ch, off, w, h, adv, dx, dy in glyphs:
            out.append(f"    {{{off}, {w}, {h}, {adv}, {dx}, {dy}}}, // {ch!r}")
        out.append("};")
        chars = CHARS[scale].replace("\\", "\\\\").replace('"', '\\"').replace(DEGREE, "\\177")
        out.append(f'static const font_t {name} = {{"{chars}", {name}_glyphs, {name}_data, {baseline}}};')
        out.append("")
        fonts.append((scale, name))
    out.append("// clang-format on")
    with open(os.path.join(here, "..", "main", "font_inter.h"), "w") as f:
        f.write("\n".join(out) + "\n")
    print(f"font_inter.h: {total} bytes of font data")


if __name__ == "__main__":
    main()
