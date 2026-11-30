// 02-remote: the StickS3 as a remote control for StackChan's head.
//
// KEY2 (the side button) steps through the mini apps: status, remote
// control, then off. In the remote, while KEY1 (the blue button) is
// held, the stick's tilt goes to the robot over ESP-NOW: roll turns the head,
// pitch makes it look up and down. Let go of KEY1 and the head stays where it
// is. The remote ends with KEY2, or after 2 min without KEY1.
//
// tr_stick is the board, tr_ota the Wi-Fi and updates (as in 01-ota),
// remote.c the sending and screen.c the mini apps on the screen.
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
    if (stick_start(screen_key) == ESP_OK) {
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
