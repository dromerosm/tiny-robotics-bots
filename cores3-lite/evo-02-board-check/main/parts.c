// Tests for parts the shared code does not read yet: setting the clock, the
// power key and the light in lux. Each part gets its own I2C device on the
// shared bus, at 400 kHz, and multi-byte reads in one transfer. (The compass
// test was here; the CoreS3 Lite's magnets saturate it, see README.md. Its
// driver is now components/tr_bmm150.)
//
//   GET  /test/clock       the BM8563, read twice, 1.1 s apart
//   POST /test/clock?unix=1764432000 (token)  set the BM8563 (UTC)
//   GET  /test/key         presses of the power key since boot
//   GET  /test/lux         the LTR553's two channels and lux
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "parts.h"
#include "tr_board.h"
#include "tr_ota.h"

static const char *TAG = "parts";
enum { RTC, PMU, ALS, COUNT };
static const uint8_t addr[COUNT] = {[RTC] = 0x51, [PMU] = 0x34, [ALS] = 0x23};
static i2c_master_dev_handle_t dev[COUNT];
static SemaphoreHandle_t lock; // one test at a time on these chips

static esp_err_t wr(int c, uint8_t reg, uint8_t v)
{
    const uint8_t b[2] = {reg, v};
    return i2c_master_transmit(dev[c], b, 2, 50);
}

static esp_err_t rd(int c, uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(dev[c], &reg, 1, buf, n, 50);
}

static void send_text(httpd_req_t *req, const char *text, int len)
{
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, text, len);
}

// ---- clock: BM8563 ----

static int bcd(uint8_t v)
{
    return (v >> 4) * 10 + (v & 0x0F);
}

static uint8_t to_bcd(int v)
{
    return (uint8_t)((v / 10) << 4 | v % 10);
}

static esp_err_t rtc_read(struct tm *t, bool *lost)
{
    uint8_t b[7];
    ESP_RETURN_ON_ERROR(rd(RTC, 0x02, b, 7), TAG, "RTC");
    *lost = b[0] & 0x80;
    *t = (struct tm){
        .tm_sec = bcd(b[0] & 0x7F),
        .tm_min = bcd(b[1] & 0x7F),
        .tm_hour = bcd(b[2] & 0x3F),
        .tm_mday = bcd(b[3] & 0x3F),
        .tm_wday = b[4] & 0x07,
        .tm_mon = bcd(b[5] & 0x1F) - 1,
        .tm_year = bcd(b[6]) + (b[5] & 0x80 ? 0 : 100),
    };
    return ESP_OK;
}

static esp_err_t clock_get(httpd_req_t *req)
{
    struct tm a, b;
    bool lost_a, lost_b;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = rtc_read(&a, &lost_a);
    xSemaphoreGive(lock);
    vTaskDelay(pdMS_TO_TICKS(1100));
    xSemaphoreTake(lock, portMAX_DELAY);
    if (err == ESP_OK) {
        err = rtc_read(&b, &lost_b);
    }
    xSemaphoreGive(lock);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", "no clock\n");
        return ESP_OK;
    }
    const long ticks = (long)(mktime(&b) - mktime(&a));
    char ta[24], tb[24], text[160];
    strftime(ta, sizeof(ta), "%Y-%m-%d %H:%M:%S", &a);
    strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", &b);
    const int len = snprintf(text, sizeof(text), "clock: %s, then %s (UTC)\n%s, %s\n", ta, tb,
                             ticks >= 1 && ticks <= 2 ? "running" : "not running",
                             lost_b ? "not set: it lost power" : "set");
    send_text(req, text, len);
    return ESP_OK;
}

static esp_err_t clock_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[32], v[16];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
        httpd_query_key_value(q, "unix", v, sizeof(v)) != ESP_OK) {
        tr_ota_send_error(req, "400 Bad Request", "unix=<seconds since 1970, UTC>\n");
        return ESP_OK;
    }
    const time_t now = (time_t)strtoll(v, NULL, 10);
    struct tm t;
    gmtime_r(&now, &t);
    if (t.tm_year < 100 || t.tm_year > 199) {
        tr_ota_send_error(req, "400 Bad Request", "years 2000 to 2099 only\n");
        return ESP_OK;
    }
    // Seconds to year in one write, so the clock cannot roll over half way.
    // Writing the seconds also clears the "lost power" bit (bit 7).
    const uint8_t b[8] = {0x02,
                          to_bcd(t.tm_sec),
                          to_bcd(t.tm_min),
                          to_bcd(t.tm_hour),
                          to_bcd(t.tm_mday),
                          (uint8_t)t.tm_wday,
                          to_bcd(t.tm_mon + 1), // century bit 0: 20xx
                          to_bcd(t.tm_year - 100)};
    xSemaphoreTake(lock, portMAX_DELAY);
    const esp_err_t err = i2c_master_transmit(dev[RTC], b, sizeof(b), 50);
    xSemaphoreGive(lock);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", "clock write failed\n");
        return ESP_OK;
    }
    const struct timeval tv = {.tv_sec = now}; // the system clock too
    settimeofday(&tv, NULL);
    send_text(req, "clock set\n", 10);
    return ESP_OK;
}

