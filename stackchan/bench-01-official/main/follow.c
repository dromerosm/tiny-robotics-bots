// follow: see follow.h.
#include "follow.h"

#include <math.h>

const follow_cfg_t follow_default = {
    .gain = FOLLOW_GAIN,
    .dead_in = FOLLOW_DEAD,
    .dead_out = FOLLOW_DEAD_OUT,
    .ms_per_deg = MS_PER_DEG,
    .min_ms = FOLLOW_MIN_MS,
    .max_ms = MOVE_MAX_MS,
};

int follow_move_ms(float degrees, int ms_per_deg, int min_ms, int max_ms)
{
    const int ms = (int)(fabsf(degrees) * ms_per_deg);
    return ms < min_ms ? min_ms : ms > max_ms ? max_ms : ms;
}

// The new goal is was plus err times half the view. Before 2026-11-30 it was
// where the head is now plus err, and the finds made from frames taken
// before a move ended added that move again: the head went past the face,
// mostly up and down.
bool follow_plan(const follow_cfg_t *cfg, bool *active, float goal, float err, float sign,
                 float half_view, float lo, float hi, float was, float here, bool moving,
                 float *to, int *ms)
{
    const float t = fminf(fmaxf(was + sign * err * half_view * cfg->gain, lo), hi);
    // Out of the dead zone: turn. In it, but the head still goes somewhere
    // else (it was sent there from older frames): stop it where the face is.
    // Only to cut a move short, never to turn back: the finder's box moves
    // about 2 degrees from frame to frame, and a brake that could turn back
    // made yaw swing (2026-11-30: 5 turns back a minute instead of 1).
    const bool short_of_goal = (t - was) * (goal - was) > 0 && fabsf(t - was) < fabsf(goal - was);
    // The dead zone: dead_in to start, dead_out once the axis follows.
    const float dead = *active ? cfg->dead_out : cfg->dead_in;
    if (fabsf(err) <= dead &&
        !(moving && short_of_goal && fabsf(t - goal) > cfg->dead_in * half_view)) {
        *active = false;
        return false;
    }
    *active = true;
    *to = t;
    *ms = follow_move_ms(t - here, cfg->ms_per_deg, cfg->min_ms, cfg->max_ms);
    return true;
}
