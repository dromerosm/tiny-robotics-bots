#!/usr/bin/env python3
"""Make main/font_inter.h: Inter as antialiased bitmaps (4 bits per pixel)
for gfx_text, with the characters Spanish text needs.

    uv run --with pillow --with fonttools fonts/make_fonts.py /path/to/Inter-4.001/extras/ttf

Inter (https://github.com/rsms/inter) is under the SIL Open Font License,
see fonts/OFL.txt. We used Inter 4.001 (Inter-Regular.ttf,
Inter-SemiBold.ttf and Inter-Bold.ttf). The digits use Inter's tabular figures (the tnum
feature), so numbers do not move when they change. Adapted from
04-talk's script: glyphs are found by Unicode code point, not by byte.
"""
import io
import os
import sys

from fontTools.ttLib import TTFont
from PIL import ImageFont

# name -> (weight, size in px)
FONTS = {
    "text": ("Regular", 15),  # the talk's words, the info values
    "bold": ("SemiBold", 15),  # buttons, row labels
    "mid": ("Bold", 18),  # pills, messages
    "big": ("Bold", 24),  # titles, the talk's timer
}
CHARS = (
    "".join(chr(c) for c in range(32, 127))
    + "áéíóúüñÁÉÍÓÚÜÑ¿¡«»…–—‘’“”°€·×"
)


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


def make(ttf_dir, weight, px):
    path = os.path.join(ttf_dir, f"Inter-{weight}.ttf")
    font = ImageFont.truetype(tabular(path), px, layout_engine=ImageFont.Layout.BASIC)
    ascent, descent = font.getmetrics()
    glyphs, data = [], bytearray()
    for ch in sorted(CHARS):
        mask, (dx, dy) = font.getmask2(ch, mode="L", anchor="ls")
        w, h = mask.size
        nibbles = [round(mask.getpixel((x, y)) / 17) for y in range(h) for x in range(w)]
        if len(nibbles) % 2:
            nibbles.append(0)
        glyphs.append((ord(ch), len(data), w, h, round(font.getlength(ch)), dx, dy))
        data += bytes(nibbles[i] << 4 | nibbles[i + 1] for i in range(0, len(nibbles), 2))
    return ascent, ascent + descent, glyphs, data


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
        "    uint16_t code;     // Unicode code point; the glyphs are sorted by it",
        "    uint16_t w;        // bitmap width",
        "    uint32_t offset;   // into the font's data, 2 pixels per byte, high nibble first",
        "    uint8_t h;         // bitmap height",
        "    uint8_t advance;   // pen moves this much after the character",
        "    int8_t dx, dy;     // bitmap's top left, from the pen on the baseline",
        "} font_glyph_t;",
        "",
        "typedef struct {",
        "    const font_glyph_t *glyphs;",
        "    int count;",
        "    const uint8_t *data;",
        "    uint8_t baseline;   // from the top of a line",
        "    uint8_t line_h;     // a line's height",
        "} font_t;",
        "",
    ]
    total = 0
    for name, (weight, px) in FONTS.items():
        ascent, line_h, glyphs, data = make(ttf_dir, weight, px)
        total += len(data) + 12 * len(glyphs)
        out.append(f"// {name}: Inter {weight} {px} px, {len(glyphs)} characters")
        out.append(f"static const uint8_t inter_{name}_data[] = {{")
        for i in range(0, len(data), 24):
            out.append("    " + ", ".join(f"0x{b:02X}" for b in data[i : i + 24]) + ",")
        out.append("};")
        out.append(f"static const font_glyph_t inter_{name}_glyphs[] = {{")
        for code, off, w, h, adv, dx, dy in glyphs:
            out.append(f"    {{0x{code:04X}, {w}, {off}, {h}, {adv}, {dx}, {dy}}}, // U+{code:04X}")
        out.append("};")
        out.append(
            f"static const font_t inter_{name} = {{inter_{name}_glyphs, {len(glyphs)}, "
            f"inter_{name}_data, {ascent}, {line_h}}};"
        )
        out.append("")
    out.append("// clang-format on")
    with open(os.path.join(here, "..", "main", "font_inter.h"), "w") as f:
        f.write("\n".join(out) + "\n")
    print(f"font_inter.h: {total} bytes of font data")


if __name__ == "__main__":
    main()
