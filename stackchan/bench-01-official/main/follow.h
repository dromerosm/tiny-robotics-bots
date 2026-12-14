// follow: one axis of our follow move, as 20-sleep does it (from 17-motion
// and 18-aim). It was inside track.c; here it is on its own, with no ESP-IDF
// in it, so the simulation can run the same code as the robot (sim/sim.c).
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// 20-sleep's numbers (see track.c for the story of each).
#define FOLLOW_DEAD     0.15f // no move while the face is this close to the center
#define FOLLOW_DEAD_OUT 0.08f // once the axis follows, it stops here
#define FOLLOW_GAIN     0.65f
#define FOLLOW_MIN_MS   250
#define MS_PER_DEG      25 // move time per degree: about 40 degrees per second
#define MOVE_MAX_MS     600

typedef struct {
    float gain;     // the part of the way to the face each move goes
    float dead_in;  // the head starts to follow when the face is this far from the center
    float dead_out; // and stops when it is this close
    int ms_per_deg; // move time per degree
    int min_ms;     // the shortest move
    int max_ms;     // the longest
} follow_cfg_t;

// The numbers above.
extern const follow_cfg_t follow_default;

// Move time for a turn of this many degrees: about the same speed for small
// and big turns, from min_ms to max_ms.
int follow_move_ms(float degrees, int ms_per_deg, int min_ms, int max_ms);

// err: where the face is, -1 to 1, as seen from where the head was when the
// camera took the frame (was). here: where the head is now. goal: the last
// goal sent on this axis. moving: a move was still going when the camera took
// the frame. active: the axis follows now (between the two dead zones),
// updated. True if the head should move: to *to, in *ms.
bool follow_plan(const follow_cfg_t *cfg, bool *active, float goal, float err, float sign,
                 float half_view, float lo, float hi, float was, float here, bool moving, float *to,
                 int *ms);

#ifdef __cplusplus
}
#endif
