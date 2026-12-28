// Host unit tests for tap (stackchan/evo-21-live). Run with scripts/test-host.sh.
//
// A gesture is the levels before it, then each change as ms:levels, in hex, 2 bits a zone. They
// are from the robot's log on 2026-12-28 (debug build), but for the three marked "made up".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../stackchan/evo-21-live/main/tap.h"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define STEP_MS  20
#define MAX_MS   600
#define AFTER_MS 450

// Plays a gesture: a second at rest, the changes, then 5 s with the last levels. Returns what
// ended first (TAP_NONE: nothing did), with its touches.
static int play(int rest, const char *changes, int *touches)
{
    int at[32], lv[32], n = 0;
    for (const char *p = changes; *p && n < 32; n++) {
        char *end;
        at[n] = (int)strtol(p, &end, 10);
        lv[n] = (int)strtol(end + 1, &end, 16);
        p = *end ? end + 1 : end;
    }
    tap_t t;
    tap_init(&t);
    int levels = rest, k = 0;
    *touches = 0;
    for (int ms = -1000; ms < at[n - 1] + 5000; ms += STEP_MS) {
        while (k < n && at[k] <= ms) {
            levels = lv[k++];
        }
        const int r = tap_step(&t, (int64_t)(ms + 2000) * 1000, levels, MAX_MS, AFTER_MS, touches);
        if (r != TAP_NONE) {
            return r;
        }
    }
    return TAP_NONE;
}

int main(void)
{
    int n;
    printf("tap host tests\n");

    // Two light taps, one zone at level 1: it started a talk.
    CHECK(play(0x00, "0:01 200:00 440:01 620:00", &n) == TAP_DOUBLE && n == 2, "light double tap");
    // Two taps with two zones left at level 1 by the touch before.
    CHECK(play(0x11, "0:15 119:11 140:01 279:11 379:01", &n) == TAP_DOUBLE && n == 2,
          "double tap over zones left at 1");
    // Two firm taps, all the zones (made up, from the pieces of a longer one).
    CHECK(play(0x00, "0:2a 180:00 400:20 420:2a 640:00", &n) == TAP_DOUBLE && n == 2,
          "firm double tap");

    // One tap.
    CHECK(play(0x00, "0:04 99:00", &n) == TAP_OTHER && n == 1, "one tap");
    CHECK(play(0x00, "0:3f 580:00", &n) == TAP_OTHER && n == 1, "one slow tap");
    // Four taps.
    CHECK(play(0x00, "0:15 199:00 459:15 1259:00 1499:15 1739:00 1820:15 1939:00", &n) ==
              TAP_SPOILED,
          "four touches, one too long");
    // Two slow presses, 1.2 s and 0.8 s.
    CHECK(play(0x00, "0:2a 1219:20 1239:00 1579:02 1599:2a 2359:00", &n) == TAP_SPOILED && n == 2,
          "two slow presses");
    // A hand that stays.
    CHECK(play(0x00, "0:2a", &n) == TAP_SPOILED && n == 1, "a hand that stays");
    CHECK(play(0x00, "0:12 40:2a 80:3a 140:3f 1500:3b 1680:3f", &n) == TAP_SPOILED, "a stroke");
    // Taps with a hand already on the head.
    CHECK(play(0x3b, "0:3f 80:3b 239:2b 320:3b", &n) != TAP_DOUBLE, "taps under a hand");
    // Nothing: no touch, no gesture (made up, both).
    CHECK(play(0x00, "0:00", &n) == TAP_NONE, "no touch");
    CHECK(play(0x15, "0:15", &n) == TAP_NONE, "zones that rest at 1");

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
