#pragma once
#include <stdbool.h>
#include "esp_err.h"

// The screen, microphone and speaker tests (test.c).
esp_err_t test_start(void);

// The last touch on the screen: x and y (-1 before the first), touches since
// boot, and how long ago in ms (-1 before the first).
void test_touch(int *x, int *y, int *count, int *age_ms);

// The backlight set from the page, 1 to 100 %.
int test_brightness(void);

// Amplifier and microphones on or on standby. While off, the audio tests
// answer an error.
esp_err_t test_audio_power(bool on);
