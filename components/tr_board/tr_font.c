// tr_font: see tr_font.h.
#include "tr_font.h"

#include <string.h>

#include "font5x7.h"

static void copy(unsigned char ch, uint8_t col[5])
{
    if (ch < FONT_FIRST || ch > FONT_LAST) {
        ch = '?';
    }
    memcpy(col, &font5x7[(ch - FONT_FIRST) * 5], 5);
}

// Upside down: columns in reverse order, the seven rows in reverse order.
static void turn(unsigned char ch, uint8_t col[5])
{
    uint8_t g[5];
    copy(ch, g);
    for (int c = 0; c < 5; c++) {
        uint8_t v = 0;
        for (int row = 0; row < 7; row++) {
            if (g[4 - c] >> row & 1) {
                v |= 1 << (6 - row);
            }
        }
        col[c] = v;
    }
}

// A lowercase letter with a mark in the two rows above it (rows 0 and 1 are
// empty in the font's lowercase letters, except the dot of the i).
static void mark(unsigned char base, char kind, uint8_t col[5])
{
    if (base == 'i') {
        const uint8_t dotless[5] = {0x00, 0x44, 0x7C, 0x40, 0x00};
        memcpy(col, dotless, 5);
    } else {
        copy(base, col);
    }
    switch (kind) {
        case '\'': // acute
            col[2] |= 0x02;
            col[3] |= 0x01;
            break;
        case ':': // diaeresis
            col[1] |= 0x01;
            col[3] |= 0x01;
            break;
        case '~': // tilde
            col[1] |= 0x02;
            col[2] |= 0x01;
            col[3] |= 0x02;
            col[4] |= 0x01;
            break;
    }
}

// The bytes after the first of a UTF-8 sequence, or -1 if the byte cannot
// start one.
static int tail_len(unsigned char b)
{
    if (b >= 0xC2 && b <= 0xDF) {
        return 1;
    }
    if (b >= 0xE0 && b <= 0xEF) {
        return 2;
    }
    if (b >= 0xF0 && b <= 0xF4) {
        return 3;
    }
    return -1;
}

int tr_font_next(const char **text, uint8_t col[5])
{
    const unsigned char *p = (const unsigned char *)*text;
    if (!*p) {
        return 0;
    }
    if (*p < 0x80) {
        copy(*p, col);
        *text += 1;
        return 1;
    }
    int n = tail_len(*p);
    uint32_t cp = n == 1 ? *p & 0x1F : n == 2 ? *p & 0x0F : *p & 0x07;
    int i = 1;
    for (; n > 0 && i <= n; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            break; // cut sequence: stop before the byte that does not belong
        }
        cp = cp << 6 | (p[i] & 0x3F);
    }
    if (n < 0 || i <= n) {
        copy('?', col);
        *text += n < 0 ? 1 : i;
        return 1;
    }
    *text += n + 1;
    switch (cp) {
        case 0xE1:
            mark('a', '\'', col);
            break; // á
        case 0xE9:
            mark('e', '\'', col);
            break; // é
        case 0xED:
            mark('i', '\'', col);
            break; // í
        case 0xF3:
            mark('o', '\'', col);
            break; // ó
        case 0xFA:
            mark('u', '\'', col);
            break; // ú
        case 0xFC:
            mark('u', ':', col);
            break; // ü
        case 0xF1:
            mark('n', '~', col);
            break; // ñ
        case 0xC1:
            copy('A', col);
            break; // Á
        case 0xC9:
            copy('E', col);
            break; // É
        case 0xCD:
            copy('I', col);
            break; // Í
        case 0xD3:
            copy('O', col);
            break; // Ó
        case 0xDA:
        case 0xDC:
            copy('U', col);
            break; // Ú Ü
        case 0xD1:
            copy('N', col);
            break; // Ñ (no room for the tilde)
        case 0xBF:
            turn('?', col);
            break; // ¿
        case 0xA1:
            turn('!', col);
            break; // ¡
        case 0x2026:
            copy('.', col);
            break; // … (one dot: one cell)
        case 0x2013:
        case 0x2014:
            copy('-', col);
            break;
        case 0x2018:
        case 0x2019:
            copy('\'', col);
            break;
        case 0x201C:
        case 0x201D:
        case 0xAB:
        case 0xBB:
            copy('"', col);
            break;
        case 0xA0:
            copy(' ', col);
            break;
        default:
            copy('?', col);
            break;
    }
    return 1;
}

int tr_font_count(const char *text)
{
    uint8_t col[5];
    int n = 0;
    while (tr_font_next(&text, col)) {
        n++;
    }
    return n;
}
