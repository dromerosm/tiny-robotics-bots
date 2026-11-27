// The status screen: the ST7789P3 (135 x 240), used sideways.
#pragma once
#include <stdbool.h>
#include "esp_err.h"

// Sets up the screen, off. Call after stick_start(), which powers it.
esp_err_t screen_start(void);
// Status on for 15 s, or off if it is on. Safe from any task.
void screen_toggle(void);
bool screen_is_on(void);
