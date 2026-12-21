// gfx: see gfx.h.
#include "gfx.h"

#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "font_inter.h"
#include "tr_board.h"

static uint16_t *canvas;
#define STRIP_H 40
static uint16_t *strip; // a block's rows, contiguous, on their way to the screen (PSRAM)

esp_err_t gfx_init(void)
{
    if (!canvas) {
        canvas = heap_caps_malloc(GFX_W * GFX_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
        strip = heap_caps_malloc(GFX_W * STRIP_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    }
    return canvas && strip ? ESP_OK : ESP_ERR_NO_MEM;
}

const uint16_t *gfx_canvas(void)
{
    return canvas;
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
        uint16_t *p = canvas + (y + j) * GFX_W + x;
        for (int i = 0; i < w; i++) {
            p[i] = c;
        }
    }
}

void gfx_image(int x, int y, int w, int h, const uint16_t *pixels)
{
    for (int j = 0; j < h; j++) {
        if ((unsigned)(y + j) >= GFX_H) {
            continue;
        }
        for (int i = 0; i < w; i++) {
            if ((unsigned)(x + i) < GFX_W) {
                canvas[(y + j) * GFX_W + x + i] = pixels[j * w + i];
            }
        }
    }
}

static const font_t *font_of(gfx_font_t f)
{
    return f == GFX_BOLD  ? &inter_bold
           : f == GFX_MID ? &inter_mid
           : f == GFX_BIG ? &inter_big
                          : &inter_text;
}

int gfx_line_h(gfx_font_t font)
{
    return font_of(font)->line_h;
}

// The next code point of UTF-8 text, and moves *p past it. A broken byte
// reads as '?' and moves one byte.
static uint32_t next_code(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    int n = s[0] < 0x80                    ? 0
            : s[0] >= 0xC2 && s[0] <= 0xDF ? 1
            : s[0] >= 0xE0 && s[0] <= 0xEF ? 2
            : s[0] >= 0xF0 && s[0] <= 0xF4 ? 3
                                           : -1;
    if (n < 0) {
        *p += 1;
        return '?';
    }
    uint32_t c = n == 0 ? s[0] : n == 1 ? s[0] & 0x1F : n == 2 ? s[0] & 0x0F : s[0] & 0x07;
    for (int i = 1; i <= n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *p += i;
            return '?';
        }
        c = c << 6 | (s[i] & 0x3F);
    }
    *p += n + 1;
    return c;
}

