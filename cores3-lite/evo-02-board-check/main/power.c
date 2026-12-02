// Power control from the page: POST /test/power (token needed), one or more of
//
//   screen=on|off   panel asleep and backlight off (tr_lcd_power)
//   cam=on|off      camera stopped and its power cut (AW9523 P1_0). The light
//                   sensor shares that power, so it stops too
//   audio=on|off    amplifier and microphones on standby (tr_audio_pause)
//   port=on|off     port A's 5 V boost (the unit there stops)
//   mode=low|normal low: CPU 80 MHz max, 40 MHz min, light sleep when idle
//                   (Wi-Fi in modem sleep). normal: 240 MHz, no light sleep
//   sleep=<s>       deep sleep for 5 to 3600 s, then a restart
//   off=1           the AXP2101 turns the board off; the left button turns it
//                   on again (with USB in, it may come back at once)
//
// The AXP2101 has no battery current reading, so the page cannot show what
// each step saves; it shows the battery voltage and state.
#include "power.h"
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "test.h"
#include "tr_board.h"
#include "tr_ota.h"

static const char *TAG = "power";
static power_state_t st = {.screen = true, .cam = true, .audio = true, .port = true, .low = false};

void power_get(power_state_t *out)
{
    *out = st;
}

static esp_err_t set_mode(bool low)
{
    const esp_pm_config_t cfg = {
        .max_freq_mhz = low ? 80 : 240,
        .min_freq_mhz = low ? 40 : 240,
        .light_sleep_enable = low,
    };
    ESP_RETURN_ON_ERROR(esp_pm_configure(&cfg), TAG, "pm");
    st.low = low;
    return ESP_OK;
}

static void later_task(void *arg)
{
    const int seconds = (int)(intptr_t)arg;
    vTaskDelay(pdMS_TO_TICKS(300)); // let the answer go out first
    if (seconds > 0) {
        ESP_LOGI(TAG, "deep sleep for %d s", seconds);
        esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000);
        esp_deep_sleep_start();
    }
    ESP_LOGI(TAG, "power off");
    uint8_t v = 0;
    if (tr_board_reg_read(0x34, 0x10, &v) == ESP_OK) {
        tr_board_reg_write(0x34, 0x10, v | 0x01); // AXP2101 PMU_COMMON_CFG: power off
    }
    vTaskDelete(NULL);
}

// on=1, off=0, absent=-1.
static int onoff(const char *q, const char *key)
{
    char v[8];
    if (httpd_query_key_value(q, key, v, sizeof(v)) != ESP_OK) {
        return -1;
    }
    return !strcmp(v, "on") || !strcmp(v, "low") || !strcmp(v, "1") ? 1 : 0;
}

static esp_err_t power_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[96] = "", v[8];
    httpd_req_get_url_query_str(req, q, sizeof(q));
    esp_err_t err = ESP_OK;
    int x;
    if ((x = onoff(q, "screen")) >= 0 && (err = tr_lcd_power(x)) == ESP_OK) {
        st.screen = x;
    }
    if (err == ESP_OK && (x = onoff(q, "cam")) >= 0) {
        if (x) {
            err = tr_cam_power();
        } else {
            if (tr_cam_started()) {
                tr_cam_stop();
            }
            err = tr_board_aw9523_off(0, 0x01); // P1_0: camera (and light sensor) power
        }
        st.cam = err == ESP_OK ? x : st.cam;
    }
    if (err == ESP_OK && (x = onoff(q, "audio")) >= 0 && (err = test_audio_power(x)) == ESP_OK) {
        st.audio = x;
    }
    if (err == ESP_OK && (x = onoff(q, "port")) >= 0 && (err = tr_port_power(x)) == ESP_OK) {
        st.port = x;
    }
    if (err == ESP_OK && (x = onoff(q, "mode")) >= 0) {
        err = set_mode(x);
    }
    int sleep_s = 0;
    if (err == ESP_OK && httpd_query_key_value(q, "sleep", v, sizeof(v)) == ESP_OK) {
        sleep_s = atoi(v);
        if (sleep_s < 5 || sleep_s > 3600) {
            tr_ota_send_error(req, "400 Bad Request", "sleep=5 to 3600\n");
            return ESP_OK;
        }
    }
    const bool off = onoff(q, "off") == 1;
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", esp_err_to_name(err));
        return ESP_OK;
    }
    httpd_resp_set_type(req, "text/plain");
    if (sleep_s || off) {
        httpd_resp_sendstr(req, sleep_s ? "going to deep sleep\n" : "turning off\n");
        xTaskCreate(later_task, "power", 2560, (void *)(intptr_t)(off ? 0 : sleep_s), 5, NULL);
        return ESP_OK;
    }
    return httpd_resp_sendstr(req, "ok\n");
}

esp_err_t power_start(void)
{
    ESP_RETURN_ON_ERROR(set_mode(false), TAG, "normal mode");
    static const httpd_uri_t uri = {
        .uri = "/test/power", .method = HTTP_POST, .handler = power_post};
    return tr_ota_add_uri(&uri);
}
