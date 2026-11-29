// Tests for parts the shared code does not read yet: the compass, setting
// the clock, the power key and the light in lux. Each part gets its own I2C
// device on the shared bus, at 400 kHz, and multi-byte reads in one transfer.
//
//   GET  /test/compass     the BMM150, read through the BMI270's AUX bus
//   GET  /test/compass?off=spk,boost,lcd,cam,chg (or on=...)  turn parts with a
//                          current off or on first, then read
//   GET  /test/compass?diag=1  checks the AUX bus and the BMM150 with Bosch's
//                          driver: read errors per pull-up, trim registers,
//                          normal and advanced self-test, compensated data
//   GET  /test/clock       the BM8563, read twice, 1.1 s apart
//   POST /test/clock?unix=1764432000 (token)  set the BM8563 (UTC)
//   GET  /test/key         presses of the power key since boot
//   GET  /test/lux         the LTR553's two channels and lux
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "bmm150/bmm150.h"
#include "parts.h"
#include "tr_board.h"
#include "tr_ota.h"

static const char *TAG = "parts";
enum { IMU, RTC, PMU, ALS, COUNT };
static const uint8_t addr[COUNT] = {[IMU] = 0x69, [RTC] = 0x51, [PMU] = 0x34, [ALS] = 0x23};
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

// ---- compass: BMM150 on the BMI270's AUX bus (M5Unified's sequence) ----

#define BMI_STATUS    0x03 // bit 2: AUX busy
#define BMI_AUX_DATA  0x04
#define BMI_AUX_DEV   0x4B
#define BMI_AUX_CONF  0x4C
#define BMI_AUX_RD    0x4D
#define BMI_AUX_WR    0x4E
#define BMI_AUX_WDATA 0x4F
#define BMI_IF_CONF   0x6B
#define BMI_PWR_CONF  0x7C
#define BMI_PWR_CTRL  0x7D
#define BMM_ADDR      0x10
#define BMM_CHIP_ID   0x40 // 0x32
#define BMM_DATA_X    0x42

static bool compass_ready;

static void aux_wait(void)
{
    uint8_t s = 0;
    for (int i = 0; i < 10 && rd(IMU, BMI_STATUS, &s, 1) == ESP_OK && (s & 0x04); i++) {
        esp_rom_delay_us(500);
    }
}

static esp_err_t aux_write(uint8_t reg, uint8_t v)
{
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_WDATA, v), TAG, "aux data");
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_WR, reg), TAG, "aux reg");
    aux_wait();
    return ESP_OK;
}

static esp_err_t aux_read(uint8_t reg, uint8_t *v)
{
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_CONF, 0x80), TAG, "aux manual"); // manual, 1 byte
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_RD, reg), TAG, "aux read");
    aux_wait();
    return rd(IMU, BMI_AUX_DATA, v, 1);
}

static esp_err_t compass_init(void)
{
    // The AUX bus pull-ups: AUX_IF_TRIM (0x68) = 0x03, 2 kOhm, as M5Stack's
    // factory demo sets them (Bosch BMI270 API).
    ESP_RETURN_ON_ERROR(wr(IMU, 0x68, 0x03), TAG, "AUX pull-ups");
    // AUX on, power save off, AUX sensor off while we set it up, manual mode.
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_IF_CONF, 0x20), TAG, "IF_CONF");
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_PWR_CONF, 0x00), TAG, "PWR_CONF");
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_PWR_CTRL, 0x0E), TAG, "PWR_CTRL");
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_CONF, 0x80), TAG, "AUX_CONF");
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_DEV, BMM_ADDR << 1), TAG, "AUX_DEV");
    ESP_RETURN_ON_ERROR(aux_write(0x4B, 0x83), TAG, "BMM150 reset"); // soft reset, power on
    vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t id = 0;
    aux_read(BMM_CHIP_ID, &id); // the first read after power-on can miss
    ESP_RETURN_ON_ERROR(aux_read(BMM_CHIP_ID, &id), TAG, "chip ID");
    if (id != 0x32) {
        ESP_LOGW(TAG, "BMM150 chip ID 0x%02X, not 0x32", id);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_RETURN_ON_ERROR(aux_write(0x4C, 0x38), TAG, "BMM150 mode"); // normal mode, 30 Hz
    // Let the BMI270 read the 8 data bytes by itself, into 0x04-0x0B. No FCU
    // write (bit 6): the BMM150 runs in normal mode, so nothing needs to be
    // written before each read. (We tried it with and without: same data.)
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_CONF, 0x0F), TAG, "auto read");
    ESP_RETURN_ON_ERROR(wr(IMU, BMI_AUX_RD, BMM_DATA_X), TAG, "read address");
    ESP_RETURN_ON_ERROR(wr(IMU, 0x44, 0x08), TAG, "AUX 100 Hz"); // AUX_CONF: ODR 100 Hz
    return wr(IMU, BMI_PWR_CTRL, 0x0F); // temperature, accel, gyro and AUX on
}

