// The status screen: the ST7789P3 (135 x 240), used sideways.
#pragma once
#include <stdbool.h>
#include "esp_err.h"

// Sets up the screen, off. Call after stick_start(), which powers it.
esp_err_t screen_start(void);
// A key press: KEY1 (0) shows the status for 15 s, KEY2 (1) the bubble
// level for 2 min. The same key again turns the screen off. Safe from any
// task.
void screen_key(int key);
// "off", "status" or "level".
const char *screen_mode(void);
