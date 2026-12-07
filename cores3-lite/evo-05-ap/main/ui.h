// ui: the lab network on the screen, with touch to change the profile.
#pragma once

#include "esp_err.h"

// Start the screen task. Without a screen (the emulator) it does nothing.
esp_err_t ui_start(void);
