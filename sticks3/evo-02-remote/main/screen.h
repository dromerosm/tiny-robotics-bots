// The screen and its mini apps: the ST7789P3 (135 x 240).
#pragma once
#include <stdbool.h>
#include "esp_err.h"

// Sets up the screen, off. Call after stick_start(), which powers it.
esp_err_t screen_start(void);
// A key press from tr_stick. KEY2 (1) steps through the apps: status (15 s),
// remote, then off. KEY1 (0) opens the status when the
// screen is off and closes it again. Safe from any task.
void screen_key(int key);
// "off", "status" or "remote".
const char *screen_mode(void);
