// Host tests for cores3-lite/evo-07-kitchen's fx.c: the frames of a photo
// that comes in. The pictures are on the heap, so that the sanitizers see a
// write or a read one pixel too far.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../cores3-lite/evo-07-kitchen/main/fx.h"

static int failures;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

// A color in the panel's byte order, and back to its three channels.
static uint16_t rgb(int r, int g, int b)
{
    const uint16_t c = (uint16_t)(r << 11 | g << 5 | b);
    return (uint16_t)(c >> 8 | c << 8);
}

static void channels(uint16_t v, int *r, int *g, int *b)
{
    const uint16_t c = (uint16_t)(v >> 8 | v << 8);
    *r = c >> 11;
    *g = (c >> 5) & 63;
    *b = c & 31;
}

static bool between(int v, int a, int b)
{
    return a <= b ? v >= a && v <= b : v >= b && v <= a;
}

// Two pictures where every pixel says which picture and which column it is.
static void pictures(uint16_t *from, uint16_t *to, int w, int h)
{
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            from[y * w + x] = (uint16_t)(0x1000 | x);
            to[y * w + x] = (uint16_t)(0x2000 | x);
        }
    }
}

static void test_ends(void)
{
    enum { W = 9, H = 5, N = W * H };
    uint16_t *from = malloc(N * 2), *to = malloc(N * 2), *out = malloc(N * 2);
    pictures(from, to, W, H);
    for (int kind = FX_FADE; kind <= FX_BACK; kind++) {
        static const int before[] = {0, -1, -100000}, after[] = {FX_END, FX_END + 1, 1 << 30};
        for (int i = 0; i < 3; i++) {
            memset(out, 0xAA, N * 2);
            fx_frame((fx_kind_t)kind, before[i], from, to, out, W, H);
            CHECK(!memcmp(out, from, N * 2));
            fx_frame((fx_kind_t)kind, after[i], from, to, out, W, H);
            CHECK(!memcmp(out, to, N * 2));
        }
    }
    // No picture at all: nothing is written.
    memset(out, 0xAA, N * 2);
    fx_frame(FX_NEXT, 500, from, to, out, 0, H);
    fx_frame(FX_FADE, 500, from, to, out, W, 0);
    fx_frame(FX_BACK, 500, from, to, out, -3, -3);
    CHECK(out[0] == 0xAAAA && out[N - 1] == 0xAAAA);
    free(from);
    free(to);
    free(out);
}

// A slide: each row is a piece of the old picture and a piece of the new
// one, both whole and in order, and the new piece only grows.
static void test_slide(void)
{
    static const int widths[] = {1, 2, 9, 320};
    for (int k = 0; k < 4; k++) {
        const int w = widths[k], h = 3, n = w * h;
        uint16_t *from = malloc((size_t)n * 2), *to = malloc((size_t)n * 2);
        uint16_t *out = malloc((size_t)n * 2);
        pictures(from, to, w, h);
        for (int kind = FX_NEXT; kind <= FX_BACK; kind++) {
            int last = 0;
            for (int step = 1; step < FX_END; step++) {
                fx_frame((fx_kind_t)kind, step, from, to, out, w, h);
                int in = 0;
                for (int x = 0; x < w; x++) {
                    in += (out[x] & 0xF000) == 0x2000;
                }
                CHECK(in >= last && in <= w);
                last = in;
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        const int stay = w - in;
                        // To the next: the old one leaves by the left.
                        const uint16_t next = x < stay ? (uint16_t)(0x1000 | (x + in))
                                                       : (uint16_t)(0x2000 | (x - stay));
                        const uint16_t back = x < in ? (uint16_t)(0x2000 | (x + stay))
                                                     : (uint16_t)(0x1000 | (x - in));
                        CHECK(out[y * w + x] == (kind == FX_NEXT ? next : back));
                    }
                }
            }
            CHECK(w < 9 || last >= w - 1); // nearly there at the end
            if (w == 320) {
                // Fast at first: more than half of the way in the first third.
                fx_frame((fx_kind_t)kind, FX_END / 3, from, to, out, w, h);
                int in = 0;
                for (int x = 0; x < w; x++) {
                    in += (out[x] & 0xF000) == 0x2000;
                }
                CHECK(in > w / 2);
            }
        }
        free(from);
        free(to);
        free(out);
    }
}

