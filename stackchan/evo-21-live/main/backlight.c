// backlight: see backlight.h.
#include "backlight.h"

#define SAMPLE_US 200000 // light.c reads the sensor this often
#define SMOOTH    0.1f   // each sample moves the average a tenth of the way: about 2 s
#define LEVELS    4

// Percent for a dark room, a lit room, daylight and strong light. tr_lcd_brightness() has nine
// steps (DLDO1 from 2.5 to 3.3 V): 1 % is the lowest and 20 % the next one.
static const int percent[LEVELS] = {1, 20, 50, 100};
// The average, in lux, above which the level goes up, and below which it comes back down.
static const float up[LEVELS - 1] = {0.7f, 15.0f, 60.0f};
static const float down[LEVELS - 1] = {0.5f, 11.0f, 45.0f};

static int level = 1; // a lit room
static volatile float average = -1;
static int64_t next_sample;
static volatile int fixed;

int backlight_step(float lux, bool near, int64_t now_us)
{
    if (now_us >= next_sample) {
        next_sample = now_us + SAMPLE_US;
        if (lux >= 0 && !near) {
            average = average < 0 ? lux : average + (lux - average) * SMOOTH;
            if (level < LEVELS - 1 && average > up[level]) {
                level++;
            } else if (level > 0 && average < down[level - 1]) {
                level--;
            }
        }
    }
    return fixed ? fixed : percent[level];
}

void backlight_fix(int p)
{
    fixed = p < 0 ? 0 : p > 100 ? 100 : p;
}

int backlight_fixed(void)
{
    return fixed;
}

float backlight_lux(void)
{
    return average;
}
