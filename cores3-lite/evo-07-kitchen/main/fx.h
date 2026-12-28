// fx: the frames of a photo that comes in over the one before.
//
// The pictures are w x h pixels of 16 bits in the panel's byte order, as gfx
// has them. No memory of its own, and nothing of the board in it.
#pragma once

#include <stdint.h>

typedef enum {
    FX_FADE, // the new one shows through the old one
    FX_NEXT, // the new one comes in from the bottom and pushes the old one up
    FX_BACK, // the same, from the top
} fx_kind_t;

#define FX_END 1024

// A fade. Writes to `out` the frame at `step`: 0 is all `from`, FX_END is
// all `to`. `out` must not be `from` or `to`.
void fx_fade(int step, const uint16_t *from, const uint16_t *to, uint16_t *out, int w, int h);

// A slide (FX_NEXT or FX_BACK) moves whole rows, so a frame is two pieces:
// what is left of the old picture and what shows of the new one. Each piece
// is `rows` rows that go to row `y` of the screen, taken from row `src` of
// its picture. A piece can have no rows.
typedef struct {
    int y, rows, src;
} fx_part_t;

// The two pieces with `in` rows of the new picture on a screen of h rows:
// from 0 (all old) to h (all new).
void fx_slide_parts(fx_kind_t kind, int in, int h, fx_part_t *old, fx_part_t *fresh);

// The rows of a slide that goes from `from` rows to `to` rows, at `step` of
// FX_END: fast at first, slow at the end.
int fx_slide_in(int step, int from, int to);
