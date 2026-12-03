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
#include "sensors.h"
#include <math.h>
#include <string.h>

static const char *TAG = "look";

// The steps of the last picture, in ms, for GET /talk (look_info).
static char info[160];

const char *look_info(void)
{
    return info;
}

// In a dark room the GC0308 reaches the driver's longest exposure (480
// lines) and the picture stays dark, whatever the exposure target. So when
// the light sensor reads under DARK_LUX, the auto exposure may go up to
// DARK_EXPOSURE lines (slower frames: the audio is off about 3 s instead of
// 1) with a higher target. Measured on 2026-12-03 in a dim room: mean
// brightness 75 of 255 as it was, 95 with this.
#define DARK_LUX      30
#define DARK_EXPOSURE 1440
#define DARK_AE_LEVEL 2

// For tests (GET /look.jpg?ae=&exp=&settle=): -99 or -1 means automatic.
// ae: esp32-camera's ae_level, -2 to 2 (GC0308 register 0xd3 = 0x48 + 8 *
// level). exp: the longest exposure in lines (the 4th exposure level,
// registers 0xea and 0xeb; 0 leaves the driver's 480).
static int force_ae = -99, force_exp = -1;
// Frames thrown away first, while the exposure and the white balance settle.
static int settle_frames = 4;
#define JPEG_QUALITY 75

// Brightness and contrast in software, on the RGB565 frame (high byte
// first), before the JPEG: the levels are stretched so 0.5 % of the pixels
// are black and 0.5 % white (but by at most 4 times, so noise does not grow
// too much), then a gamma of 0.8 lifts the shadows. The same curve on the
// three colors. About 307,000 pixels through lookup tables.
static void levels(uint8_t *buf, int w, int h)
{
    static uint32_t hist[256];
    memset(hist, 0, sizeof(hist));
    const int n = w * h;
    int count = 0;
    for (int i = 0; i < n; i += 7) { // a sample of the pixels is enough
        const uint16_t p = buf[2 * i] << 8 | buf[2 * i + 1];
        const int r = (p >> 8) & 0xf8, g = (p >> 3) & 0xfc, b = (p << 3) & 0xf8;
        hist[(r * 77 + g * 150 + b * 29) >> 8]++;
        count++;
    }
    const int clip = count / 200; // 0.5 %
    int lo = 0, hi = 255, sum = 0;
    while (lo < 255 && (sum += hist[lo]) <= clip) {
        lo++;
    }
    sum = 0;
    while (hi > 0 && (sum += hist[hi]) <= clip) {
        hi--;
    }
    if (hi - lo < 64) { // at most 4 times: keep a range of 64 or more
        hi = lo + 64 > 255 ? 255 : lo + 64;
        lo = hi - 64;
    }
    uint8_t curve[256];
    for (int v = 0; v < 256; v++) {
        const float x = v <= lo ? 0.0f : v >= hi ? 1.0f : (float)(v - lo) / (hi - lo);
        curve[v] = (uint8_t)lroundf(255.0f * powf(x, 0.8f));
    }
    uint16_t r5[32], g6[64], b5[32];
    for (int v = 0; v < 32; v++) {
        r5[v] = (uint16_t)(curve[v << 3 | v >> 2] >> 3) << 11;
        b5[v] = curve[v << 3 | v >> 2] >> 3;
    }
    for (int v = 0; v < 64; v++) {
        g6[v] = (uint16_t)(curve[v << 2 | v >> 4] >> 2) << 5;
    }
    for (int i = 0; i < n; i++) {
        const uint16_t p = buf[2 * i] << 8 | buf[2 * i + 1];
        const uint16_t q = r5[p >> 11] | g6[(p >> 5) & 0x3f] | b5[p & 0x1f];
        buf[2 * i] = q >> 8;
        buf[2 * i + 1] = q & 0xff;
    }
}

esp_err_t look_capture(uint8_t **jpg, size_t *len, void (*hold)(bool on))
{
    *jpg = NULL;
    *len = 0;
    if (tr_cam_started()) {
        return ESP_ERR_INVALID_STATE; // someone else has the camera
    }
    const int64_t t0 = esp_timer_get_time();
    const float lux = sensors_lux();
    const bool dark = lux >= 0 && lux < DARK_LUX;
    const int ae = force_ae != -99 ? force_ae : dark ? DARK_AE_LEVEL : 0;
    const int max_exposure = force_exp >= 0 ? force_exp : dark ? DARK_EXPOSURE : 0;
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
    int at = snprintf(info, sizeof(info), "%.0f lux%s, power %lld, init %lld, frames", lux,
                      dark ? " (dark)" : "", (ti - t0) / 1000, (esp_timer_get_time() - ti) / 1000);
    if (err != ESP_OK) {
        if (hold) {
            hold(false);
        }
        ESP_LOGW(TAG, "camera: %s", esp_err_to_name(err));
        return err;
    }
    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor && sensor->set_ae_level) {
        sensor->set_ae_level(sensor, ae);
    }
    if (sensor && sensor->set_reg && max_exposure > 0) {
        sensor->set_reg(sensor, 0xfe, 0xff, 0x00);                       // page 0
        sensor->set_reg(sensor, 0xea, 0xff, (max_exposure >> 8) & 0x0f); // level 4, high
        sensor->set_reg(sensor, 0xeb, 0xff, max_exposure & 0xff);        // level 4, low
        sensor->set_reg(sensor, 0xec, 0x30, 0x30);                       // AE may use level 4
    }
    camera_fb_t *fb = NULL;
    for (int i = 0; i <= settle_frames; i++) {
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
        const int64_t tl = esp_timer_get_time();
        levels(fb->buf, fb->width, fb->height);
        if (at > 0 && at < (int)sizeof(info) - 12) {
            at += snprintf(info + at, sizeof(info) - at, ", levels %lld",
                           (esp_timer_get_time() - tl) / 1000);
        }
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
    // ?ae=-2..2: the exposure target for this and the next pictures (tests).
    char q[48], v[6];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "ae", v, sizeof(v)) == ESP_OK) {
        const int a = atoi(v);
        force_ae = v[0] == 'a' ? -99 : a < -2 ? -2 : a > 2 ? 2 : a; // "auto" or -2..2
    }
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "settle", v, sizeof(v)) == ESP_OK) {
        const int f = atoi(v);
        settle_frames = f < 0 ? 0 : f > 40 ? 40 : f;
    }
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "exp", v, sizeof(v)) == ESP_OK) {
        const int e = atoi(v);
        force_exp = v[0] == 'a' ? -1 : e < 0 ? 0 : e > 4000 ? 4000 : e; // "auto" or lines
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
