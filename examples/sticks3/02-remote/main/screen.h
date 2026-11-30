// The screen of the remote: the ST7789P3 (135 x 240), used upright.
#pragma once
#include "esp_err.h"

// Sets up the screen, off. Call after stick_start(), which powers it. It
// turns on by itself while remote mode is on.
esp_err_t screen_start(void);
