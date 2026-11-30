#pragma once
#include "esp_err.h"

// GET /power: the AXP2101 power chip's state, decoded (power.c).
esp_err_t power_start(void);
