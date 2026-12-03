// look: see look.h.
//
// tr_board's camera (tr_cam_start) runs at 320 x 240, the screen's size, and
// StackChan uses it as it is. For gpt-6-luna more pixels help (to read a
// label, for one), so this file starts the same camera with the same pins
// at 640 x 480, the GC0308's full size, for one frame only. The camera is off
// (esp_camera_deinit) the rest of the time.
#include "look.h"
#include <stdio.h>
#include <stdlib.h>
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "img_converters.h"
#include "tr_board.h"
#include "tr_ota.h"

static const char *TAG = "look";

// The steps of the last picture, in ms, for GET /talk (look_info).
static char info[128];

const char *look_info(void)
{
    return info;
}

// Frames thrown away first, while the exposure and the white balance settle.
#define SETTLE_FRAMES 4
#define JPEG_QUALITY  75

esp_err_t look_capture(uint8_t **jpg, size_t *len, void (*hold)(bool on))
{
    *jpg = NULL;
    *len = 0;
    if (tr_cam_started()) {
        return ESP_ERR_INVALID_STATE; // someone else has the camera
    }
    const int64_t t0 = esp_timer_get_time();
    esp_err_t err = tr_cam_power();
    if (err != ESP_OK) {
        return err;
    }
    // The pins of tr_cam.c (CoreS3 and CoreS3 Lite), at the full size, one
    // frame buffer in PSRAM (600 KB).
    const camera_config_t cfg = {
        .pin_pwdn = -1,
        .pin_reset = -1,
        .pin_xclk = -1, // the camera has its own clock
        .pin_sccb_sda = -1,
        .pin_sccb_scl = -1,
        .sccb_i2c_port = TR_I2C_PORT,
        .pin_d0 = 39,
        .pin_d1 = 40,
        .pin_d2 = 41,
        .pin_d3 = 42,
        .pin_d4 = 15,
        .pin_d5 = 16,
        .pin_d6 = 48,
        .pin_d7 = 47,
        .pin_vsync = 46,
        .pin_href = 38,
        .pin_pclk = 45,
        .xclk_freq_hz = 20000000,
        .pixel_format = PIXFORMAT_RGB565,
        .frame_size = FRAMESIZE_VGA,
        .fb_count = 1,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_LATEST,
    };
    // Frames come only while the audio is paused (see talk.c), and only if
    // the camera also started while it was paused (measured: started with
    // the audio on, no frame came even with the audio paused after). So the
    // audio is off from the start to the frame we keep, not for the JPEG.
    if (hold) {
        hold(true);
    }
    const int64_t ti = esp_timer_get_time();
    err = esp_camera_init(&cfg);
    int at = snprintf(info, sizeof(info), "power %lld, init %lld, frames", (ti - t0) / 1000,
                      (esp_timer_get_time() - ti) / 1000);
    if (err != ESP_OK) {
        if (hold) {
            hold(false);
        }
        ESP_LOGW(TAG, "camera: %s", esp_err_to_name(err));
        return err;
    }
    camera_fb_t *fb = NULL;
    for (int i = 0; i <= SETTLE_FRAMES; i++) {
        if (fb) {
            esp_camera_fb_return(fb);
        }
        const int64_t tf = esp_timer_get_time();
        fb = esp_camera_fb_get();
        if (at > 0 && at < (int)sizeof(info) - 8) {
            at += snprintf(info + at, sizeof(info) - at, " %lld%s",
                           (esp_timer_get_time() - tf) / 1000, fb ? "" : "!");
        }
        if (!fb) {
            break;
        }
    }
    if (hold) {
        hold(false);
    }
    const int64_t t1 = esp_timer_get_time();
    if (at > 0 && at < (int)sizeof(info) - 16) {
        at += snprintf(info + at, sizeof(info) - at, "; audio off %lld", (t1 - ti) / 1000);
    }
    bool ok = false;
    if (fb) {
        const int64_t tj = esp_timer_get_time();
        ok = fmt2jpg(fb->buf, fb->len, fb->width, fb->height, PIXFORMAT_RGB565, JPEG_QUALITY, jpg,
                     len);
        if (at > 0 && at < (int)sizeof(info) - 12) {
            at += snprintf(info + at, sizeof(info) - at, ", JPEG %lld",
                           (esp_timer_get_time() - tj) / 1000);
        }
        ESP_LOGI(TAG, "%dx%d, JPEG %u bytes; camera %lld ms, JPEG %lld ms", fb->width, fb->height,
                 (unsigned)*len, (t1 - t0) / 1000, (esp_timer_get_time() - t1) / 1000);
        esp_camera_fb_return(fb);
    }
    esp_camera_deinit();
    if (!ok) {
        free(*jpg);
        *jpg = NULL;
        *len = 0;
        // No frame came, or the JPEG had no memory.
        return fb ? ESP_ERR_NO_MEM : ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

// GET /look.jpg (token): a picture as look takes it, to check the camera.
// Only while no talk is taking one (the camera is free).
static esp_err_t look_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    uint8_t *jpg = NULL;
    size_t len = 0;
    const esp_err_t err = look_capture(&jpg, &len, NULL);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "503 Service Unavailable", esp_err_to_name(err));
        return ESP_OK;
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t r = httpd_resp_send(req, (const char *)jpg, len);
    free(jpg);
    return r;
}

esp_err_t look_start(void)
{
    static const httpd_uri_t uri = {.uri = "/look.jpg", .method = HTTP_GET, .handler = look_get};
    return tr_ota_add_uri(&uri);
}
