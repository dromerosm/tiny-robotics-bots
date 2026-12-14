// aim: which face the head follows, and where that face is now.
//
// 17-motion followed the biggest box of each find, as it came. Three things
// were wrong with that:
// - with two people, the head could jump from one to the other and back;
// - the box moves about 2 degrees from find to find, and the head with it;
// - a frame is about 0.2 s old when its find ends, so the head aimed at
//   where a moving face was, not where it is.
//
// Here the faces of each find come as angles in the room (where the head was
// when the camera took the frame, plus where the face was in the frame), so
// the head's own moves don't look like the face moving. aim keeps one face:
// the one nearest to where it expects the face it follows. It smooths that
// face's angle and speed with an alpha-beta filter, and says where the face
// is at a later time.
//
// Plain C and math only, so the host tests can run it (tests/host/test_aim.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    // The filter: how much of each new find goes into the angle (0 to 1; 1
    // is no smoothing) and into the speed. More is faster and noisier.
    float alpha, beta;
    float max_rate; // degrees per second: the speed is kept below this
    // A find belongs to the face we follow if it is within gate_deg of where
    // we expect that face, plus gate_rate degrees for each second since the
    // last find of it.
    float gate_deg, gate_rate;
    // Another face takes over when it is bigger_ratio times as wide as ours
    // for bigger_finds finds in a row, or when ours was not found for
    // miss_finds finds in a row while others were.
    float bigger_ratio;
    int bigger_finds, miss_finds;
    int64_t lost_us; // no find of our face for this long: start again
} aim_cfg_t;

// The settings we start with (see aim.c for the reasons).
extern const aim_cfg_t aim_default;

typedef struct {
    float yaw, pitch; // degrees, in the room
    float w;          // the box's width, pixels
} aim_face_t;

typedef struct {
    bool on;          // we follow a face
    int64_t t;        // when the camera took the last frame with it (microseconds)
    float x[2], v[2]; // yaw and pitch: degrees, and degrees per second
    float w;          // its width at the last find
    int misses;       // finds in a row without it
    int bigger;       // finds in a row with a much bigger other face
} aim_t;

void aim_reset(aim_t *a);
// A find: n faces (0 or more) from a frame taken at time t. Returns the
// index of the face we follow, or -1 if it is not among them (aim then goes
// on from the last find of it, until lost_us).
int aim_update(aim_t *a, const aim_cfg_t *cfg, const aim_face_t *faces, int n, int64_t t);
// Where the face is at time t: its last angle plus its speed times the time
// since then, but no more than max_lead_s seconds of it. False with no face.
bool aim_at(const aim_t *a, int64_t t, float max_lead_s, float *yaw, float *pitch);

#ifdef __cplusplus
}
#endif