static const font_glyph_t *glyph(const font_t *f, uint32_t code)
{
    for (int pass = 0; pass < 2; pass++, code = '?') {
        int lo = 0, hi = f->count - 1;
        while (lo <= hi) {
            const int mid = (lo + hi) / 2;
            if (f->glyphs[mid].code == code) {
                return &f->glyphs[mid];
            }
            if (f->glyphs[mid].code < code) {
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
    }
    return NULL;
}

int gfx_text_width(gfx_font_t font, const char *text)
{
    const font_t *f = font_of(font);
    int w = 0;
    while (*text) {
        const font_glyph_t *g = glyph(f, next_code(&text));
        w += g ? g->advance : 0;
    }
    return w;
}

int gfx_fit(gfx_font_t font, const char *text, int width)
{
    const font_t *f = font_of(font);
    const char *p = text, *space = NULL;
    int w = 0;
    while (*p) {
        const char *at = p;
        const font_glyph_t *g = glyph(f, next_code(&p));
        w += g ? g->advance : 0;
        if (w > width) {
            if (space && space > text) {
                return (int)(space - text);
            }
            return at > text ? (int)(at - text) : (int)(p - text); // at least one character
        }
        if (*at == ' ') {
            space = at;
        }
    }
    return (int)(p - text);
}

// Mixes the color fr, fg, fb (RGB565 parts) into the pixel by a / 15.
static inline uint16_t blend(uint16_t bg, int fr, int fg, int fb, int a)
{
    const uint16_t v = (uint16_t)(bg >> 8 | bg << 8);
    const int r = (v >> 11) + ((fr - (v >> 11)) * a + 7) / 15;
    const int g = (v >> 5 & 63) + ((fg - (v >> 5 & 63)) * a + 7) / 15;
    const int b = (v & 31) + ((fb - (v & 31)) * a + 7) / 15;
    const uint16_t out = (uint16_t)(r << 11 | g << 5 | b);
    return (uint16_t)(out >> 8 | out << 8);
}

// Mixes c into the pixel by a / 255 (both in the screen's byte order).
static inline uint16_t mix(uint16_t bg, uint16_t c, int a)
{
    const uint16_t v = (uint16_t)(bg >> 8 | bg << 8), w = (uint16_t)(c >> 8 | c << 8);
    const int r = (v >> 11) + (((w >> 11) - (v >> 11)) * a + 127) / 255;
    const int g = (v >> 5 & 63) + (((w >> 5 & 63) - (v >> 5 & 63)) * a + 127) / 255;
    const int b = (v & 31) + (((w & 31) - (v & 31)) * a + 127) / 255;
    const uint16_t out = (uint16_t)(r << 11 | g << 5 | b);
    return (uint16_t)(out >> 8 | out << 8);
}

static inline void plot(int x, int y, uint16_t c, int a)
{
    if ((unsigned)x < GFX_W && (unsigned)y < GFX_H && a > 0) {
        uint16_t *p = &canvas[y * GFX_W + x];
        *p = a >= 255 ? c : mix(*p, c, a);
    }
}

void gfx_blend(int x, int y, int w, int h, uint16_t c, int a)
{
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            plot(i, j, c, a);
        }
    }
}

void gfx_shade(int x, int y, int w, int h, int keep)
{
    for (int j = y < 0 ? 0 : y; j < y + h && j < GFX_H; j++) {
        for (int i = x < 0 ? 0 : x; i < x + w && i < GFX_W; i++) {
            uint16_t *p = &canvas[j * GFX_W + i];
            const uint16_t v = (uint16_t)(*p >> 8 | *p << 8);
            const uint16_t o =
                (uint16_t)(((v >> 11) * keep >> 8) << 11 | ((v >> 5 & 63) * keep >> 8) << 5 |
                           ((v & 31) * keep >> 8));
            *p = (uint16_t)(o >> 8 | o << 8);
        }
    }
}

// Coverage (0..255) of a pixel by a disc, from the distance of its center to the disc's center.
static inline int cover(float d, float r)
{
    const float c = r - d + 0.5f;
    return c <= 0 ? 0 : c >= 1 ? 255 : (int)(c * 255);
}

void gfx_disc(float cx, float cy, float r, uint16_t c, int a)
{
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) {
        for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            plot(x, y, c, cover(sqrtf(dx * dx + dy * dy), r) * a / 255);
        }
    }
}

void gfx_ring(float cx, float cy, float r, float thick, uint16_t c, int a)
{
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) {
        for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
            const int k = cover(d, r) - cover(d, r - thick);
            plot(x, y, c, k * a / 255);
        }
    }
}

void gfx_arc(float cx, float cy, float r, float thick, float a0, float a1, uint16_t c)
{
    if (a1 - a0 >= 360) {
        gfx_ring(cx, cy, r, thick, c, 255);
        return;
    }
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) {
        for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
            float ang = atan2f(dx, -dy) * 57.29578f; // 0 at the top, clockwise
            if (ang < 0) {
                ang += 360;
            }
            if (ang < a0 || ang > a1) {
                continue;
            }
            plot(x, y, c, cover(d, r) - cover(d, r - thick));
        }
    }
    const float m = r - thick / 2; // round ends
    for (int i = 0; i < 2; i++) {
        const float a = (i ? a1 : a0) / 57.29578f;
        gfx_disc(cx + m * sinf(a), cy - m * cosf(a), thick / 2, c, 255);
    }
}

