// Host unit tests for watch (stackchan/evo-19-watch). Run with scripts/test-host.sh.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../stackchan/evo-19-watch/main/watch.h"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define STEP_US 100000 // 10 frames per second

static uint8_t mem[WATCH_KEEP * WATCH_CELLS];
static watch_t w;
static int64_t now;

static void start(void)
{
    watch_init(&w, mem);
    watch_reset(&w);
    now = 1000000;
}

// A frame: a flat room of brightness base, and a block of 4 x 4 cells at
// (col, row) that is add brighter (add 0: no block).
static bool frame(const watch_cfg_t *cfg, int base, int col, int row, int add, int64_t not_before,
                  watch_out_t *out)
{
    uint8_t *cells = watch_slot(&w);
    memset(cells, base, WATCH_CELLS);
    for (int r = row; add && r < row + 4; r++) {
        for (int c = col; c < col + 4; c++) {
            cells[r * WATCH_COLS + c] = (uint8_t)(base + add);
        }
    }
    now += STEP_US;
    return watch_add(&w, cfg, now, not_before, out);
}

static bool still(watch_out_t *out)
{
    return frame(&watch_default, 60, 0, 0, 0, 0, out);
}

static void test_needs_an_older_frame(void)
{
    start();
    watch_out_t out;
    still(&out);
    CHECK(out.ref_t == 0, "the first frame has nothing to compare with");
    still(&out);
    CHECK(out.ref_t == 0, "a frame 0.1 s old is too new");
    still(&out);
    CHECK(out.ref_t == now - 2 * STEP_US, "0.2 s old will do at the start");
    for (int i = 0; i < 6; i++) {
        still(&out);
    }
    CHECK(out.ref_t == now - 4 * STEP_US, "then the frame from 0.4 s before");
    CHECK(out.cells == 0 && !out.moved, "nothing moved");
}

// Something comes into the picture and stays. It shows against the frames
// from before it came: 4 frames. After that both frames hold it.
static void test_what_stays_is_seen_for_a_while(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    int seen = 0, moved = 0;
    for (int i = 0; i < 8; i++) {
        moved += frame(&watch_default, 60, 20, 10, 40, 0, &out);
        seen += out.cells == 16;
    }
    CHECK(seen == 4, "seen in 4 frames");
    CHECK(moved == 2, "2 frames of 3, two times");
    CHECK(out.cells == 0, "then it is part of the picture");
}

// Looks far apart (1 per second): the frame before is still good to compare
// with, if old_us allows it. With the default it is too old.
static void test_looks_far_apart(void)
{
    start();
    watch_out_t out;
    watch_cfg_t cfg = watch_default;
    cfg.old_us = 2400 * 1000;
    for (int i = 0; i < 3; i++) {
        now += 9 * STEP_US; // frame() adds one more
        frame(&cfg, 60, 0, 0, 0, 0, &out);
    }
    CHECK(out.ref_t == now - 10 * STEP_US, "against the frame of 1 s before");
    now += 9 * STEP_US;
    frame(&cfg, 60, 20, 10, 40, 0, &out);
    CHECK(out.cells == 16, "and movement shows");
    now += 9 * STEP_US;
    frame(&watch_default, 60, 20, 10, 40, 0, &out);
    CHECK(out.ref_t == 0, "with the default, 1 s is too old");
}

// One frame with movement is noise. The second one, at the same place, is
// movement.
static void test_two_frames_agree(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    watch_cfg_t cfg = watch_default;
    cfg.ref_us = STEP_US; // against the frame before, so one frame shows once
    cfg.gap_us = STEP_US;
    CHECK(!frame(&cfg, 60, 20, 10, 40, 0, &out) && out.cells == 16, "one frame: no");
    CHECK(frame(&cfg, 60, 30, 10, 40, 0, &out), "the next one, near it: yes");
    CHECK(fabsf(out.y - 11.5f) < 0.01f, "at the row of the block");
    CHECK(out.x > 20 && out.x < 34, "between where it was and where it is");
}

