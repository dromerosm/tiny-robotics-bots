// fx: the frames of a photo that comes in over the one before.
//
// The pictures are w x h pixels of 16 bits in the panel's byte order, as gfx
// has them. No memory of its own, and nothing of the board in it.
#pragma once

#include <stdint.h>

typedef enum {
    FX_FADE, // the new one shows through the old one
    FX_NEXT, // the new one comes in from the right and pushes the old one out
    FX_BACK, // the same, from the left
} fx_kind_t;

#define FX_END 1024

// Writes to `out` the frame at `step`: 0 is all `from`, FX_END is all `to`.
// A slide starts fast and ends slow. `out` must not be `from` or `to`.
void fx_frame(fx_kind_t kind, int step, const uint16_t *from, const uint16_t *to, uint16_t *out,
              int w, int h);

// A slide (FX_NEXT or FX_BACK) by hand, for a photo that follows a finger:
// writes the frame with `in` columns of `to` on the screen, from 0 (all
// `from`) to w (all `to`). The pictures can be a few rows of a bigger one.
void fx_slide(fx_kind_t kind, int in, const uint16_t *from, const uint16_t *to, uint16_t *out,
              int w, int h);

// The columns of a slide that goes from `from` columns to `to` columns, at
// `step` of FX_END: fast at first, slow at the end.
int fx_slide_in(int step, int from, int to);
