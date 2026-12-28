// gfx: a full-screen canvas (320 x 240, RGB565) in PSRAM, with antialiased
// shapes (rounded rectangles, discs, rings and arcs), tinted icons and text in
// Inter (UTF-8, with the Spanish letters). Pixels are kept in the screen's
// byte order (high byte first), so rows go to the screen with no conversion.
// Only what changed goes to the screen: gfx_flush_rect(). Adapted from
// 04-talk's gfx.
#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "icons.h"

#define GFX_W 320
#define GFX_H 240

// A color in the screen's byte order.
#define GFX_RGB(r, g, b)                                                                           \
    ((uint16_t)(((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) >> 8 |                    \
                ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) << 8))

typedef enum {
    GFX_TEXT, // Inter Regular 15 px
    GFX_BOLD, // Inter SemiBold 15 px
    GFX_MID,  // Inter Bold 18 px
    GFX_BIG,  // Inter Bold 24 px
} gfx_font_t;

esp_err_t gfx_init(void);
void gfx_rect(int x, int y, int w, int h, uint16_t c);

// The color c over the w x h block, a of 255 (glows, shadows).
void gfx_blend(int x, int y, int w, int h, uint16_t c, int a);
// Darkens the block to keep / 256 of its light (behind a dialog).
void gfx_shade(int x, int y, int w, int h, int keep);
// A filled rectangle with round corners of radius r.
void gfx_round_rect(int x, int y, int w, int h, int r, uint16_t c);
// Paints the outside of round corners of radius r with bg (rounds an image).
void gfx_round_corners(int x, int y, int w, int h, int r, uint16_t bg);
// A filled disc, and a ring of the given thickness (its outer edge at r), at a of 255.
void gfx_disc(float cx, float cy, float r, uint16_t c, int a);
void gfx_ring(float cx, float cy, float r, float thick, uint16_t c, int a);
// An arc of a ring from degree a0 to a1 (0 at the top, clockwise), with round ends.
void gfx_arc(float cx, float cy, float r, float thick, float a0, float a1, uint16_t c);
// An icon (a coverage mask) in the color c, its top left at x, y.
void gfx_icon(int x, int y, const icon_t *icon, uint16_t c);

// Copies a w x h block of pixels (in the screen's byte order) to x, y.
void gfx_image(int x, int y, int w, int h, const uint16_t *pixels);

// The height of a line of text in a font.
int gfx_line_h(gfx_font_t font);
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
// Send a block of the canvas to the screen (whole rows go in one transfer).
void gfx_flush_rect(int x, int y, int w, int h);
