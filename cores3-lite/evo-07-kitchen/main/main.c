// 07-kitchen: the CoreS3 Lite as a kitchen magnet.
//
//   Rest     the clock, the running timers and three quick timers
//   Timers   more times, a selector, and the running timers to stop them
//   Alarm    opens by itself when a timer ends
//   Status   the board's state, and brightness, volume and low power
//
// Next to the rest screen, a swipe away, four more cards:
//
//   Weather  AEMET's forecast and warnings, from the kitchen Worker
//   Transit  the next trams and buses at the stops near home, from the Worker
//   Home     the fridge door (open, closed, how many times) and the plugs
//   Photos   pictures from a private bucket, made for this screen
//
// The board sleeps (screen off, the chip in light sleep) after 5 minutes
// with no touch, unless a timer runs. With USB power Wi-Fi stays connected;
// on battery it goes off, and the door is watched with the accelerometer
// alone. A touch, a hand near the screen, the room's light turned on, a
// move, the fridge door or a timer that ends wakes it. All of that is in
// ui.c.
//
// "Teach the door" (app_record.c) records the accelerometer in a guided
// session, to train the door model with tools/door-nn.
//
// Updates over Wi-Fi with tr_ota, as the other evos.
#include "esp_log.h"
#include "net.h"
#include "power.h"
#include "record.h"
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
    ESP_ERROR_CHECK(record_http_start());
    sound_start(); // the timers go on without sound if it fails
    net_start();   // and the cards say so if this one fails
    // With no screen (the emulator) the board still joins Wi-Fi and takes
    // updates.
    if (ui_start() != ESP_OK) {
        ESP_LOGW("kitchen", "no screen: only updates over Wi-Fi");
    }
    status_sntp_start(); // the clock from the network once Wi-Fi is up
}
