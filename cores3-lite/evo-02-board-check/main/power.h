#pragma once
#include <stdbool.h>
#include "esp_err.h"

// Power control from the page (power.c).
esp_err_t power_start(void);

typedef struct {
    bool screen, cam, audio, port; // on
    bool low;                      // low power mode
} power_state_t;
void power_get(power_state_t *out);
