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

// Two pictures where every pixel says which picture and which row it is.
static void pictures(uint16_t *from, uint16_t *to, int w, int h)
{
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            from[y * w + x] = (uint16_t)(0x1000 | y);
            to[y * w + x] = (uint16_t)(0x2000 | y);
        }
    }
}

static void test_fade_ends(void)
{
    enum { W = 9, H = 5, N = W * H };
    uint16_t *from = malloc(N * 2), *to = malloc(N * 2), *out = malloc(N * 2);
    pictures(from, to, W, H);
    static const int before[] = {0, -1, -100000}, after[] = {FX_END, FX_END + 1, 1 << 30};
    for (int i = 0; i < 3; i++) {
        memset(out, 0xAA, N * 2);
        fx_fade(before[i], from, to, out, W, H);
        CHECK(!memcmp(out, from, N * 2));
        fx_fade(after[i], from, to, out, W, H);
        CHECK(!memcmp(out, to, N * 2));
    }
    // No picture at all: nothing is written.
    memset(out, 0xAA, N * 2);
    fx_fade(500, from, to, out, 0, H);
    fx_fade(500, from, to, out, W, 0);
    fx_fade(500, from, to, out, -3, -3);
    CHECK(out[0] == 0xAAAA && out[N - 1] == 0xAAAA);
    free(from);
    free(to);
    free(out);
}

// A slide: the two pieces fill the screen once, each stays inside its
// picture, and the frame made from them is what the eye expects: the old
// picture leaves by the top for the next one, by the bottom for the one
// before, and both stay whole and in order.
static void test_slide_parts(void)
{
    static const int heights[] = {1, 2, 9, 240};
    for (int k = 0; k < 4; k++) {
        const int w = 3, h = heights[k], n = w * h;
        uint16_t *from = malloc((size_t)n * 2), *to = malloc((size_t)n * 2);
        uint16_t *out = malloc((size_t)n * 2);
        pictures(from, to, w, h);
        for (int kind = FX_NEXT; kind <= FX_BACK; kind++) {
            for (int asked = -3; asked <= h + 3; asked++) {
                const int in = asked < 0 ? 0 : asked > h ? h : asked, stay = h - in;
                fx_part_t old, fresh;
                fx_slide_parts((fx_kind_t)kind, asked, h, &old, &fresh);
                CHECK(old.rows == stay && fresh.rows == in);
                CHECK(old.y >= 0 && old.y + old.rows <= h && old.src >= 0);
                CHECK(old.src + old.rows <= h);
                CHECK(fresh.y >= 0 && fresh.y + fresh.rows <= h && fresh.src >= 0);
                CHECK(fresh.src + fresh.rows <= h);
                // One after the other, with no row twice and none missing.
                CHECK((old.y == 0 && fresh.y == old.rows) || (fresh.y == 0 && old.y == fresh.rows));
                memset(out, 0xAA, (size_t)n * 2);
                memcpy(out + old.y * w, from + old.src * w, (size_t)old.rows * w * 2);
                memcpy(out + fresh.y * w, to + fresh.src * w, (size_t)fresh.rows * w * 2);
                for (int y = 0; y < h; y++) {
                    const uint16_t next =
                        y < stay ? (uint16_t)(0x1000 | (y + in)) : (uint16_t)(0x2000 | (y - stay));
                    const uint16_t back =
                        y < in ? (uint16_t)(0x2000 | (y + stay)) : (uint16_t)(0x1000 | (y - in));
                    CHECK(out[y * w] == (kind == FX_NEXT ? next : back));
                    CHECK(out[y * w + w - 1] == out[y * w]);
                }
            }
        }
        free(from);
        free(to);
        free(out);
    }
    // A screen with no rows, or less: two empty pieces.
    fx_part_t old, fresh;
    fx_slide_parts(FX_NEXT, 5, 0, &old, &fresh);
    CHECK(old.rows == 0 && fresh.rows == 0);
    fx_slide_parts(FX_BACK, 5, -7, &old, &fresh);
    CHECK(old.rows == 0 && fresh.rows == 0 && old.y == 0 && fresh.y == 0);
}

// Where a slide is at each step: it starts and ends where asked, goes one
// way only, and never leaves the two ends, forward or back.
static void test_slide_in(void)
{
    static const int ends[][2] = {{0, 240}, {180, 240}, {40, 0}, {240, 0}, {7, 7}, {0, 1}};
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
    CHECK(fx_slide_in(FX_END / 3, 0, 240) > 120);
    CHECK(fx_slide_in(FX_END / 3, 240, 0) < 120);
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
        fx_fade(step, from, to, out, 3, 2);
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
    fx_fade(FX_END / 2, from, to, out, 3, 2);
    int r, g, bl;
    channels(out[0], &r, &g, &bl);
    CHECK(r == 15 && g == 31 && bl == 15);
    // And near the end it is nearly the new picture.
    fx_fade(FX_END - 1, from, to, out, 3, 2);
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
    test_fade_ends();
    test_slide_parts();
    test_slide_in();
    test_fade();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
