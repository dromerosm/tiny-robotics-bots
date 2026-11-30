// The remote. A task reads the tilt from tr_stick every 20 ms, smooths it and,
// in remote mode, sends it to the broadcast address over ESP-NOW: 50 times a
// second while KEY1 is held, 5 times a second (flag clear: hold still) while
// it is up. The screen turns remote mode on and off (KEY2); it also ends by
// itself after 2 min without KEY1.
//
// ESP-NOW goes out on the channel the Wi-Fi is on, so a robot on the same
// home network gets it and keeps its Wi-Fi. Paired (tr_remote), it goes only
// to the robot, encrypted, and the robot confirms each message: the screen
// shows whether it hears the stick. Not paired, it goes to the broadcast
// address.
#include "remote.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tr_ota.h"
#include "tr_remote.h"
#include "tr_stick.h"

static const char *TAG = "remote";

#define TICK_MS      20
#define IDLE_EVERY   10     // ticks between "hold still" messages (5 a second)
#define OFF_AFTER_MS 120000 // remote mode ends after this long without KEY1
#define SMOOTH       0.3f   // low-pass on the accelerometer, per 20 ms
// Which end of the stick is the nose: +1 is board +y (with the screen as
// tr_stick's turn 3), -1 the other end.
#define NOSE 1

#define LINK_US 500000 // the link is up if the robot confirmed a message this recently

static uint8_t dest[6];
static int64_t last_ack = -1;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static remote_state_t state;
static int64_t last_key; // ms, the last time KEY1 was down or the remote turned on

static int16_t cdeg(float deg)
{
    float c = deg * 100.0f;
    if (c > TR_REMOTE_MAX_CDEG) {
        c = TR_REMOTE_MAX_CDEG;
    } else if (c < -TR_REMOTE_MAX_CDEG) {
        c = -TR_REMOTE_MAX_CDEG;
    }
    return (int16_t)lroundf(c);
}

static void remote_task(void *arg)
{
    float ax = 0, ay = 0, az = 1;
    uint16_t seq = 0;
    TickType_t wake = xTaskGetTickCount();
    for (uint32_t tick = 0;; tick++) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(TICK_MS));
        stick_state_t s;
        stick_get(&s);
        const int64_t now = esp_timer_get_time() / 1000;
        bool timed_out = false;
        portENTER_CRITICAL(&lock);
        bool on = state.on;
        const bool live = on && s.imu_ok && s.key_down[0];
        if (live) {
            last_key = now;
        } else if (on && now - last_key > OFF_AFTER_MS) {
            on = state.on = false;
            timed_out = true;
        }
        portEXIT_CRITICAL(&lock);
        if (timed_out) {
            ESP_LOGI(TAG, "remote off: 2 min without KEY1");
        }

        // The accelerometer reads +1 g on the axis that points up. With the
        // nose on board +y, +x is the right side.
        ax += SMOOTH * (NOSE * s.accel[0] - ax);
        ay += SMOOTH * (NOSE * s.accel[1] - ay);
        az += SMOOTH * (s.accel[2] - az);
        const float roll = atan2f(-ax, az) * 180.0f / (float)M_PI;
        const float pitch = atan2f(ay, sqrtf(ax * ax + az * az)) * 180.0f / (float)M_PI;

        uint8_t ch = 0;
        wifi_second_chan_t second;
        esp_wifi_get_channel(&ch, &second);

        bool send = on && (live || tick % IDLE_EVERY == 0);
        esp_err_t err = ESP_OK;
        if (send) {
            const tr_remote_msg_t msg = {
                .magic = TR_REMOTE_MAGIC,
                .version = TR_REMOTE_VERSION,
                .flags = live ? TR_REMOTE_LIVE : 0,
                .seq = seq++,
                .roll_cdeg = cdeg(roll),
                .pitch_cdeg = cdeg(pitch),
            };
            err = esp_now_send(dest, (const uint8_t *)&msg, sizeof msg);
        }

        portENTER_CRITICAL(&lock);
        state.live = live;
        state.roll = roll;
        state.pitch = pitch;
        state.channel = ch;
        state.link = state.paired && last_ack >= 0 && now * 1000 - last_ack < LINK_US;
        if (send) {
            if (err == ESP_OK) {
                state.sent++;
            } else {
                state.failed++;
            }
        }
        portEXIT_CRITICAL(&lock);
    }
}

// In the Wi-Fi task, after each message. Only a message to one address gets
// a confirmation; to the broadcast address it is always "success".
static void on_sent(const esp_now_send_info_t *info, esp_now_send_status_t status)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    if (state.paired) {
        if (status == ESP_NOW_SEND_SUCCESS) {
            state.acked++;
            last_ack = now;
        } else {
            state.missed++;
        }
    }
    portEXIT_CRITICAL(&lock);
}

esp_err_t remote_start(void)
{
    ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "ESP-NOW");
    ESP_RETURN_ON_ERROR(tr_remote_setup(false, dest), TAG, "pairing");
    state.paired = tr_remote_paired();
    ESP_RETURN_ON_ERROR(esp_now_register_send_cb(on_sent), TAG, "send callback");
    xTaskCreate(remote_task, "remote", 3072, NULL, 6, NULL);
    ESP_LOGI(TAG, "ready");
    return ESP_OK;
}

void remote_enable(bool on)
{
    portENTER_CRITICAL(&lock);
    state.on = on;
    last_key = esp_timer_get_time() / 1000;
    portEXIT_CRITICAL(&lock);
    ESP_LOGI(TAG, "remote %s", on ? "on" : "off");
}

void remote_get(remote_state_t *out)
{
    portENTER_CRITICAL(&lock);
    *out = state;
    portEXIT_CRITICAL(&lock);
}

void remote_status(char *text, size_t size)
{
    remote_state_t r;
    remote_get(&r);
    snprintf(text, size,
             "remote: %s, %s, roll %.1f, pitch %.1f, %lu sent, %lu failed, %lu confirmed, %lu not, "
             "channel %d\n",
             r.live ? "live"
             : r.on ? "on"
                    : "off",
             r.paired ? "paired, encrypted" : "not paired", r.roll, r.pitch, (unsigned long)r.sent,
             (unsigned long)r.failed, (unsigned long)r.acked, (unsigned long)r.missed, r.channel);
}

// Only reads, so no token, like GET /.
static esp_err_t remote_get_http(httpd_req_t *req)
{
    remote_state_t r;
    remote_get(&r);
    char json[300];
    int n = snprintf(json, sizeof json,
                     "{\"on\":%s,\"live\":%s,\"roll\":%.1f,\"pitch\":%.1f,\"sent\":%lu,\"failed\":%"
                     "lu,\"channel\":%d,\"paired\":%s,\"acked\":%lu,\"missed\":%lu,\"link\":%s}",
                     r.on ? "true" : "false", r.live ? "true" : "false", r.roll, r.pitch,
                     (unsigned long)r.sent, (unsigned long)r.failed, r.channel,
                     r.paired ? "true" : "false", (unsigned long)r.acked, (unsigned long)r.missed,
                     r.link ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, n);
}

esp_err_t remote_web_start(void)
{
    static const httpd_uri_t uri = {
        .uri = "/api/remote", .method = HTTP_GET, .handler = remote_get_http};
    ESP_RETURN_ON_ERROR(tr_ota_add_status(remote_status), TAG, "status");
    return tr_ota_add_uri(&uri);
}
