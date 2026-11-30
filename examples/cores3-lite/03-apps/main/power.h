#pragma once
#include "esp_err.h"

// GET /power: the AXP2101 power chip's state, decoded. POST /power?off=1
// (token): turn the board off (power.c).
esp_err_t power_start(void);

// Backlight off, then the AXP2101 cuts the power (PMU_COMMON_CFG, REG 10
// bit 0). The power button turns the board on again. Does not return.
void power_off(void);
