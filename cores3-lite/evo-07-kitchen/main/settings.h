// settings: the user's choices, kept in NVS across restarts.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    int brightness; // backlight, 10 to 100 %, or 0 for Auto (from the light sensor)
    int volume;     // speaker, 0 to 100 %
    bool low_power; // CPU 80 MHz and light sleep when idle (on by default)
} settings_t;

extern settings_t settings;

esp_err_t settings_load(void); // after nvs_flash_init (tr_ota_start does it)
esp_err_t settings_save(void);
// Low power as the setting says, now (esp_pm). Also called at boot.
esp_err_t settings_apply_power(void);
// Low power on or off now, whatever the setting says (a nearly empty
// battery turns it on).
esp_err_t settings_low_power(bool on);
