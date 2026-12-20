// Host test for tr_font: UTF-8 Spanish text on the 5x7 screen font.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tr_font.h"

static int failures;

static void expect(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static void glyph(const char *text, uint8_t out[5])
{
    const char *p = text;
    expect(tr_font_next(&p, out) == 1, "one character read");
    expect(*p == 0, "the whole character consumed");
}

static void same(const char *a, const char *b, const char *what)
{
    uint8_t ga[5], gb[5];
    glyph(a, ga);
    glyph(b, gb);
    expect(memcmp(ga, gb, 5) == 0, what);
}

static void differ(const char *a, const char *b, const char *what)
{
    uint8_t ga[5], gb[5];
    glyph(a, ga);
    glyph(b, gb);
    expect(memcmp(ga, gb, 5) != 0, what);
}

int main(void)
{
    // Characters, not bytes.
    expect(tr_font_count("") == 0, "empty text");
    expect(tr_font_count("Hola") == 4, "ASCII count");
    expect(tr_font_count("\xc2\xbfQu\xc3\xa9 tal?") == 9, "\"¿Qué tal?\" is 9 characters");
    expect(tr_font_count("a\xe2\x80\xa6") == 2, "\"a…\" is 2 characters");
    expect(tr_font_count("\xf0\x9f\x98\x80") == 1, "an emoji is one character");

    // The Spanish letters are drawn, not '?'.
    const char *spanish[] = {"\xc3\xa1", "\xc3\xa9", "\xc3\xad", "\xc3\xb3", "\xc3\xba",
                             "\xc3\xbc", "\xc3\xb1", "\xc2\xbf", "\xc2\xa1"};
    for (size_t i = 0; i < sizeof(spanish) / sizeof(spanish[0]); i++) {
        differ(spanish[i], "?", "Spanish character not drawn as '?'");
    }
    differ("\xc3\xa1", "a", "á differs from a");
    differ("\xc3\xb1", "n", "ñ differs from n");
    differ("\xc3\xad", "i", "í differs from i (no dot, an accent)");

    // ¿ is ? upside down: its dot is at the top.
    uint8_t q[5];
    glyph("\xc2\xbf", q);
    int top = 0, bottom = 0;
    for (int c = 0; c < 5; c++) {
        top |= q[c] & 0x01;
        bottom |= q[c] & 0x40;
    }
    expect(top && bottom, "¿ reaches the top and the bottom row");

    // Look-alikes and plain capitals.
    same("\xc3\x81", "A", "Á drawn as A");
    same("\xc3\x91", "N", "Ñ drawn as N");
    same("\xe2\x80\x94", "-", "em dash drawn as -");
    same("\xe2\x80\x9c", "\"", "curly quote drawn as \"");
    same("\xf0\x9f\x98\x80", "?", "emoji drawn as ?");

    // Broken UTF-8 never reads past the end or skips good text.
    const char *p = "\xc3";
    uint8_t g[5];
    expect(tr_font_next(&p, g) == 1 && *p == 0, "cut sequence at the end");
    expect(tr_font_count("\xc3"
                         "a") == 2,
           "cut sequence keeps the next letter");
    expect(tr_font_count("\x80\x80") == 2, "stray tail bytes are one '?' each");

    if (failures) {
        printf("test_font: %d failures\n", failures);
        return 1;
    }
    printf("test_font: ok\n");
    return 0;
}
