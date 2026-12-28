// door: see door.h.
#include "door.h"
#include <math.h>
#include <string.h>

#define STILL_DPS 1.0f  // the rate changes less than this in a second: nothing turns
#define BIAS_MAX  5.0f  // and it is under this: a gyroscope's own error is small
#define JOLT_G    0.20f // the knock of a door that shuts
#define FLAT_Z    0.6f  // more of gravity than this along z: the board lies flat
#define NEAR_DEG  25.0f // a knock this near to closed counts as the door shut

void door_init(door_t *d)
{
    memset(d, 0, sizeof(*d));
}

void door_new_day(door_t *d)
{
    d->count = 0;
    d->longest_s = 0;
}

int door_open_s(const door_t *d, int64_t now_ms)
{
    return d->open ? (int)((now_ms - d->opened_ms) / 1000) : 0;
}

static door_event_t close_door(door_t *d, int64_t now_ms)
{
    d->open = false;
    d->warned = false;
    d->angle = 0;
    d->last_open_s = (int)((now_ms - d->opened_ms) / 1000);
    if (d->last_open_s > d->longest_s) {
        d->longest_s = d->last_open_s;
    }
    return DOOR_CLOSED;
}

door_event_t door_update(door_t *d, const float gyro[3], const float accel[3], int64_t now_ms)
{
    float dt = d->last_ms ? (float)(now_ms - d->last_ms) / 1000.0f : 0;
    d->last_ms = now_ms;
    if (dt < 0 || dt > 0.2f) {
        dt = 0; // a gap in the readings: do not guess the turn
    }

    // A knock: the accelerometer far from where down was.
    if (d->have_gravity) {
        const float x = accel[0] - d->gravity[0], y = accel[1] - d->gravity[1],
                    z = accel[2] - d->gravity[2];
        if (sqrtf(x * x + y * y + z * z) > JOLT_G) {
            d->jolt_ms = now_ms;
            d->jolted = true;
        }
    }
    // Where down is: the accelerometer, followed slowly so a knock or a swing
    // does not move it.
    const float k = d->have_gravity ? 0.05f : 1.0f;
    for (int i = 0; i < 3; i++) {
        d->gravity[i] += k * (accel[i] - d->gravity[i]);
    }
    d->have_gravity = true;
    const float g = sqrtf(d->gravity[0] * d->gravity[0] + d->gravity[1] * d->gravity[1] +
                          d->gravity[2] * d->gravity[2]);

    // Lying flat (on a table, in a hand): there is no door to watch.
    d->upright = g > 0.5f && fabsf(d->gravity[2]) < FLAT_Z * g;
    if (!d->upright) {
        d->open = false;
        d->warned = false;
        d->angle = 0;
        d->win_n = 0;
        return DOOR_NONE;
    }

    // The turn around the line of gravity.
    const float rate =
        (gyro[0] * d->gravity[0] + gyro[1] * d->gravity[1] + gyro[2] * d->gravity[2]) / g;

    // A second of readings that hardly change: nothing turns. What the
    // gyroscope reads then is its own error, and a closed door is at 0.
    if (d->win_n == 0) {
        d->win_min = d->win_max = rate;
        d->win_sum = 0;
        d->win_ms = now_ms;
    }
    d->win_min = fminf(d->win_min, rate);
    d->win_max = fmaxf(d->win_max, rate);
    d->win_sum += rate;
    d->win_n++;
    bool still = false;
    if (now_ms - d->win_ms >= 1000) {
        const float mean = d->win_sum / (float)d->win_n;
        if (d->win_max - d->win_min < STILL_DPS && fabsf(mean) < BIAS_MAX) {
            still = true;
            d->bias = mean;
            d->still_ms = now_ms;
        }
        d->win_n = 0;
    }

    d->angle += (0.5f * (rate + d->last_rate) - d->bias) * dt;
    d->last_rate = rate;

    if (!d->open) {
        if (still) {
            d->angle = 0;
        }
        if (fabsf(d->angle) > DOOR_OPEN_DEG) {
            d->open = true;
            d->side = d->angle > 0 ? 1.0f : -1.0f;
            d->opened_ms = now_ms;
            d->count++;
            d->jolted = false;
            return DOOR_OPENED;
        }
        return DOOR_NONE;
    }

    const float from_closed = d->angle * d->side;
    if (from_closed < DOOR_CLOSE_DEG) {
        return close_door(d, now_ms);
    }
    // The sum of small errors can leave the angle short of 0. A knock near
    // closed and then a second with no turn is the door shut.
    if (still && d->jolted && from_closed < NEAR_DEG && now_ms - d->jolt_ms < 3000) {
        return close_door(d, now_ms);
    }
    if (still) {
        d->jolted = false; // an old knock, with the door still open
    }
    const int open_s = door_open_s(d, now_ms);
    if (open_s >= DOOR_GIVE_UP_S) {
        return close_door(d, now_ms);
    }
    if (!d->warned && open_s >= DOOR_LEFT_OPEN_S) {
        d->warned = true;
        return DOOR_LEFT_OPEN;
    }
    return DOOR_NONE;
}
