// official: see official.h.
#include "official.h"

#include <math.h>

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void official_reset(official_t *o)
{
    o->yaw = 0;
    o->pitch = OFFICIAL_PITCH_MID;
    o->lost = 0;
    o->neutral = true;
}

// The example, line by line:
//   ex = (f_cx - img_cx) / img_cx;  ey = (f_cy - img_cy) / img_cy
//   if fabs(ex) < DEADZONE_NORM: ex = 0   (and the same for ey)
//   x_target = min(max(ex * -135, -135), 135)
//   y_target = min(max(Y_NEUTRAL - Y_NEUTRAL * ey, 0), 90)
//   angle_x = angle_x + SMOOTH * (x_target - angle_x)   (and angle_y)
//   set_servo_angle(X, angle_x, 100); set_servo_angle(Y, angle_y, 100)
// The goal comes from the error alone, not from where the head is. So the
// head rests where 135 degrees times the error is its own angle: a face at
// 30 degrees to the side stays about 0.19 from the center of the frame.
official_move_t official_face(official_t *o, float ex, float ey, float yaw_sign)
{
    if (fabsf(ex) < OFFICIAL_DEAD) {
        ex = 0;
    }
    if (fabsf(ey) < OFFICIAL_DEAD) {
        ey = 0;
    }
    const float x_target =
        clampf(yaw_sign * ex * OFFICIAL_YAW_GAIN, -OFFICIAL_YAW_MAX, OFFICIAL_YAW_MAX);
    const float y_target =
        clampf(OFFICIAL_PITCH_MID - OFFICIAL_PITCH_MID * ey, 0, OFFICIAL_PITCH_MAX);
    o->yaw += OFFICIAL_SMOOTH * (x_target - o->yaw);
    o->pitch += OFFICIAL_SMOOTH * (y_target - o->pitch);
    o->neutral = false;
    o->lost = 0;
    return (official_move_t){
        .move = true, .yaw = o->yaw, .pitch = o->pitch, .ms = OFFICIAL_MOVE_MS};
}

//   lost_frame = lost_frame + 1
//   if lost_frame > 20 and not neutral:
//       set_servo_angle(X, 0, 1000); set_servo_angle(Y, 45, 1000); neutral = True
official_move_t official_no_face(official_t *o)
{
    o->lost++;
    if (o->lost > OFFICIAL_LOST && !o->neutral) {
        o->neutral = true;
        return (official_move_t){
            .move = true, .yaw = 0, .pitch = OFFICIAL_PITCH_MID, .ms = OFFICIAL_HOME_MS};
    }
    return (official_move_t){.move = false};
}

// The idle moves. The firmware's limits: yaw -128 to 128 degrees, pitch 3 to
// 87 (hal_servo.cpp).
#define IDLE_YAW_LIMIT 128.0f
#define IDLE_PITCH_MIN 3.0f
#define IDLE_PITCH_MAX 87.0f
#define IDLE_MIN_US    (4000 * 1000) // between two looks: 4 to 8 s
#define IDLE_MAX_US    (8000 * 1000)

// A small generator (xorshift32). The firmware uses the chip's own random
// numbers; any even spread will do.
static uint32_t next_random(official_idle_t *i)
{
    uint32_t x = i->rng ? i->rng : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    i->rng = x;
    return x;
}

// A whole number from lo to hi, both included.
static int rand_int(official_idle_t *i, int lo, int hi)
{
    return lo + (int)(next_random(i) % (uint32_t)(hi - lo + 1));
}

static float rand_float(official_idle_t *i, float lo, float hi)
{
    return lo + (hi - lo) * (float)(next_random(i) >> 8) / (float)(1u << 24);
}

// The firmware's spring: stiffness k = 10 + (speed / 1000)^2 * 640, critical
// damping, mass 1 (servo.cpp). Such a spring is within 2 % of its goal after
// about 5.8 / sqrt(k) seconds. Our servos take one move with a time, so that
// is the time we send: 1.0 s at speed 200, 0.55 s at speed 400.
static int spring_ms(int speed)
{
    const float s = clampf(speed, 0, 1000) / 1000.0f;
    const float k = 10.0f + s * s * 640.0f;
    return (int)(5800.0f / sqrtf(k));
}

void official_idle_reset(official_idle_t *i, uint32_t seed, int64_t now_us)
{
    i->rng = seed;
    i->next_us = now_us + 1000 * 1000;
}

void official_idle_resume(official_idle_t *i, int64_t now_us)
{
    i->next_us = now_us + 500 * 1000;
}

bool official_idle_step(official_idle_t *i, int64_t now_us, bool busy, float yaw, float pitch,
                        official_move_t *move)
{
    if (now_us < i->next_us) {
        return false;
    }
    if (busy) {
        i->next_us = now_us + 500 * 1000;
        return false;
    }
    const int action = rand_int(i, 0, 100);
    float to_yaw, to_pitch;
    int speed;
    if (action < 50) {
        // Look around: a place in the middle part of the range.
        const float x = rand_float(i, -0.4f, 0.4f);
        const float y = rand_float(i, -0.95f, 0.2f);
        speed = rand_int(i, 150, 300);
        to_yaw = x * IDLE_YAW_LIMIT;
        to_pitch = IDLE_PITCH_MIN + (y + 1.0f) * 0.5f * (IDLE_PITCH_MAX - IDLE_PITCH_MIN);
    } else if (action < 80) {
        // A small move from where the head is.
        const int dy = rand_int(i, -150, 150), dp = rand_int(i, -80, 80);
        speed = rand_int(i, 100, 250);
        to_yaw = clampf(yaw + dy / 10.0f, -80, 80);
        to_pitch = clampf(pitch + dp / 10.0f, 0, 60);
    } else if (action < 90) {
        // A quick glance.
        to_yaw = rand_int(i, -500, 500) / 10.0f;
        to_pitch = rand_int(i, 100, 400) / 10.0f;
        speed = rand_int(i, 250, 400);
    } else {
        // Back to the front.
        to_yaw = 0;
        to_pitch = rand_int(i, 50, 400) / 10.0f;
        speed = rand_int(i, 100, 300);
    }
    *move = (official_move_t){.move = true,
                              .yaw = clampf(to_yaw, -IDLE_YAW_LIMIT, IDLE_YAW_LIMIT),
                              .pitch = clampf(to_pitch, IDLE_PITCH_MIN, IDLE_PITCH_MAX),
                              .ms = spring_ms(speed)};
    i->next_us = now_us + rand_int(i, IDLE_MIN_US / 1000, IDLE_MAX_US / 1000) * 1000LL;
    return true;
}
