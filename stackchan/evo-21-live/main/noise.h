// noise: the change a cell needs to count as movement follows the camera's noise.
//
// The finder measures the noise: the average change of a cell between two frames with nothing
// moving, x 100 (watch.h). The camera gets more gain in a dim room (track.c, cam_gain), and its
// noise grows with it: 0.2 to 0.3 with the driver's gain, 0.6 with more gain in an empty dark
// room, and up to 1.8 with someone there (2026-12-30). A fixed limit that is right for one of
// them is too low or too high for the other.
//
// So a cell counts only if it changed by NOISE_TIMES the noise, and never by less than the limit
// set for a quiet picture. At most twice that limit: frames with a little movement count as
// noise too, and they must not make the robot blind to movement.
#pragma once

#define NOISE_TIMES 8

// diff: the limit for a quiet picture. noise100: the noise x 100, below 0 if not known yet.
// Returns the limit to use, from diff to 2 * diff.
int noise_diff(int diff, int noise100);
