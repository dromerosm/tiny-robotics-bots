// 03-apps: a small menu on the CoreS3 Lite's screen with three apps.
//
//   Status    the board's state, and brightness, volume and low power
//   Wi-Fi     the networks around
//   Photocall a slideshow of five photos, and a photo booth with the camera
//   Talk      a spoken conversation, as StackChan: gpt-live-1.1, with gpt-6-luna
//             for searches, through our Worker (workers/talk-key)
//
// Updates over Wi-Fi with tr_ota, as the other examples. The photos live in
// their own flash partition and are sent over Wi-Fi (photos.sh), never built
// into the app or kept in git.
#include "esp_log.h"
#include "photos.h"
#include "power.h"
#include "settings.h"
#include "sound.h"
#include "status.h"
#include "sensors.h"
#include "talk.h"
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
    ESP_ERROR_CHECK(photos_start());
    ESP_ERROR_CHECK(power_start());
    // GET /talk and POST /talk (token): the talk's state and tests (talk.c).
    static const httpd_uri_t talk_uris[] = {
        {.uri = "/talk", .method = HTTP_GET, .handler = talk_get},
        {.uri = "/talk", .method = HTTP_POST, .handler = talk_post},
    };
    for (size_t i = 0; i < sizeof(talk_uris) / sizeof(talk_uris[0]); i++) {
        ESP_ERROR_CHECK(tr_ota_add_uri(&talk_uris[i]));
    }
    sound_start(); // the apps go on without sound if it fails
    ESP_ERROR_CHECK(ui_start());
    status_sntp_start(); // the clock from the network once Wi-Fi is up
}
