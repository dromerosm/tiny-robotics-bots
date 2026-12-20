// gfx: a full-screen canvas (320 x 240, RGB565) in PSRAM, rectangles and
// antialiased text in Inter (UTF-8, with the Spanish letters). Pixels are kept
// in the screen's byte order (high byte first), so rows go to the screen with
// no conversion. Adapted from 04-talk's gfx.
#pragma once

#include <stdint.h>
#include "esp_err.h"

#define GFX_W 320
#define GFX_H 240

// A color in the screen's byte order.
#define GFX_RGB(r, g, b)                                                                           \
    ((uint16_t)(((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) >> 8 |                    \
                ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) << 8))

typedef enum {
    GFX_TEXT, // Inter Regular 17 px
    GFX_BOLD, // Inter SemiBold 17 px
} gfx_font_t;

esp_err_t gfx_init(void);
void gfx_rect(int x, int y, int w, int h, uint16_t c);

// Copies a w x h block of pixels (in the screen's byte order) to x, y.
void gfx_image(int x, int y, int w, int h, const uint16_t *pixels);

// The height of a line of text, and the top of the next line.
int gfx_line_h(void);
// Text with its line's top at y; draws nothing right of x_max. Returns the
// x after the text.
int gfx_text(int x, int y, int x_max, gfx_font_t font, uint16_t fg, const char *text);
int gfx_text_width(gfx_font_t font, const char *text);
// Bytes of text that fit in width pixels, cut at a space if there is one
// (and the text goes on), else at a character.
int gfx_fit(gfx_font_t font, const char *text, int width);

// The canvas, 320 x 240 RGB565 high byte first (for GET /screen). NULL before gfx_init().
const uint16_t *gfx_canvas(void);

// Send rows y to y + h - 1 of the canvas to the screen.
void gfx_flush(int y, int h);