// At boot, the system clock from the BM8563, if it is set.
static void clock_to_system(void)
{
    struct tm t;
    bool lost;
    if (rtc_read(&t, &lost) == ESP_OK && !lost) {
        const struct timeval tv = {.tv_sec = mktime(&t)};
        settimeofday(&tv, NULL);
        ESP_LOGI(TAG, "system clock set from the BM8563");
    }
}

// ---- power key: AXP2101 IRQ status 0x49, bit 3 short press, bit 2 long ----

static volatile int short_presses_count, long_presses_count;

static void key_task(void *arg)
{
    for (;;) {
        uint8_t s = 0;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (rd(PMU, 0x49, &s, 1) == ESP_OK && (s & 0x0C)) {
            wr(PMU, 0x49, s & 0x0C); // write 1 to clear
        }
        xSemaphoreGive(lock);
        short_presses_count += (s >> 3) & 1;
        long_presses_count += (s >> 2) & 1;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

void parts_key_presses(int *short_presses, int *long_presses)
{
    *short_presses = short_presses_count;
    *long_presses = long_presses_count;
}

static esp_err_t key_get(httpd_req_t *req)
{
    char text[80];
    const int len =
        snprintf(text, sizeof(text), "power key: %d short, %d long presses since boot\n",
                 short_presses_count, long_presses_count);
    send_text(req, text, len);
    return ESP_OK;
}

// ---- light: LTR553 channels and lux (Lite-On's formula) ----

static esp_err_t lux_get(httpd_req_t *req)
{
    uint8_t ctrl = 0, rate = 0, b[4];
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = rd(ALS, 0x80, &ctrl, 1);
    if (err == ESP_OK) {
        err = rd(ALS, 0x85, &rate, 1);
    }
    if (err == ESP_OK) {
        err = rd(ALS, 0x88, b, 4); // CH1 then CH0, low byte first, in one read
    }
    xSemaphoreGive(lock);
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", "no light sensor\n");
        return ESP_OK;
    }
    static const int gains[8] = {1, 2, 4, 8, 1, 1, 48, 96};
    static const int times_ms[8] = {100, 50, 200, 400, 150, 250, 300, 350};
    const int gain = gains[(ctrl >> 2) & 7], time_ms = times_ms[(rate >> 3) & 7];
    const int ch1 = b[0] | b[1] << 8, ch0 = b[2] | b[3] << 8;
    const float ratio = ch0 + ch1 ? (float)ch1 / (ch0 + ch1) : 0;
    const float k = (float)gain * time_ms / 100.0f;
    float lux = 0;
    if (ratio < 0.45f) {
        lux = (1.7743f * ch0 + 1.1059f * ch1) / k;
    } else if (ratio < 0.64f) {
        lux = (4.2785f * ch0 - 1.9548f * ch1) / k;
    } else if (ratio < 0.85f) {
        lux = (0.5926f * ch0 + 0.1185f * ch1) / k;
    }
    char text[120];
    const int len =
        snprintf(text, sizeof(text), "light: CH0 %d, CH1 %d, gain %dx, %d ms: %.1f lux\n", ch0, ch1,
                 gain, time_ms, lux);
    send_text(req, text, len);
    return ESP_OK;
}

esp_err_t parts_start(void)
{
    lock = xSemaphoreCreateMutex();
    setenv("TZ", "UTC0", 1); // the BM8563 keeps UTC
    tzset();
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(tr_board_i2c(&bus), TAG, "I2C");
    for (int c = 0; c < COUNT; c++) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addr[c],
            .scl_speed_hz = 400000,
        };
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &dev[c]), TAG, "device");
    }
    clock_to_system();
    static const httpd_uri_t uris[] = {
        {.uri = "/test/clock", .method = HTTP_GET, .handler = clock_get},
        {.uri = "/test/clock", .method = HTTP_POST, .handler = clock_post},
        {.uri = "/test/key", .method = HTTP_GET, .handler = key_get},
        {.uri = "/test/lux", .method = HTTP_GET, .handler = lux_get},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_RETURN_ON_ERROR(tr_ota_add_uri(&uris[i]), TAG, "uri");
    }
    xTaskCreate(key_task, "key", 2560, NULL, 2, NULL);
    return ESP_OK;
}
