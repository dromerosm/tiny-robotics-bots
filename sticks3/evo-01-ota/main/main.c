// 01-ota: the StickS3 on the home Wi-Fi, with updates over Wi-Fi and rollback,
// a status screen and a panel.
//
// tr_ota (components/tr_ota) does the Wi-Fi, http://sticks3.local/, POST
// /update with a token, and rollback. Every app for the stick calls
// tr_ota_start() the same way, so it can always take the next update. The
// token is printed on the USB port at boot.
//
// tr_stick (components/tr_stick) is the board (power chip, battery, buttons,
// IMU), screen.c the screen (status on KEY1, bubble level on KEY2), web.c
// the panel at /app.
#include "esp_err.h"
#include "screen.h"
#include "tr_stick.h"
#include "tr_ota.h"
#include "web.h"

void app_main(void)
{
    // Not fatal: without the power chip there is no screen, but updates
    // over Wi-Fi must still work.
    if (stick_start(screen_key) == ESP_OK) {
        screen_start();
    }
    ESP_ERROR_CHECK(tr_ota_add_status(stick_status));
    ESP_ERROR_CHECK(web_start());
    ESP_ERROR_CHECK(tr_ota_start());
}
