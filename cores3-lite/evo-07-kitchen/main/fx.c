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

void fx_slide_parts(fx_kind_t kind, int in, int h, fx_part_t *old, fx_part_t *fresh)
{
    h = h < 0 ? 0 : h;
    in = in < 0 ? 0 : in > h ? h : in;
    const int stay = h - in;
    if (kind == FX_BACK) { // the new one comes down from the top: its last rows first
        *fresh = (fx_part_t){.y = 0, .rows = in, .src = stay};
        *old = (fx_part_t){.y = in, .rows = stay, .src = 0};
    } else {
        *old = (fx_part_t){.y = 0, .rows = stay, .src = in};
        *fresh = (fx_part_t){.y = stay, .rows = in, .src = 0};
    }
}

void fx_fade(int step, const uint16_t *from, const uint16_t *to, uint16_t *out, int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    const size_t all = (size_t)w * (size_t)h;
    if (step <= 0 || step >= FX_END) {
        memcpy(out, step <= 0 ? from : to, all * sizeof(*out));
        return;
    }
    const uint32_t weight = (uint32_t)step * 32 / FX_END;
    for (size_t i = 0; i < all; i++) {
        out[i] = mix(from[i], to[i], weight);
    }
}