static esp_err_t compass_diag_get(httpd_req_t *req);

// Parts with a current that could make a field next to the BMM150. off=
// turns them off, on= back on: spk (the amplifier, AW9523 P0_2), boost (port
// A's 5 V: BUS_OUT_EN P0_1 and BOOST_EN P1_7), lcd (panel and backlight), cam
// (camera power, AW9523 P1_0), chg (the AXP2101 charger, 0x18 bit 1).
static char parts_off[48] = "none";

static void switch_parts(const char *list, bool on)
{
    if (strstr(list, "spk")) {
        on ? tr_board_aw9523_on(0x04, 0) : tr_board_aw9523_off(0x04, 0);
    }
    if (strstr(list, "boost")) {
        on ? tr_board_aw9523_on(0x02, 0x80) : tr_board_aw9523_off(0x02, 0x80);
    }
    if (strstr(list, "lcd")) {
        tr_lcd_power(on);
    }
    if (strstr(list, "cam")) {
        on ? tr_board_aw9523_on(0, 0x01) : tr_board_aw9523_off(0, 0x01);
    }
    if (strstr(list, "chg")) {
        uint8_t v;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (rd(PMU, 0x18, &v, 1) == ESP_OK) {
            wr(PMU, 0x18, on ? v | 0x02 : v & ~0x02);
        }
        xSemaphoreGive(lock);
    }
}

