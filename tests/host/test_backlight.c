// Host tests for stackchan/evo-21-live's backlight levels.
#include <assert.h>
#include <stdio.h>
#include "../../stackchan/evo-21-live/main/backlight.h"

static int64_t now;

// The same reading for some seconds, as the face task gives it: every 66 ms.
static int hold(float lux, bool near, int seconds)
{
    int percent = 0;
    for (int i = 0; i < seconds * 15; i++) {
        now += 66000;
        percent = backlight_step(lux, near, now);
    }
    return percent;
}

int main(void)
{
    // Before any reading, and with no sensor: the start level.
    assert(backlight_step(-1, false, now) == BACKLIGHT_START);
    assert(hold(-1, false, 30) == 20);
    assert(backlight_lux() < 0);

    // A lit room stays at 20 %, a dark one goes down to 1 %, and light brings it back.
    assert(hold(2.0f, false, 10) == 20);
    assert(hold(0.4f, false, 20) == 1);
    assert(hold(2.0f, false, 20) == 20);

    // Between the two limits (0.5 and 0.7 lux) the level stays where it was.
    assert(hold(0.6f, false, 30) == 20);
    assert(hold(0.4f, false, 30) == 1);
    assert(hold(0.6f, false, 30) == 1);
    assert(hold(0.8f, false, 30) == 20);

    // One odd reading does not change the level: the average moves a tenth of the way.
    now += 200000;
    assert(backlight_step(0.0f, false, now) == 20);
    assert(hold(2.0f, false, 10) == 20);

    // A hand in front of the sensor shades it: those readings do not count.
    assert(hold(0.0f, true, 30) == 20);

    // More light: one level at a time, up and down again.
    assert(hold(9.0f, false, 30) == 20); // a lit room at its brightest
    assert(hold(20.0f, false, 30) == 50);
    assert(hold(100.0f, false, 30) == 100);
    assert(hold(50.0f, false, 30) == 100); // above 45: it stays
    assert(hold(20.0f, false, 30) == 50);
    assert(hold(12.0f, false, 30) == 50); // above 11: it stays
    assert(hold(2.0f, false, 30) == 20);

    // A fixed level wins, and 0 follows the light again.
    backlight_fix(60);
    assert(backlight_fixed() == 60);
    assert(hold(0.4f, false, 30) == 60);
    backlight_fix(0);
    assert(hold(0.4f, false, 1) == 1); // it kept following the light meanwhile
    backlight_fix(500);
    assert(backlight_fixed() == 100);
    backlight_fix(-3);
    assert(backlight_fixed() == 0);

    printf("test_backlight: ok\n");
    return 0;
}
