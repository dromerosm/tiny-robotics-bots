// gfx: see gfx.h.
#include "gfx.h"

#include "esp_heap_caps.h"
#include "font_inter.h"
#include "tr_board.h"

static uint16_t *canvas;

esp_err_t gfx_init(void)
{
    if (!canvas) {
        canvas = heap_caps_malloc(GFX_W * GFX_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    }
    return canvas ? ESP_OK : ESP_ERR_NO_MEM;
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
    return f == GFX_BOLD ? &inter_bold : &inter_text;
}

int gfx_line_h(void)
{
    return inter_text.line_h;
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
