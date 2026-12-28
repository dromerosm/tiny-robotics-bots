// fx: see fx.h.
#include "fx.h"
#include <string.h>

// The two colors mixed, `weight` of 32 parts from b. The three channels are
// spread over 32 bits so that one multiplication does all of them.
static uint16_t mix(uint16_t a, uint16_t b, uint32_t weight)
{
    const uint32_t mask = 0x07E0F81F;
    const uint32_t x = (uint16_t)(a >> 8 | a << 8), y = (uint16_t)(b >> 8 | b << 8);
    const uint32_t wide_x = (x | x << 16) & mask, wide_y = (y | y << 16) & mask;
    const uint32_t wide = ((wide_x * (32 - weight) + wide_y * weight) >> 5) & mask;
    const uint16_t c = (uint16_t)(wide | wide >> 16);
    return (uint16_t)(c >> 8 | c << 8);
}

int fx_slide_in(int step, int from, int to)
{
    if (step <= 0 || step >= FX_END) {
        return step <= 0 ? from : to;
    }
    const int64_t left = FX_END - step;
    return to - (int)((to - from) * left * left * left / ((int64_t)FX_END * FX_END * FX_END));
}

void fx_slide(fx_kind_t kind, int in, const uint16_t *from, const uint16_t *to, uint16_t *out,
              int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    in = in < 0 ? 0 : in > w ? w : in;
    const int stay = w - in;
    for (int y = 0; y < h; y++) {
        const uint16_t *const a = from + (size_t)y * w, *const b = to + (size_t)y * w;
        uint16_t *const row = out + (size_t)y * w;
        if (kind == FX_BACK) { // the new one comes in from the left
            memcpy(row, b + stay, (size_t)in * sizeof(*row));
            memcpy(row + in, a, (size_t)stay * sizeof(*row));
        } else {
            memcpy(row, a + in, (size_t)stay * sizeof(*row));
            memcpy(row + stay, b, (size_t)in * sizeof(*row));
        }
    }
}

void fx_frame(fx_kind_t kind, int step, const uint16_t *from, const uint16_t *to, uint16_t *out,
              int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    const size_t all = (size_t)w * (size_t)h;
    if (step <= 0 || step >= FX_END) {
        memcpy(out, step <= 0 ? from : to, all * sizeof(*out));
        return;
    }
    if (kind == FX_FADE) {
        const uint32_t weight = (uint32_t)step * 32 / FX_END;
        for (size_t i = 0; i < all; i++) {
            out[i] = mix(from[i], to[i], weight);
        }
        return;
    }
    fx_slide(kind, fx_slide_in(step, 0, w), from, to, out, w, h);
}
