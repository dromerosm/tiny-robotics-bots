// 07-kitchen: the CoreS3 Lite as a kitchen magnet.
//
//   Rest     the clock, the running timers and three quick timers
//   Timers   more times, a selector, and the running timers to stop them
//   Alarm    opens by itself when a timer ends
//   Status   the board's state, and brightness, volume and low power
//
// The board sleeps (screen off, the chip in light sleep, Wi-Fi connected)
// after 5 minutes with no touch, unless a timer runs. A touch, a hand near
// the screen, the room's light turned on, a move or a timer that ends wakes
// it. All of that is in ui.c.
//
// Updates over Wi-Fi with tr_ota, as the other evos.
#include "esp_log.h"
#include "power.h"
#include "sensors.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "ui.h"

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_add_status(tr_board_status));
    ESP_ERROR_CHECK(tr_ota_start()); // also sets up NVS
    settings_load();
    settings_apply_power();
    tr_sensors_init();
    status_init();
    sensors_start();
    ESP_ERROR_CHECK(power_start());
    sound_start(); // the timers go on without sound if it fails
    // With no screen (the emulator) the board still joins Wi-Fi and takes
    // updates.
    if (ui_start() != ESP_OK) {
        ESP_LOGW("kitchen", "no screen: only updates over Wi-Fi");
    }
    status_sntp_start(); // the clock from the network once Wi-Fi is up
}
