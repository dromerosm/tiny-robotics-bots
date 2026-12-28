// Host tests for cores3-lite/evo-07-kitchen's door.c, with made-up readings
// of a board on a fridge door: gravity along -y (the board upright), the
// hinges along y.
#include <math.h>
#include <stdio.h>
#include "../../cores3-lite/evo-07-kitchen/main/door.h"

static int failures;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define STEP_MS 40   // 25 readings a second
#define BIAS    0.8f // the gyroscope's error, degrees per second

static door_t d;
static int64_t now;
static int opened, closed, left_open;
static unsigned seed = 1;

// A little noise, -0.15 to 0.15.
static float noise(void)
{
    seed = seed * 1103515245u + 12345u;
    return ((float)((seed >> 16) & 0x7FFF) / 32767.0f - 0.5f) * 0.3f;
}

// `seconds` of readings with the door turning at `rate` degrees per second.
// flat: the board lies on a table. knock: a jolt in the first reading.
static void run(float seconds, float rate, bool flat, bool knock)
{
    const int steps = (int)(seconds * 1000 / STEP_MS);
    for (int i = 0; i < steps; i++) {
        now += STEP_MS;
        float gyro[3] = {noise(), noise(), noise()};
        float accel[3] = {0.01f * noise(), 0, 0};
        if (flat) {
            gyro[2] += rate + BIAS; // spinning on the table
            accel[2] = 1.0f;
        } else {
            gyro[1] += -(rate + BIAS); // around the hinges; gravity is along -y
            accel[1] = -1.0f;
            // A swing pushes the board a little, across the door.
            accel[2] = 0.002f * fabsf(rate);
        }
        if (knock && i == 0) {
            accel[2] += 0.6f;
        }
        const door_event_t e = door_update(&d, gyro, accel, now);
        opened += e == DOOR_OPENED;
        closed += e == DOOR_CLOSED;
        left_open += e == DOOR_LEFT_OPEN;
    }
}

static void start(void)
{
    door_init(&d);
    now = 1000;
    opened = closed = left_open = 0;
}

int main(void)
{
    // An hour on a closed door: the gyroscope's error must not open it.
    start();
    run(3600, 0, false, false);
    CHECK(opened == 0 && !d.open && d.upright && fabsf(d.angle) < 1.0f);
    CHECK(fabsf(fabsf(d.bias) - BIAS) < 0.1f);

    // Opened to 80 degrees in a second, held 5 s, shut with a knock.
    start();
    run(5, 0, false, false);
    run(1, 80, false, false);
    CHECK(opened == 1 && d.open && d.count == 1 && d.angle * d.side > 60);
    run(5, 0, false, false);
    CHECK(d.open && closed == 0 && door_open_s(&d, now) >= 5);
    run(1, -80, false, false);
    run(2, 0, false, true);
    CHECK(closed == 1 && !d.open && fabsf(d.angle) < 1.0f);
    CHECK(d.last_open_s >= 6 && d.last_open_s <= 8);
    CHECK(left_open == 0 && d.longest_s == d.last_open_s);

    // The other way round, and twice: it counts each one.
    run(1, -60, false, false);
    run(2, 0, false, false);
    run(1, 60, false, true);
    run(3, 0, false, false);
    run(0.5f, -90, false, false);
    run(1, 0, false, false);
    run(0.5f, 90, false, true);
    run(3, 0, false, false);
    CHECK(opened == 3 && closed == 3 && d.count == 3 && !d.open);

    // Left open: one warning after a minute, and it is still open after ten.
    start();
    run(3, 0, false, false);
    run(1, 70, false, false);
    run(50, 0, false, false);
    CHECK(left_open == 0);
    run(20, 0, false, false);
    CHECK(left_open == 1 && d.open);
    run(600, 0, false, false);
    CHECK(left_open == 1 && d.open && closed == 0 && door_open_s(&d, now) > 600);
    run(1, -70, false, false);
    run(2, 0, false, true);
    CHECK(closed == 1 && d.longest_s > 600);
    door_new_day(&d);
    CHECK(d.count == 0 && d.longest_s == 0);

    // Shut hard: the angle comes back 15 degrees short, but the knock and
    // the rest after it close it.
    start();
    run(3, 0, false, false);
    run(1, 70, false, false);
    run(4, 0, false, false);
    run(1, -55, false, false);
    CHECK(d.open);
    run(3, 0, false, true);
    CHECK(closed == 1 && !d.open);

    // A knock on an open door that stays open (a bottle put back) is not a close.
    start();
    run(3, 0, false, false);
    run(1, 70, false, false);
    run(2, 0, false, true);
    run(5, 0, false, false);
    CHECK(d.open && closed == 0);

    // Forgotten for more than half an hour: a close was missed, start again.
    run(DOOR_GIVE_UP_S, 0, false, false);
    CHECK(!d.open && closed == 1);

    // A slow, even swing of two seconds is a turn, not the gyroscope's error.
    start();
    run(3, 0, false, false);
    run(2, 30, false, false);
    CHECK(opened == 1 && d.open && d.angle * d.side > 50 && fabsf(d.bias) < 1.0f);

    // Flat on a table, spun around: no door.
    start();
    run(3, 0, true, false);
    run(2, 90, true, false);
    run(3, 0, true, false);
    CHECK(opened == 0 && !d.upright && !d.open);

    // Open, then taken off the door and laid flat: it stops watching.
    start();
    run(3, 0, false, false);
    run(1, 70, false, false);
    CHECK(d.open);
    run(5, 0, true, false);
    CHECK(!d.open && !d.upright && left_open == 0);

    // A gap in the readings (the task was held up) adds no turn.
    start();
    run(3, 0, false, false);
    now += 5000;
    run(3, 0, false, false);
    CHECK(opened == 0 && fabsf(d.angle) < 1.0f);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
