// tr_font: the 5x7 font for tr_lcd_text(), read as UTF-8. No ESP-IDF code,
// so the host tests run it.
#pragma once

#include <stdint.h>

// The next character of *text as five columns (bit 0 is the top row), and
// moves *text past it. Returns 0 at the end of the text. ASCII comes from the
// font; á é í ó ú ü ñ and ¿ ¡ are drawn from it; capitals with an accent lose
// the accent (no room above them); "…" "—" "–" and curly quotes become their
// ASCII look-alikes; anything else is one '?'.
int tr_font_next(const char **text, uint8_t col[5]);

// How many characters tr_font_next() reads from text.
int tr_font_count(const char *text);
