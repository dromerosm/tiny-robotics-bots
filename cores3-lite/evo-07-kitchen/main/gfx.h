// gfx: a full-screen canvas (320 x 240, RGB565) in PSRAM, and what the apps
// draw on it. Pixels are kept in the screen's byte order (high byte first),
// so a band of rows goes to the screen with no conversion.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define GFX_W 320
#define GFX_H 240

// Colors in the screen's byte order. A dark screen: it does not light the
// kitchen at night, and white digits on black read from far away.
#define GFX_RGB(r, g, b)                                                                           \
    ((uint16_t)(((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) >> 8 |                    \
                ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)) << 8))
#define C_BG     GFX_RGB(0x0B, 0x0D, 0x11) // screen background, almost black
#define C_BAND   GFX_RGB(0x1E, 0x23, 0x2B) // surfaces: the header band, quiet buttons, tracks
#define C_INK    GFX_RGB(0xF2, 0xF4, 0xF7) // text
#define C_INK2   GFX_RGB(0x8B, 0x93, 0x9F) // secondary text
#define C_BLUE   GFX_RGB(0x2E, 0x9B, 0xFF) // accent: the main button of a screen
#define C_PALE   GFX_RGB(0x1B, 0x5E, 0x9C) // pressed accent
#define C_AMBER  GFX_RGB(0xFF, 0xB0, 0x2E) // a timer that runs
#define C_ORANGE GFX_RGB(0xFF, 0x7A, 0x1A) // an orange weather warning
#define C_RED    GFX_RGB(0xE5, 0x48, 0x4D)
#define C_GREEN  GFX_RGB(0x30, 0xC8, 0x5E)
#define C_WHITE  GFX_RGB(0xFF, 0xFF, 0xFF)
#define C_BLACK  GFX_RGB(0x00, 0x00, 0x00)

// The canvas. NULL until gfx_init().
extern uint16_t *gfx;

esp_err_t gfx_init(void);

void gfx_fill(uint16_t c);
void gfx_rect(int x, int y, int w, int h, uint16_t c);
void gfx_frame(int x, int y, int w, int h, int t, uint16_t c); // outline, t pixels
void gfx_circle(int cx, int cy, int r, uint16_t c);
void gfx_ring(int cx, int cy, int r, int t, uint16_t c);
// Part of a ring between two angles, in degrees (0 = right, 90 = up).
void gfx_arc(int cx, int cy, int r, int t, int from, int to, uint16_t c);
void gfx_line(int x0, int y0, int x1, int y1, int t, uint16_t c); // round ends
// A filled box with round corners of radius r.
void gfx_rrect(int x, int y, int w, int h, int r, uint16_t c);

// Text in Inter, antialiased, at scale 1, 2, 4, 6 or 12 (11, 17, 34, 52 and
// 96 px; scale 6 has only capitals, digits and a colon, scale 12 only digits
// and a colon, for the clock). y is the top of a text box 8 * scale high, as
// with the old 5x7 font. bg = -1: no background. Returns the x after the
// text.
int gfx_text(int x, int y, int scale, uint16_t fg, int bg, const char *text);
int gfx_text_width(int scale, const char *text);
// The degree sign, in every scale but 12: "15" GFX_DEG is 15 degrees.
#define GFX_DEG "\177"
// Centered on cx.
void gfx_text_center(int cx, int y, int scale, uint16_t fg, int bg, const char *text);

// Send rows y to y + h - 1 of the canvas to the screen.
void gfx_flush(int y, int h);
// Send only the rectangle x, y, w, h (copied into one block first, so the
// screen gets a single transfer). Much less than whole rows for small parts.
void gfx_flush_rect(int x, int y, int w, int h);
static inline void gfx_flush_all(void)
{
    gfx_flush(0, GFX_H);
}
