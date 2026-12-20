// 06-video: the CoreS3 Lite in a spoken talk with GPT-Live (gpt-live-1.2)
// that also sees: the camera goes to the model as live video, over WebRTC.
//
// As small as it can be, to find out whether it all fits on an ESP32-S3:
// updates over Wi-Fi (tr_ota), a screen with the numbers and three buttons
// (ui.c), and GET/POST /video. The pieces:
//
//   audio.c  the speaker, both microphones and the echo canceller (04-talk)
//   video.c  the camera through esp_video, H.264 in software (esp_h264)
//   live.c    WebRTC with esp_peer, Opus both ways, the oai-events channel,
//            and the offer and answer through our Worker (workers/talk-key)
#include "audio.h"
#include "esp_log.h"
#include "live.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "ui.h"
#include "video.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_add_status(tr_board_status));
    live_mark("start");
    ESP_ERROR_CHECK(tr_ota_start()); // home Wi-Fi, POST /update, rollback
    live_mark("ota");
    // The touch chip and the power chip (charging). Without it the screen's
    // buttons read no touch.
    tr_sensors_init();
    // The camera before the audio, as xiaozhi-esp32 does on this board.
    esp_err_t err = video_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no camera: %s (%s)", esp_err_to_name(err), video_error());
    }
    live_mark("camera");
    err = audio_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no audio: %s", esp_err_to_name(err));
    }
    live_mark("audio");
    ESP_ERROR_CHECK(live_init());
    live_mark("live");
    static const httpd_uri_t uris[] = {
        {.uri = "/video", .method = HTTP_GET, .handler = live_get},
        {.uri = "/video", .method = HTTP_POST, .handler = live_post},
#if CONFIG_EVO06_DEBUG
        {.uri = "/video/frame", .method = HTTP_GET, .handler = video_frame_get},
        {.uri = "/video/mic", .method = HTTP_GET, .handler = live_mic_get},
        {.uri = "/screen", .method = HTTP_GET, .handler = ui_screen_get},
#endif
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_ERROR_CHECK(tr_ota_add_uri(&uris[i]));
    }
    if (ui_start() != ESP_OK) {
        ESP_LOGW(TAG, "no screen");
    }
    live_mark("ui");
    // Low power after 1 minute with no touch and no talk, also on USB power
    // (this robot lives on its cable): the screen, the speaker and
    // microphones, the camera and light sensor, the motion sensor off, and
    // the CPU at 80 MHz with light sleep between ticks. Wi-Fi stays on, so
    // updates and POST /video still work. A touch on the screen wakes it.
    tr_sleep_on_usb(true);
    tr_sleep_set_after(60);
    if (tr_sleep_start() != ESP_OK) {
        ESP_LOGW(TAG, "no low power mode");
    }
    live_mark("sleep");
}
