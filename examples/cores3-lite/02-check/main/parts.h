#pragma once
#include "esp_err.h"

// The compass, clock, power key and lux tests (parts.c).
esp_err_t parts_start(void);

// Presses of the power key since boot.
void parts_key_presses(int *short_presses, int *long_presses);