void gfx_round_rect(int x, int y, int w, int h, int r, uint16_t c)
{
    if (r * 2 > h) {
        r = h / 2;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    gfx_rect(x, y + r, w, h - 2 * r, c);
    for (int j = 0; j < r; j++) {
        // Rows of the top and bottom bands: full between the corners, antialiased in them.
        const float dy = r - j - 0.5f;
        for (int i = 0; i < r; i++) {
            const float dx = r - i - 0.5f;
            const int a = cover(sqrtf(dx * dx + dy * dy), r);
            plot(x + i, y + j, c, a);
            plot(x + w - 1 - i, y + j, c, a);
            plot(x + i, y + h - 1 - j, c, a);
            plot(x + w - 1 - i, y + h - 1 - j, c, a);
        }
    }
    gfx_rect(x + r, y, w - 2 * r, r, c);
    gfx_rect(x + r, y + h - r, w - 2 * r, r, c);
}

void gfx_round_corners(int x, int y, int w, int h, int r, uint16_t bg)
{
    for (int j = 0; j < r; j++) {
        const float dy = r - j - 0.5f;
        for (int i = 0; i < r; i++) {
            const float dx = r - i - 0.5f;
            const int a = 255 - cover(sqrtf(dx * dx + dy * dy), r);
            plot(x + i, y + j, bg, a);
            plot(x + w - 1 - i, y + j, bg, a);
            plot(x + i, y + h - 1 - j, bg, a);
            plot(x + w - 1 - i, y + h - 1 - j, bg, a);
        }
    }
}

void gfx_icon(int x, int y, const icon_t *icon, uint16_t c)
{
    for (int j = 0, i = 0; j < icon->h; j++) {
        for (int k = 0; k < icon->w; k++, i++) {
            const int a = i & 1 ? icon->data[i >> 1] & 15 : icon->data[i >> 1] >> 4;
            if (a) {
                plot(x + k, y + j, c, a * 17);
            }
        }
    }
}

int gfx_text(int x, int y, int x_max, gfx_font_t font, uint16_t fg, const char *text)
{
    const font_t *f = font_of(font);
    const uint16_t v = (uint16_t)(fg >> 8 | fg << 8);
    const int fr = v >> 11, fgr = v >> 5 & 63, fb = v & 31;
    if (x_max > GFX_W) {
        x_max = GFX_W;
    }
    while (*text) {
        const font_glyph_t *g = glyph(f, next_code(&text));
        if (!g) {
            continue;
        }
        const uint8_t *d = f->data + g->offset;
        const int gx = x + g->dx, gy = y + f->baseline + g->dy;
        for (int j = 0, i = 0; j < g->h; j++) {
            for (int k = 0; k < g->w; k++, i++) {
                const int a = i & 1 ? d[i >> 1] & 15 : d[i >> 1] >> 4;
                const int px = gx + k, py = gy + j;
                if (a && px >= 0 && px < x_max && (unsigned)py < GFX_H) {
                    uint16_t *c = &canvas[py * GFX_W + px];
                    *c = a == 15 ? fg : blend(*c, fr, fgr, fb, a);
                }
            }
        }
        x += g->advance;
    }
    return x;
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
        tr_lcd_blit(0, y, GFX_W, h, (const uint8_t *)(canvas + y * GFX_W));
    }
}

void gfx_flush_rect(int x, int y, int w, int h)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (x + w > GFX_W) {
        w = GFX_W - x;
    }
    if (w == GFX_W) {
        gfx_flush(y, h);
        return;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > GFX_H) {
        h = GFX_H - y;
    }
    if (w <= 0 || h <= 0) {
        return;
    }
    const int rows_max = GFX_W * STRIP_H / w;
    for (int top = 0; top < h; top += rows_max) {
        const int rows = h - top < rows_max ? h - top : rows_max;
        for (int j = 0; j < rows; j++) {
            memcpy(strip + j * w, canvas + (y + top + j) * GFX_W + x, w * sizeof(uint16_t));
        }
        tr_lcd_blit(x, y + top, w, rows, (const uint8_t *)strip);
    }
}
