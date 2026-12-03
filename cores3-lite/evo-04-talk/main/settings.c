// settings: see settings.h.
#include "settings.h"
#include "esp_pm.h"
#include "nvs.h"
#include "voices.h"

settings_t settings = {.brightness = 0, .volume = 50, .low_power = false}; // brightness 0: Auto

esp_err_t settings_load(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("apps", NVS_READONLY, &h);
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
    // The voice by name, so the list can change order.
    char name[16];
    size_t len = sizeof(name);
    if (nvs_get_str(h, "voice", name, &len) == ESP_OK) {
        settings.voice = voices_find(name);
    }
    nvs_close(h);
    return ESP_OK;
}

esp_err_t settings_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("apps", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_i32(h, "bright", settings.brightness);
    nvs_set_i32(h, "volume", settings.volume);
    nvs_set_u8(h, "low", settings.low_power);
    nvs_set_str(h, "voice", voices[settings.voice].name);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t settings_apply_power(void)
{
    const esp_pm_config_t cfg = {
        .max_freq_mhz = settings.low_power ? 80 : 240,
        .min_freq_mhz = settings.low_power ? 40 : 240,
        .light_sleep_enable = settings.low_power,
    };
    return esp_pm_configure(&cfg);
}
