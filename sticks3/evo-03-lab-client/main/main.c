// 03-lab-client: the StickS3 as a Wi-Fi client for the CoreS3 Lite's lab
// network (cores3-lite/evo-05-ap). KEY2 (the side button) picks a test: one
// security profile, all of them, or "auto" (the access point as it is). KEY1
// (the blue button) starts it. The screen and GET /lab show the results.
//
// tr_stick is the board, tr_ota the home Wi-Fi and updates, lab.c the tests
// and screen.c the screen.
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
