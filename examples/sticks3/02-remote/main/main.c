// 02-remote: the StickS3 as a remote control for StackChan's head.
//
// KEY2 (the side button) turns remote mode on. While KEY1 (the blue button)
// is held, the stick's tilt goes to the robot over ESP-NOW: roll turns the
// head, pitch makes it look up and down. Let go of KEY1 and the head stays
// where it is. KEY2 again, or 2 min without KEY1, ends remote mode.
//
// tr_stick is the board, tr_ota the Wi-Fi and updates (as in 01-ota),
// remote.c the sending and screen.c what the screen shows.
#include "esp_err.h"
#include "esp_log.h"
#include "remote.h"
#include "screen.h"
#include "tr_ota.h"
#include "tr_stick.h"

void app_main(void)
{
    // Not fatal: without the power chip there is no screen, but updates
    // over Wi-Fi must still work.
    if (stick_start(remote_key) == ESP_OK) {
        screen_start();
    }
    ESP_ERROR_CHECK(tr_ota_add_status(stick_status));
    ESP_ERROR_CHECK(remote_web_start());
    ESP_ERROR_CHECK(tr_ota_start());
    // Without ESP-NOW the stick still takes updates.
    esp_err_t err = remote_start();
    if (err != ESP_OK) {
        ESP_LOGE("main", "no remote: %s", esp_err_to_name(err));
    }
}
