// official: what M5Stack's own code does with the head, to compare with ours.
//
// Two sources, both MIT, both read on 2026-12-14:
// - the face tracking example of UiFlow2 for StackChan
//   (m5stack/uiflow-micropython, examples/controllers/stackchan/
//   stackchan_face_tracking_example.py): follow a face, and go back to the
//   middle when it is gone;
// - the idle moves of the factory firmware (m5stack/StackChan,
//   firmware/main/stackchan/modifiers/idle_motion.h): look at a random spot
//   every 4 to 8 s. The factory firmware does not look for faces.
//
// The numbers are theirs. Angles are in degrees from the servo's zero, as in
// our tr_servo: both use 3.2 servo steps per degree and the same zero.
//
// Plain C and math only, so the host tests and the simulation can run it
// (tests/host/test_bench.c, sim/sim.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The example's numbers.
#define OFFICIAL_SMOOTH    0.1f   // SMOOTH: the part of the way to the goal, each find
#define OFFICIAL_DEAD      0.06f  // DEADZONE_NORM: a smaller error counts as 0
#define OFFICIAL_YAW_GAIN  135.0f // degrees of yaw for an error of 1
#define OFFICIAL_YAW_MAX   135.0f
#define OFFICIAL_PITCH_MID 45.0f // Y_NEUTRAL: also the degrees of pitch for an error of 1
#define OFFICIAL_PITCH_MAX 90.0f
#define OFFICIAL_MOVE_MS   100  // each follow move
#define OFFICIAL_LOST      20   // more finds than this with no face: go to the middle
#define OFFICIAL_HOME_MS   1000 // that move

typedef struct {
    float yaw, pitch; // angle_x, angle_y: the smoothed goal
    int lost;         // lost_frame: finds in a row with no face
    bool neutral;     // the head was sent to the middle
} official_t;

typedef struct {
    bool move;        // send this move
    float yaw, pitch; // degrees
    int ms;
} official_move_t;

// As the example's setup(): the goal in the middle (yaw 0, pitch 45).
void official_reset(official_t *o);
// A find with a face. ex, ey: the center of the first face the model gives,
// -1 to 1 from the center of the frame (right and down are positive). The
// example turns the head left for a positive ex, because its yaw grows the
// other way; yaw_sign is 1 or -1 so that the head turns toward the face on
// our robot. Always a move.
official_move_t official_face(official_t *o, float ex, float ey, float yaw_sign);
// A find with no face. A move to the middle after OFFICIAL_LOST of them, once.
// The smoothed goal stays where it was, as in the example: the next face
// starts from there.
official_move_t official_no_face(official_t *o);

// The factory firmware's idle moves. Its angles are in tenths of a degree;
// here they are degrees.
typedef struct {
    uint32_t rng;    // our own random numbers, so a test can repeat them
    int64_t next_us; // the next look
} official_idle_t;

// The first look comes 1 s after the start, as in the firmware.
void official_idle_reset(official_idle_t *i, uint32_t seed, int64_t now_us);
// After a pause (a face was followed): the next look comes in 0.5 s.
void official_idle_resume(official_idle_t *i, int64_t now_us);
// Call often. busy: the head is still moving (the look then waits 0.5 s
// more). yaw, pitch: where the head is now. True when it is time for a look:
// *move has where to. The factory firmware moves with a spring; speed (0 to
// 1000) sets how stiff. We send one move of about the time that spring takes
// (see official.c).
bool official_idle_step(official_idle_t *i, int64_t now_us, bool busy, float yaw, float pitch,
                        official_move_t *move);

#ifdef __cplusplus
}
#endif