static esp_err_t compass_get(httpd_req_t *req)
{
    char q[64], v[48];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        if (strstr(q, "diag")) {
            return compass_diag_get(req);
        }
        if (httpd_query_key_value(q, "off", v, sizeof(v)) == ESP_OK) {
            switch_parts(v, false);
            strlcpy(parts_off, v, sizeof(parts_off));
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        if (httpd_query_key_value(q, "on", v, sizeof(v)) == ESP_OK) {
            switch_parts(v, true);
            strlcpy(parts_off, "none", sizeof(parts_off));
            vTaskDelay(pdMS_TO_TICKS(300));
        }
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (!compass_ready) {
        err = compass_init();
        compass_ready = err == ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(100)); // a few samples at 30 Hz
    }
    // Debug: the BMI270's power bits, and the BMM150's own registers read by
    // hand (manual mode stops the automatic reads for a moment).
    uint8_t pwr = 0, raw[8] = {0}, bmm_pwr = 0, bmm_mode = 0;
    if (err == ESP_OK) {
        rd(IMU, BMI_PWR_CTRL, &pwr, 1);
        for (int i = 0; i < 8; i++) {
            aux_read(BMM_DATA_X + i, &raw[i]);
        }
        aux_read(0x4B, &bmm_pwr);
        aux_read(0x4C, &bmm_mode);
        wr(IMU, BMI_AUX_CONF, 0x0F); // automatic reads again
        wr(IMU, BMI_AUX_RD, BMM_DATA_X);
        if (!(pwr & 0x01)) { // something turned AUX off (tr_board's wake writes 0x0E)
            wr(IMU, BMI_PWR_CTRL, 0x0F);
        }
        vTaskDelay(pdMS_TO_TICKS(70));
    }
    // 10 samples, 40 ms apart. Raw values, no Bosch trim correction: X and Y
    // are 13 bits at about 0.3 uT, Z 15 bits at about 0.15 uT (datasheet).
    float sx = 0, sy = 0, sz = 0;
    int n = 0;
    for (int i = 0; err == ESP_OK && i < 10; i++) {
        uint8_t b[6];
        err = rd(IMU, BMI_AUX_DATA, b, 6);
        if (err == ESP_OK) {
            sx += (int16_t)(b[0] | b[1] << 8) >> 3;
            sy += (int16_t)(b[2] | b[3] << 8) >> 3;
            sz += (int16_t)(b[4] | b[5] << 8) >> 1;
            n++;
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
    xSemaphoreGive(lock);
    if (err != ESP_OK || !n) {
        tr_ota_send_error(req, "500 Internal Server Error", "no compass\n");
        return ESP_OK;
    }
    const float x = sx / n * 0.3f, y = sy / n * 0.3f, z = sz / n * 0.15f;
    float heading = atan2f(y, x) * 180.0f / (float)M_PI;
    if (heading < 0) {
        heading += 360.0f;
    }
    char text[320];
    const int len =
        snprintf(text, sizeof(text),
                 "off: %s\n"
                 "compass: x %+.1f, y %+.1f, z %+.1f uT, field %.1f uT\n"
                 "heading %.0f deg (raw, not calibrated)\n"
                 "debug: BMI270 PWR_CTRL 0x%02X, BMM150 power 0x%02X mode 0x%02X, "
                 "0x42-0x49 %02X %02X %02X %02X %02X %02X %02X %02X\n",
                 parts_off, x, y, z, sqrtf(x * x + y * y + z * z), heading, pwr, bmm_pwr, bmm_mode,
                 raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7]);
    send_text(req, text, len);
    return ESP_OK;
}

// ---- compass diagnosis with Bosch's BMM150 driver (bmm150/, BSD-3-Clause) ----
//
// The driver talks to the BMM150 through these three functions. They use the
// BMI270's AUX bus in manual mode: one register per transfer, or a burst of
// 2, 6 or 8 bytes (the BMI270's burst lengths) so a data read stays one
// snapshot.

static BMM150_INTF_RET_TYPE bmm_read(uint8_t reg, uint8_t *data, uint32_t len, void *ctx)
{
    const uint8_t burst = len == 8 ? 0x0C : len == 6 ? 0x08 : len == 2 ? 0x04 : 0x00;
    const uint32_t step = burst ? len : 1;
    for (uint32_t at = 0; at < len; at += step) {
        if (wr(IMU, BMI_AUX_CONF, 0x80 | burst) != ESP_OK ||
            wr(IMU, BMI_AUX_RD, (uint8_t)(reg + at)) != ESP_OK) {
            return BMM150_E_COM_FAIL;
        }
        aux_wait();
        if (rd(IMU, BMI_AUX_DATA, data + at, step) != ESP_OK) {
            return BMM150_E_COM_FAIL;
        }
    }
    return BMM150_OK;
}

static BMM150_INTF_RET_TYPE bmm_write(uint8_t reg, const uint8_t *data, uint32_t len, void *ctx)
{
    for (uint32_t i = 0; i < len; i++) {
        if (aux_write((uint8_t)(reg + i), data[i]) != ESP_OK) {
            return BMM150_E_COM_FAIL;
        }
    }
    return BMM150_OK;
}

static void bmm_delay(uint32_t us, void *ctx)
{
    if (us < 10000) {
        esp_rom_delay_us(us);
    } else {
        vTaskDelay(pdMS_TO_TICKS(us / 1000));
    }
}

static const char *bmm_result(int8_t r)
{
    switch (r) {
        case BMM150_OK:
            return "pass";
        case BMM150_W_ADV_SELF_TEST_FAIL:
            return "FAIL (the Z difference is outside 180-240 uT)";
        case BMM150_E_COM_FAIL:
            return "communication error";
        default:
            if (r > 0 && r <= 7) {
                static const char *axes[8] = {"",        "Y and Z", "X and Z", "Z",
                                              "X and Y", "Y",       "X",       "X, Y and Z"};
                static char text[48];
                snprintf(text, sizeof(text), "FAIL on %s", axes[r]);
                return text;
            }
            return "error";
    }
}

static esp_err_t compass_diag_get(httpd_req_t *req)
{
    char *text = malloc(1536);
    if (!text) {
        tr_ota_send_error(req, "500 Internal Server Error", "no memory\n");
        return ESP_OK;
    }
    int at = 0;
#define OUT(...) at += snprintf(text + at, 1536 - at, __VA_ARGS__)
    xSemaphoreTake(lock, portMAX_DELAY);
    compass_ready = false; // /test/compass sets the automatic mode up again
    // Manual mode on the AUX bus, AUX sensor off in the BMI270.
    wr(IMU, BMI_IF_CONF, 0x20);
    wr(IMU, BMI_PWR_CONF, 0x00);
    wr(IMU, BMI_PWR_CTRL, 0x0E);
    wr(IMU, BMI_AUX_CONF, 0x80);
    wr(IMU, BMI_AUX_DEV, BMM_ADDR << 1);
    aux_write(0x4B, 0x01); // power bit on, so the chip ID answers
    vTaskDelay(pdMS_TO_TICKS(5));

    // 1. The bus: 200 chip ID reads with each pull-up setting.
    static const char *pulls[4] = {"off", "40k", "10k", "2k"};
    for (int p = 0; p <= 3; p++) { // off first, so it ends on 2k
        wr(IMU, 0x68, (uint8_t)p);
        int bad = 0, fail = 0;
        for (int i = 0; i < 200; i++) {
            uint8_t id = 0;
            if (bmm_read(BMM_CHIP_ID, &id, 1, NULL) != BMM150_OK) {
                fail++;
            } else if (id != 0x32) {
                bad++;
            }
        }
        OUT("AUX pull-up %s: 200 chip ID reads, %d wrong, %d failed\n", pulls[p], bad, fail);
    }
    // Start the AUX bus again after the run with no pull-ups.
    wr(IMU, BMI_AUX_CONF, 0x80);
    wr(IMU, BMI_AUX_DEV, BMM_ADDR << 1);
    vTaskDelay(pdMS_TO_TICKS(5));

    // 2. Bosch's init (power, chip ID, trim registers), and the trim read again.
    struct bmm150_dev bmm = {.intf = BMM150_I2C_INTF,
                             .read = bmm_read,
                             .write = bmm_write,
                             .delay_us = bmm_delay,
                             .intf_ptr = (void *)&addr[IMU]};
    int8_t r = bmm150_init(&bmm);
    OUT("bmm150_init: %s (%d), chip ID 0x%02X\n", bmm_result(r), r, bmm.chip_id);
    uint8_t t1[0x72 - 0x5D], t2[sizeof(t1)];
    const bool same = bmm_read(0x5D, t1, sizeof(t1), NULL) == BMM150_OK &&
                      bmm_read(0x5D, t2, sizeof(t2), NULL) == BMM150_OK &&
                      !memcmp(t1, t2, sizeof(t1));
    OUT("trim registers 0x5D-0x71 read twice: %s. x1 %d y1 %d x2 %d y2 %d z1 %u z2 %d z3 %d z4 %d "
        "xy1 %u xy2 %d xyz1 %u\n",
        same ? "the same" : "DIFFERENT", bmm.trim_data.dig_x1, bmm.trim_data.dig_y1,
        bmm.trim_data.dig_x2, bmm.trim_data.dig_y2, bmm.trim_data.dig_z1, bmm.trim_data.dig_z2,
        bmm.trim_data.dig_z3, bmm.trim_data.dig_z4, bmm.trim_data.dig_xy1, bmm.trim_data.dig_xy2,
        bmm.trim_data.dig_xyz1);

    // 3. Self-tests. Normal: the chip checks each axis' sensor for an open or
    // short circuit. Advanced: a coil makes a known field, + then -, and Z
    // must see 180-240 uT of difference. It ends with a soft reset.
    if (r == BMM150_OK) {
        OUT("normal self-test: %s\n",
            bmm_result(bmm150_perform_self_test(BMM150_SELF_TEST_NORMAL, &bmm)));
        OUT("advanced self-test: %s\n",
            bmm_result(bmm150_perform_self_test(BMM150_SELF_TEST_ADVANCED, &bmm)));
        r = bmm150_init(&bmm); // after the soft reset
    }

    // 4. Five measures in forced mode with the regular preset, compensated
    // with the trim values. -32768 means overflow.
    if (r == BMM150_OK) {
        struct bmm150_settings set = {.preset_mode = BMM150_PRESETMODE_REGULAR};
        bmm150_set_presetmode(&set, &bmm);
        for (int i = 0; i < 5; i++) {
            set.pwr_mode = BMM150_POWERMODE_FORCED;
            bmm150_set_op_mode(&set, &bmm);
            vTaskDelay(pdMS_TO_TICKS(20));
            uint8_t raw[8];
            struct bmm150_mag_data m;
            if (bmm_read(BMM_DATA_X, raw, 8, NULL) == BMM150_OK &&
                bmm150_aux_mag_data(raw, &m, &bmm) == BMM150_OK) {
                OUT("measure %d: x %d, y %d, z %d uT (compensated); raw %02X%02X %02X%02X %02X%02X "
                    "hall %02X%02X\n",
                    i + 1, m.x, m.y, m.z, raw[1], raw[0], raw[3], raw[2], raw[5], raw[4], raw[7],
                    raw[6]);
            } else {
                OUT("measure %d: read failed\n", i + 1);
            }
        }
    }
    xSemaphoreGive(lock);
#undef OUT
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, text, at);
    free(text);
    return ESP_OK;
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

static volatile int short_presses, long_presses;

static void key_task(void *arg)
{
    for (;;) {
        uint8_t s = 0;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (rd(PMU, 0x49, &s, 1) == ESP_OK && (s & 0x0C)) {
            wr(PMU, 0x49, s & 0x0C); // write 1 to clear
        }
        xSemaphoreGive(lock);
        short_presses += (s >> 3) & 1;
        long_presses += (s >> 2) & 1;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

static esp_err_t key_get(httpd_req_t *req)
{
    char text[80];
    const int len =
        snprintf(text, sizeof(text), "power key: %d short, %d long presses since boot\n",
                 short_presses, long_presses);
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
        {.uri = "/test/compass", .method = HTTP_GET, .handler = compass_get},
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
