// track: the head follows one face the camera sees (see aim.h for which),
// and turns toward movement when there is none. From 17-motion. It can stop and give
// its memory back: see track_quiet().
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Make the finder task. Nothing runs yet: track_step() starts the camera.
esp_err_t track_init(void);
// Stop for a talk or a recording: the finder stops the camera and frees the
// face model, and the servos lose their power, so the microphones hear no
// motor. Returns when all of that is done (about half a second). From any
// task. track_step() starts everything again once it is called with
// quiet = false.
void track_quiet(void);
// Once per frame, from the face task. quiet: the camera is not wanted (a
// talk or a recording is on, or nobody follows and the camera view is
// closed). move: the head may follow the face and turn to movement; with false
// the finder still finds faces, for the camera view and the eyes. now is
// esp_timer_get_time().
void track_step(int64_t now, bool quiet, bool move);
// The camera view. track_show(true): the finder hands its frames to the
// screen, and works at full speed. track_frame(): from the face task, in a
// loop while the view is open. It shows the next frame, 320 x 240, with a
// box on each face (green for the one the head follows) and the center, and
// waits at most one tick for it. Nothing to show while the finder is stopped.
void track_show(bool on);
void track_frame(void);
// How far the face is from the center of the camera frame, -1 to 1 on each
// axis, for the eyes. 0 with no face.
void track_eyes(float *x, float *y);
// One line for GET /face. Returns its length.
int track_status(char *text, size_t size);
// The camera test: frames per second straight from the camera, and the
// brightness and contrast of a frame (0 to 255). Only while the camera
// runs. Takes about 1 s. Writes one line for GET /cam, returns its length.
int track_cam_test(char *text, size_t size);
// Read a camera register (val < 0) or write it and read it back. Page 0 of
// the GC0308. Returns the value, or -1 if the camera is off or the write
// failed. To try settings without a new build; a restart of the camera
// (a talk, sleep) loads the driver's values again.
int track_cam_reg(int reg, int val);
// To compare settings without a new build. The degrees from the center to
// the edge of the frame for yaw and pitch (0 or less: no change), and the
// delay fix on (1) or off (0, as before 2026-11-30; -1: no change). Kept until
// a restart.
void track_tune(float yaw, float pitch, int fix);
// Turn the head this many degrees away, on axis 'y' (yaw) or 'p' (pitch), at
// the next track_step(). Following then brings it back to the face. The
// record has a "kick" line, then the moves.
void track_kick(char axis, float degrees);
// Frames taken before from + 0.4 s don't count for movement. From the face
// task, after each head move, when the torque goes off, and when something
// in front of the camera goes away.
void track_settle(int64_t from);
// To try movement settings without a new build: the brightness change that
// makes a cell count (0 to 155, default 10) and the fewest cells that count
// as movement (default 6), and the wait after the torque goes off before
// frames count again (default 2500 ms). 0 or less: no change. Kept until a
// restart.
void track_motion_tune(int diff, int min, int settle_ms);
// To compare on the robot, until a restart: how often the finder looks for
// movement with no face (ms, 50 to 1000, default 100), how old the frame is
// that each look compares with (ms, 50 to 600, default 400; the frames of
// 0.7 s are kept), and how many of the last 3 frames must show movement at
// about the same place (1 to 3, default 2). Out of range: no change.
// 400,400,1 is about 17-motion: every 0.4 s, against the frame before, and
// one frame is enough.
void track_watch(int ms, int ref_ms, int need);
// To compare on the robot, until a restart: the zoom on (1) or off (0; -1:
// no change), and the score each face model needs (MSR, MNP; 0 to 1,
// default 0.35 and 0.5; out of range: no change).
void track_zoom(int on, float msr, float mnp);
// To compare on the robot, until a restart: the aim (aim.h) on (1) or off
// (0, as 17-motion: the biggest face of each find, as it comes; -1: no
// change), the filter's alpha and beta (0 to 1, default 0.5 and 0.1; out of
// range: no change), and how far ahead the aim looks at most, in ms (default
// 300; under 0: no change).
void track_aim(int on, float alpha, float beta, int lead_ms);
// To compare follow settings until a restart: the shortest follow move in
// ms (default 250; under 100: no change), the part of the way to the face
// each move goes (default 0.65; 0 or less: no change), and where the head
// stops following, -1 to 1 from the center (default 0.08; 0 or less: no
// change). 150,1,0.15 is how it was before 2026-12-02.
void track_smooth(int min_ms, float gain, float out);
// bench-01. The follow rule: 0 ours (20-sleep's), 1 the one of M5Stack's
// UiFlow2 example (official.h). The search with no face: 0 watch (ours: turn
// toward movement), 1 home (the example: back to the middle after 20 finds
// with no face), 2 idle (the factory firmware: a random look every 4 to 8 s).
// Out of range: no change. The face task makes the change at its next step,
// and /track.csv gets a "bench" line. Kept until a restart.
void track_bench(int follow, int search);
// One line for GET /face. Returns its length.
int track_bench_status(char *text, size_t size);
