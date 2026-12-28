// tap: a double tap on the head, from the levels of the touch sensor.
//
// The sensor (Si12T) gives a level from 0 to 3 for each of its three zones, 2 bits each. A tap is
// a short touch: a zone that was at 0 gets stronger, and soon all the zones are back where they
// were. A double tap is two taps close together, and then nothing. A hand that stays, a stroke,
// three taps, or taps with a hand already on the head are not one.
//
// No hardware in here: tests/host/test_tap.c runs it on gestures recorded on the robot.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int rest; // the levels with no touch going on; below 0: none yet
    int taps; // touches in this gesture so far
    bool down, spoiled;
    int64_t t_down, t_up;
} tap_t;

enum {
    TAP_NONE,    // no gesture ended
    TAP_DOUBLE,  // a double tap ended
    TAP_OTHER,   // one tap, or three and more
    TAP_SPOILED, // touches that were not taps: too long, or with a hand on the head
};

void tap_init(tap_t *t);

// Call it every 20 ms or so with the zones' levels (below 0: not read). max_ms: a touch longer
// than this is not a tap; after_ms: no new touch for this long ends the gesture. Returns what
// ended, once, with the number of touches in *touches.
int tap_step(tap_t *t, int64_t now_us, int levels, int max_ms, int after_ms, int *touches);
