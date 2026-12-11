// watch: did something move in front of the camera, and where.
//
// 17-motion looked for movement once per face find. With no face that is 2
// times per second, each frame against the one before, and one such pair was
// enough for a turn. On the robot, 20 turns in 90 s and only 3 ended with a
// face (2026-12-02).
//
// Here the frames come about 10 times per second, and three things change:
// - each frame is compared with one from about 0.4 s before, not with the
//   last one. Something slow changes little in 0.1 s, but enough in 0.4 s;
// - the last few frames are kept, so after a head move the wait is short:
//   any kept frame taken with the head still will do, if it is old enough;
// - one frame with movement is not enough. It takes 2 of the last 3, with
//   the movement at about the same place. Noise comes once, or here and
//   there. A person stays.
//
// The frame is cut into 40 x 30 cells, and the caller gives each cell's
// brightness. Plain C only, so the host tests can run it
// (tests/host/test_watch.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WATCH_COLS  40
#define WATCH_ROWS  30
#define WATCH_CELLS (WATCH_COLS * WATCH_ROWS)
#define WATCH_KEEP  8 // frames kept: 0.7 s at 10 frames per second
#define WATCH_VOTES 3 // the last frames that vote

typedef struct {
    int64_t ref_us; // compare with a frame this old (the newest one that is)
    int64_t gap_us; // if none is that old yet, the oldest one, if it is this old
    int64_t old_us; // never one older than this (the frames stopped for a while)
    int diff;       // a cell changed if its brightness changed by more than this
    int min_cells;  // fewer changed cells: noise
    int max_cells;  // more: the whole picture changed (the light, the head)
    int need;       // frames with movement, of the last WATCH_VOTES (1 to 3)
    int near;       // and their centers this close to each other, in cells
} watch_cfg_t;

extern const watch_cfg_t watch_default;

typedef struct {
    uint8_t *mem;          // WATCH_KEEP grids of WATCH_CELLS
    int64_t t[WATCH_KEEP]; // when each was taken, 0: empty
    int next;              // the grid the next frame goes to
    bool hit[WATCH_VOTES]; // the last frames: movement or not ([0] the newest)
    float hx[WATCH_VOTES], hy[WATCH_VOTES];
} watch_t;

// What one frame gave.
typedef struct {
    int64_t ref_t; // the frame it was compared with, 0: none
    int cells;     // cells that changed
    float x, y;    // their center, in cells (weighted by how much each changed)
    int noise100;  // the average change of a cell, x 100
    bool moved;    // enough frames agree: something moved, at x, y
} watch_out_t;

// mem: room for WATCH_KEEP * WATCH_CELLS bytes.
void watch_init(watch_t *w, uint8_t *mem);
// Forget the frames and the votes (the camera starts again).
void watch_reset(watch_t *w);
// Where to write the cells of the next frame.
uint8_t *watch_slot(watch_t *w);
// The cells in watch_slot() are a frame taken at t. Frames taken before
// not_before don't count (the head moved then). Returns out->moved. After a
// true, the votes start again.
bool watch_add(watch_t *w, const watch_cfg_t *cfg, int64_t t, int64_t not_before, watch_out_t *out);

#ifdef __cplusplus
}
#endif