// A slide by hand: the frame has the columns asked for, for any number, and
// a few rows of a picture work as a picture.
static void test_slide_by_hand(void)
{
    enum { W = 9, H = 5, N = W * H };
    uint16_t *from = malloc(N * 2), *to = malloc(N * 2), *out = malloc(N * 2);
    pictures(from, to, W, H);
    static const int asked[] = {-100000, -1, 0, 1, 4, 8, 9, 10, 1 << 30};
    for (int kind = FX_NEXT; kind <= FX_BACK; kind++) {
        for (int i = 0; i < 9; i++) {
            const int in = asked[i] < 0 ? 0 : asked[i] > W ? W : asked[i], stay = W - in;
            memset(out, 0xAA, N * 2);
            fx_slide((fx_kind_t)kind, asked[i], from, to, out, W, H);
            for (int j = 0; j < N; j++) {
                const int x = j % W;
                const uint16_t next =
                    x < stay ? (uint16_t)(0x1000 | (x + in)) : (uint16_t)(0x2000 | (x - stay));
                const uint16_t back =
                    x < in ? (uint16_t)(0x2000 | (x + stay)) : (uint16_t)(0x1000 | (x - in));
                CHECK(out[j] == (kind == FX_NEXT ? next : back));
            }
        }
    }
    // Rows 2 and 3 only, into a picture of two rows: nothing else is read or written.
    uint16_t *band = malloc(2 * W * 2);
    fx_slide(FX_NEXT, 4, from + 2 * W, to + 2 * W, band, W, 2);
    fx_slide(FX_NEXT, 4, from, to, out, W, H);
    CHECK(!memcmp(band, out + 2 * W, 2 * W * 2));
    // No picture at all: nothing is written.
    memset(out, 0xAA, N * 2);
    fx_slide(FX_NEXT, 4, from, to, out, 0, H);
    fx_slide(FX_BACK, 4, from, to, out, W, -1);
    CHECK(out[0] == 0xAAAA && out[N - 1] == 0xAAAA);
    free(from);
    free(to);
    free(out);
    free(band);
}

// Where a slide is at each step: it starts and ends where asked, goes one
// way only, and never leaves the two ends, forward or back.
static void test_slide_in(void)
{
    static const int ends[][2] = {{0, 320}, {180, 320}, {40, 0}, {320, 0}, {7, 7}, {0, 1}};
    for (int k = 0; k < 6; k++) {
        const int from = ends[k][0], to = ends[k][1];
        CHECK(fx_slide_in(0, from, to) == from && fx_slide_in(-5, from, to) == from);
        CHECK(fx_slide_in(FX_END, from, to) == to && fx_slide_in(1 << 30, from, to) == to);
        int last = from;
        for (int step = 1; step < FX_END; step++) {
            const int in = fx_slide_in(step, from, to);
            CHECK(between(in, from, to) && between(in, last, to));
            last = in;
        }
    }
    // Fast at first: more than half of the way in the first third.
    CHECK(fx_slide_in(FX_END / 3, 0, 320) > 160);
    CHECK(fx_slide_in(FX_END / 3, 320, 0) < 160);
}

// A fade: every channel of every pixel stays between the two pictures and
// goes one way only, and equal pixels do not change.
static void test_fade(void)
{
    enum { N = 6 };
    uint16_t *from = malloc(N * 2), *to = malloc(N * 2), *out = malloc(N * 2),
             *last = malloc(N * 2);
    const uint16_t a[N] = {rgb(0, 0, 0),  rgb(31, 63, 31), rgb(31, 0, 0),
                           rgb(0, 63, 0), rgb(7, 40, 19),  rgb(12, 34, 5)};
    const uint16_t b[N] = {rgb(31, 63, 31), rgb(0, 0, 0),   rgb(0, 0, 31),
                           rgb(31, 0, 31),  rgb(7, 40, 19), rgb(30, 2, 17)};
    memcpy(from, a, sizeof(a));
    memcpy(to, b, sizeof(b));
    memcpy(last, a, sizeof(a));
    for (int step = 1; step < FX_END; step++) {
        fx_frame(FX_FADE, step, from, to, out, 3, 2);
        for (int i = 0; i < N; i++) {
            int r, g, bl, r0, g0, b0, r1, g1, b1, rl, gl, bll;
            channels(out[i], &r, &g, &bl);
            channels(a[i], &r0, &g0, &b0);
            channels(b[i], &r1, &g1, &b1);
            channels(last[i], &rl, &gl, &bll);
            CHECK(between(r, r0, r1) && between(g, g0, g1) && between(bl, b0, b1));
            CHECK(between(r, rl, r1) && between(g, gl, g1) && between(bl, bll, b1));
        }
        CHECK(out[4] == a[4]);
        memcpy(last, out, N * 2);
    }
    // Half way, black to white is a middle gray.
    fx_frame(FX_FADE, FX_END / 2, from, to, out, 3, 2);
    int r, g, bl;
    channels(out[0], &r, &g, &bl);
    CHECK(r == 15 && g == 31 && bl == 15);
    // And near the end it is nearly the new picture.
    fx_frame(FX_FADE, FX_END - 1, from, to, out, 3, 2);
    channels(out[0], &r, &g, &bl);
    CHECK(r >= 29 && g >= 60 && bl >= 29);
    free(from);
    free(to);
    free(out);
    free(last);
}

int main(void)
{
    printf("fx host tests\n");
    test_ends();
    test_slide();
    test_slide_by_hand();
    test_slide_in();
    test_fade();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
