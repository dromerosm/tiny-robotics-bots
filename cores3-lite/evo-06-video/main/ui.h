// ui: the screen (state, numbers, the last words) and three buttons. See ui.c.
#pragma once

#include "esp_err.h"

// Start the screen and the touch loop. Without a screen it returns an error
// and the board still works over Wi-Fi (GET and POST /video).
esp_err_t ui_start(void);
