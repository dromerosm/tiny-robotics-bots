// The screen: the ST7789P3 (240 x 135), sideways.
#pragma once
#include "esp_err.h"

// Sets up the screen. Call after stick_start(), which powers it.
esp_err_t screen_start(void);
// A key press from tr_stick: KEY2 (1) picks the next test, KEY1 (0) starts
// it. With the screen off, a key only wakes it. Safe from any task.
void screen_key(int key);
// Something changed in lab.c: draw again (and wake up).
void screen_changed(void);