static void test_one_frame_alone_is_noise(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    // Something shows in one frame only, then the room is as before. That
    // frame differs from the one 0.4 s before it. And 0.4 s later, the frame
    // of that time differs from it. Two frames with movement, 4 frames apart.
    int moved = 0, seen = 0;
    moved += frame(&watch_default, 60, 20, 10, 40, 0, &out);
    seen += out.cells == 16;
    for (int i = 0; i < 7; i++) {
        moved += still(&out);
        seen += out.cells == 16;
    }
    CHECK(seen == 2, "it shows in two frames");
    CHECK(moved == 0, "too far apart to agree");
}

// Two frames with movement, one after the other, but far from each other.
static void test_far_places_do_not_agree(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    CHECK(!frame(&watch_default, 60, 2, 2, 40, 0, &out) && out.cells == 16, "at the left: one");
    CHECK(!frame(&watch_default, 60, 34, 24, 40, 0, &out) && out.cells == 16,
          "at the right: one more, but not near the first");
    CHECK(frame(&watch_default, 60, 33, 23, 40, 0, &out), "again at the right: yes");
}

// Something slow: each cell changes by 4 per frame. Against the frame before
// that is under the limit of 10. Against 0.4 s before it is 16.
static void test_slow_change_is_seen(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    watch_cfg_t fast = watch_default;
    fast.ref_us = fast.gap_us = STEP_US;
    int moved = 0;
    for (int i = 1; i <= 10; i++) {
        moved += frame(&fast, 60, 20, 10, 4 * i, 0, &out);
    }
    CHECK(moved == 0 && out.cells == 0, "not seen against the frame before");
    start();
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    for (int i = 1; i <= 10; i++) {
        moved += frame(&watch_default, 60, 20, 10, 4 * i, 0, &out);
    }
    CHECK(moved > 0, "seen against 0.4 s before");
}

// The light of the whole room changes: no cell stands out.
static void test_the_whole_frame_changes(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    int moved = 0;
    for (int i = 1; i <= 6; i++) {
        moved += frame(&watch_default, 60 + 5 * i, 0, 0, 0, 0, &out);
        CHECK(out.cells == 0, "all the cells changed the same");
    }
    // Half the picture changes: too many cells.
    uint8_t *cells = watch_slot(&w);
    memset(cells, 90, WATCH_CELLS);
    memset(cells, 200, WATCH_CELLS / 2);
    now += STEP_US;
    moved += watch_add(&w, &watch_default, now, 0, &out);
    CHECK(out.cells > watch_default.max_cells && !moved, "too many cells: not movement");
}

// The head moved: the frames from before don't count, and the votes start
// again.
static void test_after_a_head_move(void)
{
    start();
    watch_out_t out;
    for (int i = 0; i < 8; i++) {
        still(&out);
    }
    watch_cfg_t cfg = watch_default;
    cfg.ref_us = cfg.gap_us = STEP_US;
    CHECK(!frame(&cfg, 60, 20, 10, 40, 0, &out) && out.cells == 16, "one frame with movement");
    const int64_t still_at = now + 3 * STEP_US;
    // The picture is another one now (the head looks elsewhere).
    CHECK(!frame(&cfg, 90, 5, 5, 40, still_at, &out) && out.ref_t == 0, "the head moves: no frame");
    CHECK(!frame(&cfg, 90, 5, 5, 40, still_at, &out) && out.ref_t == 0, "still moving");
    CHECK(!frame(&cfg, 90, 5, 5, 40, still_at, &out) && out.ref_t == 0,
          "the first still frame has nothing to compare with");
    CHECK(!frame(&cfg, 90, 5, 5, 40, still_at, &out) && out.ref_t == now - STEP_US,
          "the next one has, and nothing moved");
    CHECK(out.cells == 0, "the new picture is the same in both");
    CHECK(!frame(&cfg, 90, 9, 5, 40, still_at, &out) && out.cells > 0,
          "movement now: one frame is not enough");
}

int main(void)
{
    printf("watch host tests\n");
    test_needs_an_older_frame();
    test_looks_far_apart();
    test_what_stays_is_seen_for_a_while();
    test_two_frames_agree();
    test_one_frame_alone_is_noise();
    test_far_places_do_not_agree();
    test_slow_change_is_seen();
    test_the_whole_frame_changes();
    test_after_a_head_move();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
