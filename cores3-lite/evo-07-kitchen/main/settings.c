// settings: see settings.h.
#include "settings.h"
#include "driver/gpio.h"
#include "esp_pm.h"
#include "nvs.h"

// Brightness 0 is Auto. Low power is on from the first boot: the board stays
// plugged in the kitchen all day, and nothing here needs the full speed.
settings_t settings = {.brightness = 0, .volume = 50, .low_power = true};

esp_err_t settings_load(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("kitchen", NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err; // first boot: the defaults stay
    }
    int32_t v;
    if (nvs_get_i32(h, "bright", &v) == ESP_OK && (v == 0 || (v >= 10 && v <= 100))) {
        settings.brightness = (int)v;
    }
    if (nvs_get_i32(h, "volume", &v) == ESP_OK && v >= 0 && v <= 100) {
        settings.volume = (int)v;
    }
    uint8_t b;
    if (nvs_get_u8(h, "low", &b) == ESP_OK) {
        settings.low_power = b;
    }
    nvs_close(h);
    return ESP_OK;
}

esp_err_t settings_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("kitchen", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_i32(h, "bright", settings.brightness);
    nvs_set_i32(h, "volume", settings.volume);
    nvs_set_u8(h, "low", settings.low_power);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t settings_low_power(bool on)
{
    // A build with no home Wi-Fi is for the emulator, which joins its own
    // network. There the board stays awake: in the native esp-emu 0.50.0 the
    // firmware stopped at its first light sleep and never joined Wi-Fi
    // (2026-12-28).
    const bool light_sleep = on && CONFIG_TR_WIFI_SSID_01[0] != 0;
    // In light sleep the ESP32-S3 turns its pins off (a workaround for a reset
    // on wake). Keep the ones in use as they are, as tr_board's tr_sleep does:
    // GPIO0 (the green LED follows it), the internal I2C and the screen.
    static const gpio_num_t keep[] = {0, 11, 12, 3, 35, 36, 37};
    for (size_t i = 0; i < sizeof(keep) / sizeof(keep[0]); i++) {
        gpio_sleep_sel_dis(keep[i]);
    }
    const esp_pm_config_t cfg = {
        .max_freq_mhz = on ? 80 : 240,
        .min_freq_mhz = on ? 40 : 240,
        .light_sleep_enable = light_sleep,
    };
    return esp_pm_configure(&cfg);
}

esp_err_t settings_apply_power(void)
{
    return settings_low_power(settings.low_power);
}
