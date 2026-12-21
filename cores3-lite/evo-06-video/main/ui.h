// ui: the screen (state, numbers, the last words) and three buttons. See ui.c.
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "sdkconfig.h"

// Start the screen and the touch loop. Without a screen it returns an error
// and the board still works over Wi-Fi (GET and POST /video).
esp_err_t ui_start(void);

// GET /screen: what the screen shows, 320 x 240 RGB565 (high byte first).
esp_err_t ui_screen_get(httpd_req_t *req);

#if CONFIG_EVO06_DEBUG
// Test: show the talk screen (page < 0) or an info page (0 to 4).
void ui_show(int page);
// Opens Check (as Settings, Check) or closes it and Settings.
void ui_check(bool on);
#endif
