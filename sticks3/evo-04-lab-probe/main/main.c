#include "esp_err.h"
#include "esp_log.h"
#include "lab.h"
#include "screen.h"
#include "tr_ota.h"
#include "tr_stick.h"

void app_main(void)
{
    ESP_ERROR_CHECK(lab_start());
    // Not fatal: without the power chip there is no screen, but updates
    // over Wi-Fi must still work.
    if (stick_start(screen_key) == ESP_OK && screen_start() == ESP_OK) {
        lab_on_change(screen_changed);
    }
    ESP_ERROR_CHECK(tr_ota_add_status(stick_status));
    ESP_ERROR_CHECK(tr_ota_start());
}
