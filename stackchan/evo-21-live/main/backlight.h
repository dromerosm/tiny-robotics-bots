// backlight: the screen's light follows the room's light.
//
// The light sensor (light.c) sits behind the front cover and gets little light: about 0.4 lux in
// a dark room and 1 to 4 lux in a lit one. So there are only four levels, far apart, and the
// reading is averaged over a few seconds before it counts. A level changes when the average
// crosses a limit, and the limit to go back is lower: a reading at the edge does not flicker.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BACKLIGHT_START 20 // percent, until the first readings

// Call it every frame, with the sensor's lux (below 0: no reading) and whether something is right
// in front of the sensor (a hand shades it, so that reading does not count). It takes a sample
// every 200 ms. Returns the backlight to show, in percent.
int backlight_step(float lux, bool near, int64_t now_us);
// percent 1 to 100: keep this level. 0: follow the light again.
void backlight_fix(int percent);
// The fixed level, or 0 when it follows the light.
int backlight_fixed(void);
// The average the level comes from, in lux (below 0: no reading yet).
float backlight_lux(void);
