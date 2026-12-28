// GET /power: the AXP2101's charger, battery and LED state, read-only, with
// the raw registers. The meanings come from the AXP2101 datasheet V1.4
// (6.13.2: REG 00, 01, 18, 48-4A, 50, 61-64, 69). POST /power?off=1 turns
// the board off, as the Off button on the Status page does.
#include "power.h"
#include <stdio.h>
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tr_board.h"
#include "tr_ota.h"

#define AXP 0x34

static const char *TAG = "power";

static int reg(uint8_t r)
{
    uint8_t v;
    return tr_board_reg_read(AXP, r, &v) == ESP_OK ? v : -1;
}

static esp_err_t power_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    static const uint8_t regs[] = {0x00, 0x01, 0x18, 0x48, 0x49, 0x4A, 0x50, 0x61,
                                   0x62, 0x63, 0x64, 0x69, 0xA4, 0x23, 0x99};
    int v[sizeof(regs)];
    for (size_t i = 0; i < sizeof(regs); i++) {
        v[i] = reg(regs[i]);
    }
    const int s1 = v[0], s2 = v[1], chg = v[2], i48 = v[3], i49 = v[4], i4a = v[5], ts = v[6];
    const int ipre = v[7], icc = v[8], iterm = v[9], cv = v[10], led = v[11], soc = v[12];
    const int uvp = v[13], dldo1 = v[14];
    if (s1 < 0 || s2 < 0) {
        tr_ota_send_error(req, "503 Service Unavailable", "no answer from the AXP2101\n");
        return ESP_OK;
    }
    static const char *const state[8] = {"trickle",
                                         "pre-charge",
                                         "constant current",
                                         "constant voltage",
                                         "charge done",
                                         "not charging",
                                         "?",
                                         "?"};
    static const char *const dir[4] = {"standby", "charging", "discharging", "?"};
    static const char *const cvs[8] = {"5.0 V (!)", "4.0 V", "4.1 V", "4.2 V",
                                       "4.35 V",    "4.4 V", "?",     "?"};
    static const char *const ledmode[4] = {"type A (charger drives it)",
                                           "type B (charger drives it)", "by register", "reserved"};
    static const char *const ledout[4] = {"off", "25% at 1 Hz", "25% at 4 Hz", "on"};
    const int icc_n = icc & 0x1F;
    const int icc_ma = icc_n <= 8 ? 25 * icc_n : 200 + 100 * (icc_n - 8);
    static char text[1400];
    int at = snprintf(
        text, sizeof(text),
        "USB (VBUS): %s\nbattery: %s, %d%%\ncharger: %s, current %s\nthermal regulation: %s, "
        "current limit: %s\n"
        "charging: %s (REG 18 bit 1), gauge: %s\n"
        "charge voltage: %s, current %d mA, pre-charge %d mA, end at %d mA%s\n"
        "TS pin: %s, current source %s\n"
        "LED: %s, enabled: %s, register output: %s\n"
        "power-off on DC-DC under voltage (REG 23 bits 0-4): %s, on over voltage: %s\n"
        "backlight (DLDO1, REG 99): %.1f V\n"
        "faults (IRQ status, 1 = happened):\n"
        "  battery temperature: over in charge %d, under in charge %d, over in work %d, under in "
        "work %d\n"
        "  charger safety timer expired %d, die over temperature %d, battery over voltage %d\n"
        "  battery inserted %d, removed %d, USB inserted %d, removed %d\n"
        "  charge started %d, done %d\n"
        "raw:",
        s1 & 0x20 ? "good" : "not good", s1 & 0x08 ? "present" : "absent", soc, state[s2 & 7],
        dir[(s2 >> 5) & 3], s1 & 0x02 ? "yes" : "no", s1 & 0x01 ? "yes" : "no",
        chg & 0x02 ? "on" : "OFF", chg & 0x08 ? "on" : "off", cvs[cv & 7], icc_ma,
        (ipre & 0x0F) * 25, (iterm & 0x0F) * 25, iterm & 0x10 ? "" : " (end current off)",
        ts & 0x10 ? "plain input (does not stop the charger)"
                  : "battery temperature input (can stop the charger)",
        (const char *[]){"off", "on with the TS ADC", "on while measuring",
                         "always on"}[(ts >> 2) & 3],
        ledmode[(led >> 1) & 3], led & 1 ? "yes" : "no", ledout[(led >> 4) & 3],
        uvp & 0x1F ? "ON (a dip turns the board off)" : "off", uvp & 0x20 ? "on" : "off",
        0.5 + 0.1 * (dldo1 & 0x1F), (i48 >> 3) & 1, (i48 >> 2) & 1, (i48 >> 1) & 1, i48 & 1,
        (i4a >> 1) & 1, (i4a >> 2) & 1, i4a & 1, (i49 >> 5) & 1, (i49 >> 4) & 1, (i49 >> 7) & 1,
        (i49 >> 6) & 1, (i4a >> 3) & 1, (i4a >> 4) & 1);
    for (size_t i = 0; i < sizeof(regs) && at < (int)sizeof(text) - 12; i++) {
        at += snprintf(text + at, sizeof(text) - at, " %02X=%02X", regs[i], v[i] < 0 ? 0 : v[i]);
    }
    at += snprintf(text + at, sizeof(text) - at, "\n");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, text, at);
}

void power_off(void)
{
    ESP_LOGI(TAG, "power off");
    tr_lcd_brightness(0); // no flash while the rails go down
    uint8_t v = 0;
    if (tr_board_reg_read(AXP, 0x10, &v) == ESP_OK) {
        tr_board_reg_write(AXP, 0x10, v | 0x01);
    }
    for (;;) {
        vTaskDelay(portMAX_DELAY); // the power is gone in a moment
    }
}

static void off_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(300)); // let the answer go out first
    power_off();
}

static esp_err_t power_post(httpd_req_t *req)
{
    char q[16], v[4];
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
        httpd_query_key_value(q, "off", v, sizeof(v)) != ESP_OK || v[0] != '1') {
        tr_ota_send_error(req, "400 Bad Request", "off=1\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, "turning off\n");
    xTaskCreate(off_task, "off", 3072, NULL, 5, NULL);
    return ESP_OK;
}

esp_err_t power_start(void)
{
    static const httpd_uri_t get = {.uri = "/power", .method = HTTP_GET, .handler = power_get};
    static const httpd_uri_t post = {.uri = "/power", .method = HTTP_POST, .handler = power_post};
    ESP_RETURN_ON_ERROR(tr_ota_add_uri(&get), TAG, "GET /power");
    return tr_ota_add_uri(&post);
}
