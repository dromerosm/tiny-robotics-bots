// gfx: see gfx.h. Simple and fast enough for menus: every shape is a scan
// over its bounding box, with integer maths only.
#include "gfx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "font_inter.h"
#include "tr_board.h"

uint16_t *gfx;

esp_err_t gfx_init(void)
{
    if (!gfx) {
        gfx = heap_caps_malloc(GFX_W * GFX_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    }
    return gfx ? ESP_OK : ESP_ERR_NO_MEM;
}

static inline void put(int x, int y, uint16_t c)
{
    if ((unsigned)x < GFX_W && (unsigned)y < GFX_H) {
        gfx[y * GFX_W + x] = c;
    }
}

void gfx_fill(uint16_t c)
{
    gfx_rect(0, 0, GFX_W, GFX_H, c);
}

void gfx_rect(int x, int y, int w, int h, uint16_t c)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > GFX_W) {
        w = GFX_W - x;
    }
    if (y + h > GFX_H) {
        h = GFX_H - y;
    }
    for (int j = 0; j < h; j++) {
        uint16_t *row = gfx + (y + j) * GFX_W + x;
        for (int i = 0; i < w; i++) {
            row[i] = c;
        }
    }
}

void gfx_frame(int x, int y, int w, int h, int t, uint16_t c)
{
    gfx_rect(x, y, w, t, c);
    gfx_rect(x, y + h - t, w, t, c);
    gfx_rect(x, y, t, h, c);
    gfx_rect(x + w - t, y, t, h, c);
}

void gfx_circle(int cx, int cy, int r, uint16_t c)
{
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            if (x * x + y * y <= r * r) {
                put(cx + x, cy + y, c);
            }
        }
    }
}

void gfx_ring(int cx, int cy, int r, int t, uint16_t c)
{
    gfx_arc(cx, cy, r, t, 0, 360, c);
}

void gfx_arc(int cx, int cy, int r, int t, int from, int to, uint16_t c)
{
    const int r2 = r * r, ri2 = (r - t) * (r - t);
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            const int d = x * x + y * y;
            if (d > r2 || d < ri2) {
                continue;
            }
            if (to - from < 360) {
                int a = (int)lroundf(atan2f((float)-y, (float)x) * 57.29578f);
                if (a < 0) {
                    a += 360;
                }
                if (a < from || a > to) {
                    continue;
                }
            }
            put(cx + x, cy + y, c);
        }
    }
}

void gfx_line(int x0, int y0, int x1, int y1, int t, uint16_t c)
{
    // A thick line: every point within t/2 of the segment.
    const float h = t / 2.0f;
    const int minx = (x0 < x1 ? x0 : x1) - t, maxx = (x0 > x1 ? x0 : x1) + t;
    const int miny = (y0 < y1 ? y0 : y1) - t, maxy = (y0 > y1 ? y0 : y1) + t;
    const float dx = (float)(x1 - x0), dy = (float)(y1 - y0), len2 = dx * dx + dy * dy;
    for (int y = miny; y <= maxy; y++) {
        for (int x = minx; x <= maxx; x++) {
            float k = len2 > 0 ? ((x - x0) * dx + (y - y0) * dy) / len2 : 0;
            k = k < 0 ? 0 : k > 1 ? 1 : k;
            const float px = x0 + k * dx - x, py = y0 + k * dy - y;
            if (px * px + py * py <= h * h) {
                put(x, y, c);
            }
        }
    }
}

// Text: Inter, antialiased (font_inter.h, made by fonts/make_fonts.py).
static const font_t *font_for(int scale)
{
    return scale >= 6 ? &inter_6 : scale >= 4 ? &inter_4 : scale >= 2 ? &inter_2 : &inter_1;
}

static const font_glyph_t *glyph_for(const font_t *f, char ch)
{
    const char *at = strchr(f->chars, ch);
    if (!at || !ch) {
        at = strchr(f->chars, '?');
    }
    return at ? &f->glyphs[at - f->chars] : NULL;
}

int gfx_text_width(int scale, const char *text)
{
    const font_t *f = font_for(scale);
    int w = 0;
    for (const char *p = text; *p; p++) {
        const font_glyph_t *g = glyph_for(f, *p);
        w += g ? g->advance : 0;
    }
    return w;
}

// Mixes fg into the canvas pixel by a / 15. Both in the screen's byte order.
static inline uint16_t blend(uint16_t bg, int fr, int fg_, int fb, int a)
{
    const uint16_t v = (uint16_t)(bg >> 8 | bg << 8);
    const int r = (v >> 11) + ((fr - (v >> 11)) * a + 7) / 15;
    const int g = (v >> 5 & 63) + ((fg_ - (v >> 5 & 63)) * a + 7) / 15;
    const int b = (v & 31) + ((fb - (v & 31)) * a + 7) / 15;
    const uint16_t out = (uint16_t)(r << 11 | g << 5 | b);
    return (uint16_t)(out >> 8 | out << 8);
}

int gfx_text(int x, int y, int scale, uint16_t fg, int bg, const char *text)
{
    const font_t *f = font_for(scale);
    const uint16_t v = (uint16_t)(fg >> 8 | fg << 8);
    const int fr = v >> 11, fgr = v >> 5 & 63, fb = v & 31;
    for (const char *p = text; *p; p++) {
        const font_glyph_t *g = glyph_for(f, *p);
        if (!g) {
            continue;
        }
        if (bg >= 0) {
            gfx_rect(x, y, g->advance, 8 * scale, (uint16_t)bg);
        }
        const uint8_t *d = f->data + g->offset;
        const int gx = x + g->dx, gy = y + f->baseline + g->dy;
        for (int j = 0, i = 0; j < g->h; j++) {
            for (int k = 0; k < g->w; k++, i++) {
                const int a = i & 1 ? d[i >> 1] & 15 : d[i >> 1] >> 4;
                const int px = gx + k, py = gy + j;
                if (a && (unsigned)px < GFX_W && (unsigned)py < GFX_H) {
                    uint16_t *c = &gfx[py * GFX_W + px];
                    *c = a == 15 ? fg : blend(*c, fr, fgr, fb, a);
                }
            }
        }
        x += g->advance;
    }
    return x;
}

void gfx_text_center(int cx, int y, int scale, uint16_t fg, int bg, const char *text)
{
    gfx_text(cx - gfx_text_width(scale, text) / 2, y, scale, fg, bg, text);
}

void gfx_flush(int y, int h)
{
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > GFX_H) {
        h = GFX_H - y;
    }
    if (h > 0) {
        tr_lcd_blit(0, y, GFX_W, h, (const uint8_t *)(gfx + y * GFX_W));
    }
}

void gfx_flush_rect(int x, int y, int w, int h)
{
    static uint16_t *block; // the largest rectangle sent so far, in PSRAM
    static size_t block_px;
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > GFX_W) {
        w = GFX_W - x;
    }
    if (y + h > GFX_H) {
        h = GFX_H - y;
    }
    if (w <= 0 || h <= 0) {
        return;
    }
    if ((size_t)w * h > block_px) {
        free(block);
        block = heap_caps_malloc((size_t)w * h * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
        block_px = block ? (size_t)w * h : 0;
        if (!block) {
            gfx_flush(y, h); // no memory: whole rows instead
            return;
        }
    }
    for (int j = 0; j < h; j++) {
        memcpy(block + j * w, gfx + (y + j) * GFX_W + x, w * sizeof(uint16_t));
    }
    tr_lcd_blit(x, y, w, h, (const uint8_t *)block);
}
