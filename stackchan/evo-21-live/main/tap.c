// tap: see tap.h.
#include "tap.h"

#define STAY_US 3000000 // up for this long: not a touch any more

// Some zone of now is stronger than in rest; from_zero: only zones that rest at 0 count.
static bool above(int now, int rest, bool from_zero)
{
    for (int z = 0; z < 3; z++) {
        const int n = now >> 2 * z & 3, r = rest >> 2 * z & 3;
        if (n > r && (!from_zero || r == 0)) {
            return true;
        }
    }
    return false;
}

void tap_init(tap_t *t)
{
    *t = (tap_t){.rest = -1};
}

int tap_step(tap_t *t, int64_t now, int levels, int max_ms, int after_ms, int *touches)
{
    if (levels < 0) {
        return TAP_NONE;
    }
    if (t->rest < 0) {
        t->rest = levels;
    }
    if (t->down) {
        if (!above(levels, t->rest, false)) { // the touch ends
            t->down = false;
            t->t_up = now;
            t->taps++;
            t->spoiled |= now - t->t_down > max_ms * 1000LL;
            t->rest = levels;
        } else if (now - t->t_down > STAY_US) {
            // A hand that stays, or a zone that stays at a level with no hand on it (ours did,
            // for minutes). Either way this is the rest now.
            t->down = false;
            t->t_up = now;
            t->taps++;
            t->spoiled = true;
            t->rest = levels;
        }
        return TAP_NONE;
    }
    if (above(levels, t->rest, true)) { // a touch begins
        t->down = true;
        t->t_down = now;
        if (!t->taps) {
            // With a hand on the head already (two zones or more at 2 or 3), its small changes
            // look like taps. A zone at 1 is no hand: zones stay there for a while after a touch.
            int on = 0;
            for (int z = 0; z < 3; z++) {
                on += (t->rest >> 2 * z & 3) >= 2;
            }
            t->spoiled = on >= 2;
        }
        return TAP_NONE;
    }
    t->rest = levels; // no zone that rests at 0 is up: the rest follows the levels
    if (!t->taps || now - t->t_up < after_ms * 1000LL) {
        return TAP_NONE;
    }
    const int ended = t->spoiled ? TAP_SPOILED : t->taps == 2 ? TAP_DOUBLE : TAP_OTHER;
    if (touches) {
        *touches = t->taps;
    }
    t->taps = 0;
    t->spoiled = false;
    return ended;
}
