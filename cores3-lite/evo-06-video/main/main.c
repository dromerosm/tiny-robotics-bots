// 06-video: the CoreS3 Lite in a spoken talk with GPT-Live (gpt-live-1.2)
// that also sees: the camera goes to the model as live video, over WebRTC.
//
// As small as it can be, to find out whether it all fits on an ESP32-S3:
// updates over Wi-Fi (tr_ota), a touch screen (ui.c; its flows in UX.md),
// and GET/POST /video. The pieces:
//
//   audio.c  the speaker and both microphones in a talk (codec.c: ES7210 and
//            AW88298 on one I2S port), our echo canceller and PCMU (voice.c)
//   video.c  the camera at 256 x 192 (cam.c), H.264 in software (h264cam.c,
//            on minih264), about 12 frames a second
//   live.c   our own WebRTC (webrtc.c, srtp.c, sctp.c): PCMU out, Opus or PCMU
//            in, H.264 video, the oai-events channel, and the offer and answer through
//            our Worker (workers/talk-key, POST /rtc)
#include "audio.h"
#include "crash.h"
#include "crypto_check.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include <stdlib.h>
#include <time.h>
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
    {
        char why[256]; // a panic or a restart we asked for, read once here: a later update restart
                       // clears it
        crash_text(why, sizeof(why));
        if (why[0]) {
            ESP_LOGW(TAG, "%s", why);
        }
    }
    // The crypto units' DMA channel before the camera's and the I2S port's: see crypto_check.h.
    if (!crypto_claim_dma()) {
        ESP_LOGE(TAG, "SHA by DMA is wrong at boot");
    }
    // The camera and the encoder first: the encoder takes its memory in
    // internal RAM while there is most of it (before Wi-Fi). If this new
    // app crashes here, it was never marked valid: the bootloader goes back
    // to the old one.
    esp_err_t err = video_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no camera: %s (%s)", esp_err_to_name(err), video_error());
    }
    live_mark("camera");
    ESP_ERROR_CHECK(tr_ota_start()); // home Wi-Fi, POST /update, rollback
    // The clock on the screen: Cloudflare's time server (the robot talks only to the Mac and
    // Cloudflare), Madrid's time zone.
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("time.cloudflare.com");
    esp_netif_sntp_init(&sntp);
    live_mark("ota");
    // The touch chip and the power chip (charging). Without it the screen's
    // buttons read no touch.
    tr_sensors_init();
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
