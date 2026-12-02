// The panel at http://sticks3.local/app and its JSON at /api/state.
#pragma once
#include "esp_err.h"

// Adds the endpoints to tr_ota's web server. Call before tr_ota_start().
esp_err_t web_start(void);
