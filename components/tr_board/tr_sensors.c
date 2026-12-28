// tr_sensors: StackChan's sensors on the internal I2C bus, read as text for a
// status page. See include/tr_board.h.
//
// Registers and setup follow M5Stack's code (MIT): StackChan-BSP for the head
// touch (Si12T), M5Unified for the power chip (AXP2101), clock (BM8563) and
// motion (BMI270), M5GFX for the screen touch (FT6336).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bmi270_config.h"
#include "driver/temperature_sensor.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "tr_board.h"
#include "tr_board_priv.h"

static const char *TAG = "tr_sensors";

#define TIMEOUT_MS 50

enum { HEAD_TOUCH, SCREEN_TOUCH, MOTION, CLOCK, POWER, LIGHT, COUNT };
static const struct {
    uint8_t addr;
    uint32_t hz;
} chip[COUNT] = {
    [HEAD_TOUCH] = {0x68, 100000}, [SCREEN_TOUCH] = {0x38, 100000}, [MOTION] = {0x69, 400000},
    [CLOCK] = {0x51, 400000},      [POWER] = {0x34, 400000},        [LIGHT] = {0x23, 400000},
};
static i2c_master_dev_handle_t dev[COUNT];
static bool motion_ready;
static bool motion_off, light_off; // asleep: suspended, or no power
static temperature_sensor_handle_t chip_temp;
static SemaphoreHandle_t lock;

static esp_err_t wr(int c, uint8_t reg, uint8_t v)
{
    const uint8_t d[2] = {reg, v};
    return i2c_master_transmit(dev[c], d, 2, TIMEOUT_MS);
}

static esp_err_t rd(int c, uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(dev[c], &reg, 1, buf, n, TIMEOUT_MS);
}

// Head touch (Si12T): the BSP's setup, low type, sensitivity level 3.
static esp_err_t head_touch_init(void)
{
    static const uint8_t zero_regs[] = {0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F}; // channels on
    for (size_t i = 0; i < sizeof(zero_regs); i++) {
        ESP_RETURN_ON_ERROR(wr(HEAD_TOUCH, zero_regs[i], 0x00), TAG, "Si12T");
    }
    ESP_RETURN_ON_ERROR(wr(HEAD_TOUCH, 0x09, 0x0F), TAG, "Si12T"); // reset, then run
    ESP_RETURN_ON_ERROR(wr(HEAD_TOUCH, 0x09, 0x07), TAG, "Si12T");
    ESP_RETURN_ON_ERROR(wr(HEAD_TOUCH, 0x08, 0x22), TAG, "Si12T"); // auto mode, 10 s recal
    for (uint8_t reg = 0x02; reg <= 0x06; reg++) {
        ESP_RETURN_ON_ERROR(wr(HEAD_TOUCH, reg, 0x33), TAG, "Si12T"); // sensitivity
    }
    return ESP_OK;
}

// Motion (BMI270): soft reset, load Bosch's 8 KB setup file, then accel,
// gyro and temperature on.
static esp_err_t motion_init(void)
{
    uint8_t id = 0;
    ESP_RETURN_ON_ERROR(rd(MOTION, 0x00, &id, 1), TAG, "BMI270 id");
    ESP_RETURN_ON_FALSE(id == 0x24, ESP_ERR_NOT_FOUND, TAG, "BMI270 id 0x%02X", id);
    // Busy waits, not vTaskDelay: at 100 Hz, pdMS_TO_TICKS(1..9) is 0 ticks.
    wr(MOTION, 0x7E, 0xB6); // soft reset; the chip may not ACK this
    esp_rom_delay_us(2000); // Bosch: 2 ms after a soft reset
    ESP_RETURN_ON_ERROR(wr(MOTION, 0x7C, 0x00), TAG, "power save off");
    esp_rom_delay_us(1000); // Bosch: 450 us after power save off
    ESP_RETURN_ON_ERROR(wr(MOTION, 0x59, 0x00), TAG, "init start");
    uint8_t buf[1 + 64];
    for (size_t i = 0; i < sizeof(bmi270_config); i += 64) {
        const uint8_t addr[3] = {0x5B, (uint8_t)((i / 2) & 0x0F), (uint8_t)((i / 2) >> 4)};
        ESP_RETURN_ON_ERROR(i2c_master_transmit(dev[MOTION], addr, 3, TIMEOUT_MS), TAG, "addr");
        buf[0] = 0x5E;
        memcpy(buf + 1, bmi270_config + i, 64);
        ESP_RETURN_ON_ERROR(i2c_master_transmit(dev[MOTION], buf, sizeof(buf), TIMEOUT_MS), TAG,
                            "config");
    }
    ESP_RETURN_ON_ERROR(wr(MOTION, 0x59, 0x01), TAG, "init end");
    uint8_t status = 0;
    for (int i = 0; i < 20 && !(status & 0x01); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        rd(MOTION, 0x21, &status, 1);
    }
    ESP_RETURN_ON_FALSE(status & 0x01, ESP_ERR_INVALID_STATE, TAG, "BMI270 status 0x%02X", status);
    return wr(MOTION, 0x7D, 0x0E); // temperature, accel and gyro on
}

// Light (LTR553): brightness on (ALS_CONTR 0x80 bit 0) and proximity on
// (PS_CONTR 0x81 bit 1), as M5CoreS3's LTR5XX driver does. Again after its
// power comes back.
static void light_init(void)
{
    if (dev[LIGHT] && (wr(LIGHT, 0x80, 0x01) != ESP_OK || wr(LIGHT, 0x81, 0x02) != ESP_OK)) {
        ESP_LOGW(TAG, "light sensor setup failed");
    }
}

esp_err_t tr_sensors_init(void)
{
    if (lock) {
        return ESP_OK;
    }
    lock = xSemaphoreCreateMutex();
    // The light sensor shares the camera's cable and power: without this it
    // does not answer at 0x23.
    if (tr_cam_power() == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(tr_board_i2c(&bus), TAG, "I2C");
    for (int c = 0; c < COUNT; c++) {
        if (i2c_master_probe(bus, chip[c].addr, TIMEOUT_MS) != ESP_OK) {
            ESP_LOGW(TAG, "no answer at 0x%02X", chip[c].addr);
            // On a cold start the screen touch is still in reset until
            // tr_lcd_init, so add it anyway: reads work once it is out.
            if (c != SCREEN_TOUCH) {
                continue;
            }
        }
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = chip[c].addr,
            .scl_speed_hz = chip[c].hz,
        };
        if (i2c_master_bus_add_device(bus, &cfg, &dev[c]) != ESP_OK) {
            dev[c] = NULL;
        }
    }
    if (dev[HEAD_TOUCH] && head_touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "head touch setup failed");
    }
    if (dev[POWER]) {
        wr(POWER, 0x30, 0x3F); // all ADC channels on, as M5Unified does
        // Charging, as M5Unified sets it on the CoreS3: the charge voltage
        // first (0x64 = 3: 4.2 V; some chips read a reserved 0), then the TS
        // pin as a plain input (0x50 bit 4). Left as a battery thermistor
        // input, it sees the 5 V bus as a cold battery and never charges.
        // No power-off when a DC-DC rail dips below 85 % (REG 23 bits 0-4, on
        // after power-up), as M5Unified sets the CoreS3. With them on, the
        // speaker's current peaks on a small battery turned the whole board
        // off. The over-voltage power-off (bit 5) stays on.
        uint8_t uvp;
        if (rd(POWER, 0x23, &uvp, 1) == ESP_OK && (uvp & 0x1F)) {
            wr(POWER, 0x23, uvp & ~0x1F);
        }
        uint8_t ts;
        if (wr(POWER, 0x64, 0x03) == ESP_OK && rd(POWER, 0x50, &ts, 1) == ESP_OK && !(ts & 0x10)) {
            wr(POWER, 0x50, ts | 0x10);
        }
    }
    light_init();
    motion_ready = dev[MOTION] && motion_init() == ESP_OK;
    if (dev[MOTION] && !motion_ready) {
        ESP_LOGW(TAG, "motion sensor setup failed");
    }
    return ESP_OK;
}

static int add(char *text, size_t size, int at, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static int add(char *text, size_t size, int at, const char *fmt, ...)
{
    if (at >= (int)size) {
        return at;
    }
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(text + at, size - at, fmt, args);
    va_end(args);
    return n < 0 ? at : at + n;
}

static int bcd(uint8_t v)
{
    return (v >> 4) * 10 + (v & 0x0F);
}

static int read14(int c, uint8_t reg)
{
    uint8_t b[2];
    return rd(c, reg, b, 2) == ESP_OK ? ((b[0] & 0x3F) << 8 | b[1]) : -1;
}

// Power chip (AXP2101): status 0x00-0x01, fuel gauge 0xA4, ADCs 0x34-0x3A.
// Call with the lock held.
static esp_err_t power_read(tr_power_t *p)
{
    static const char *dir[4] = {"standby", "charging", "discharging", "?"};
    uint8_t st[2], pct;
    if (!dev[POWER] || rd(POWER, 0x00, st, 2) != ESP_OK || rd(POWER, 0xA4, &pct, 1) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    const int vbus = read14(POWER, 0x38);
    *p = (tr_power_t){
        .battery = st[0] & 0x08,
        .percent = pct,
        .millivolts = read14(POWER, 0x34),
        .usb = st[0] & 0x20,
        .usb_mv = st[0] & 0x20 && vbus >= 0 && vbus < 0x3FFF - 32 ? vbus : 0,
        .system_mv = read14(POWER, 0x3A),
        .state = dir[st[1] >> 5 & 3],
    };
    return ESP_OK;
}

esp_err_t tr_light_read(int *light, int *proximity)
{
    if (!lock || !dev[LIGHT]) {
        return ESP_ERR_NOT_FOUND;
    }
    if (light_off) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t b[6];
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = rd(LIGHT, 0x88, b, 4);
    if (err == ESP_OK) {
        err = rd(LIGHT, 0x8D, b + 4, 2);
    }
    xSemaphoreGive(lock);
    if (err == ESP_OK) {
        // The same numbers as tr_sensors_status(): the mean of the two
        // channels (visible + IR, IR), and the 11-bit proximity.
        *light = ((b[0] | b[1] << 8) + (b[2] | b[3] << 8)) / 2;
        *proximity = b[4] | (b[5] & 0x07) << 8;
    }
    return err;
}

esp_err_t tr_power_read(tr_power_t *p)
{
    if (!lock) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const esp_err_t err = power_read(p);
    xSemaphoreGive(lock);
    return err;
}

void tr_sensors_status(char *text, size_t size)
{
    int at = 0;
    text[0] = 0;
    if (!lock) {
        add(text, size, 0, "sensors: not started\n");
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);

    uint8_t b[16];
    // Head touch: three zones, two bits each, 0 = none to 3 = strong. Which
    // zone is front or back is not documented.
    if (dev[HEAD_TOUCH] && rd(HEAD_TOUCH, 0x10, b, 1) == ESP_OK) {
        at = add(text, size, at, "head touch: zone 1 %d, zone 2 %d, zone 3 %d (0..3)\n", b[0] & 3,
                 b[0] >> 2 & 3, b[0] >> 4 & 3);
    } else {
        at = add(text, size, at, "head touch: no answer\n");
    }

    // Screen touch: number of points, then the first point.
    if (dev[SCREEN_TOUCH] && rd(SCREEN_TOUCH, 0x02, b, 5) == ESP_OK) {
        const int points = b[0] & 0x0F;
        if (points > 0 && points <= 2) {
            at = add(text, size, at, "screen touch: %d point(s), first at x %d, y %d\n", points,
                     (b[1] & 0x0F) << 8 | b[2], (b[3] & 0x0F) << 8 | b[4]);
        } else {
            at = add(text, size, at, "screen touch: none\n");
        }
    } else {
        at = add(text, size, at, "screen touch: no answer\n");
    }

    // Motion: accel +-8 g and gyro +-2000 deg/s (the chip's defaults), little-endian.
    if (motion_off) {
        at = add(text, size, at, "accel: off while the robot sleeps\n");
        at = add(text, size, at, "gyro: off while the robot sleeps\n");
        at = add(text, size, at, "motion chip: off while the robot sleeps\n");
    } else if (motion_ready && rd(MOTION, 0x0C, b, 12) == ESP_OK) {
        int16_t v[6];
        for (int i = 0; i < 6; i++) {
            v[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8);
        }
        at = add(text, size, at, "accel: x %+.2f, y %+.2f, z %+.2f g\n", v[0] * 8.0f / 32768,
                 v[1] * 8.0f / 32768, v[2] * 8.0f / 32768);
        at = add(text, size, at, "gyro: x %+.1f, y %+.1f, z %+.1f deg/s\n", v[3] * 2000.0f / 32768,
                 v[4] * 2000.0f / 32768, v[5] * 2000.0f / 32768);
        if (rd(MOTION, 0x22, b, 2) == ESP_OK) {
            at = add(text, size, at, "motion chip: %.1f C\n",
                     23.0f + (int16_t)(b[0] | b[1] << 8) / 512.0f);
        }
    } else {
        at = add(text, size, at, "motion: not ready\n");
    }

    // Clock (BM8563): seconds to year from register 0x02, in BCD.
    if (dev[CLOCK] && rd(CLOCK, 0x02, b, 7) == ESP_OK) {
        at = add(text, size, at, "clock: %04d-%02d-%02d %02d:%02d:%02d%s\n",
                 bcd(b[6]) + (b[5] & 0x80 ? 1900 : 2000), bcd(b[5] & 0x1F), bcd(b[3] & 0x3F),
                 bcd(b[2] & 0x3F), bcd(b[1] & 0x7F), bcd(b[0] & 0x7F),
                 b[0] & 0x80 ? " (not set: it lost power)" : "");
    } else {
        at = add(text, size, at, "clock: no answer\n");
    }

    // Power chip (AXP2101).
    tr_power_t p;
    if (power_read(&p) == ESP_OK) {
        at = add(text, size, at, "power chip: battery %s, %d%%, %.2f V, %s\n",
                 p.battery ? "present" : "not found", p.percent, p.millivolts / 1000.0f, p.state);
        at = add(text, size, at, "power chip: USB %s", p.usb ? "in" : "out");
        if (p.usb_mv) {
            at = add(text, size, at, ", %.2f V", p.usb_mv / 1000.0f);
        }
        at = add(text, size, at, ", system %.2f V\n", p.system_mv / 1000.0f);
    } else {
        at = add(text, size, at, "power chip: no answer\n");
    }

    // Light: two channels (visible + IR, IR) from 0x88, proximity (11 bits) from 0x8D.
    if (light_off) {
        at = add(text, size, at, "light: off while the robot sleeps\n");
    } else if (dev[LIGHT] && rd(LIGHT, 0x88, b, 4) == ESP_OK &&
               rd(LIGHT, 0x8D, b + 4, 2) == ESP_OK) {
        const int ch1 = b[0] | b[1] << 8, ch0 = b[2] | b[3] << 8;
        at = add(text, size, at, "light: %d (raw), proximity %d (0..2047)\n", (ch0 + ch1) / 2,
                 b[4] | (b[5] & 0x07) << 8);
    } else {
        at = add(text, size, at, "light: no answer at 0x23\n");
    }

    // The distance sensor on port A: a line only when one is plugged in.
    int mm;
    if (tr_tof_read(&mm) == ESP_OK) {
        if (mm >= 0) {
            at = add(text, size, at, "distance: %d mm\n", mm);
        } else if (mm == TR_TOF_TOO_CLOSE) {
            at = add(text, size, at, "distance: too close (under 40 mm)\n");
        } else {
            at = add(text, size, at, "distance: nothing in range\n");
        }
        at = add(text, size, at, "distance zone: %d x %d of 16 x 16\n", tr_tof_zone(),
                 tr_tof_zone());
    }

    // Started on the first read, not at boot: esp-emu does not model it and
    // stops there, which would stop the example too.
    if (!chip_temp) {
        const temperature_sensor_config_t tcfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&tcfg, &chip_temp) == ESP_OK) {
            temperature_sensor_enable(chip_temp);
        }
    }
    float t;
    if (chip_temp && temperature_sensor_get_celsius(chip_temp, &t) == ESP_OK) {
        add(text, size, at, "ESP32-S3: %.1f C\n", t);
    }
    xSemaphoreGive(lock);
}

// The FT6336 in hibernate (0xA5 = 3) uses about 55 uA, not 4 mA, and does not
// answer on I2C. Only a reset wakes it (AW9523 P0_0), and it needs about
// 300 ms after it before it answers.
static volatile bool touch_off;
static volatile int64_t touch_ready_at;
static bool polling;

void tr_touch_sleep(bool asleep)
{
    if (!lock || !dev[SCREEN_TOUCH] || asleep == touch_off) {
        return;
    }
    if (asleep) {
        touch_off = true;
        xSemaphoreTake(lock, portMAX_DELAY);
        wr(SCREEN_TOUCH, 0xA5, 0x03);
        xSemaphoreGive(lock);
        return;
    }
    tr_board_aw9523_off(0x01, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    tr_board_aw9523_on(0x01, 0);
    polling = false; // the reset lost the polling mode: set it again
    touch_ready_at = esp_timer_get_time() + 300000;
    touch_off = false;
}

bool tr_touch_read(int *x, int *y)
{
    if (!lock || !dev[SCREEN_TOUCH]) {
        tr_sleep_touch(0, false);
        return false;
    }
    if (touch_off || esp_timer_get_time() < touch_ready_at) {
        tr_sleep_touch(0, false); // hibernating, or still starting after its reset
        return false;
    }
    uint8_t b[5];
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool ok = rd(SCREEN_TOUCH, 0x02, b, 5) == ESP_OK;
    if (ok && !polling) {
        polling = wr(SCREEN_TOUCH, 0xA4, 0x00) == ESP_OK; // polling mode, as M5GFX sets it
    }
    xSemaphoreGive(lock);
    const bool down = ok && (b[0] & 0x0F) >= 1 && (b[0] & 0x0F) <= 2;
    if (!tr_sleep_touch(0, down)) {
        return false; // no touch, or the one that woke the robot
    }
    *x = (b[1] & 0x0F) << 8 | b[2];
    *y = (b[3] & 0x0F) << 8 | b[4];
    return true;
}

// A zone that got stronger than at the last read. A zone can stay at a level
// with no hand on it (ours stayed at 3 for minutes), so only a rise counts.
static bool head_rise(int now, int before)
{
    for (int z = 0; z < 3; z++) {
        if ((now >> 2 * z & 3) > (before >> 2 * z & 3)) {
            return true;
        }
    }
    return false;
}

static volatile int head_levels = -1;

int tr_head_levels(void)
{
    return head_levels;
}

int tr_head_touch(void)
{
    if (!lock || !dev[HEAD_TOUCH]) {
        tr_sleep_touch(1, false);
        return 0;
    }
    // The first read only says where the zones rest: against 0, a zone that
    // rests at a level looked like a touch at every start.
    static int before = -1;
    uint8_t v = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool ok = rd(HEAD_TOUCH, 0x10, &v, 1) == ESP_OK;
    xSemaphoreGive(lock);
    const int now = ok ? v & 0x3F : 0;
    head_levels = ok ? now : -1;
    const bool rise = before >= 0 && head_rise(now, before);
    if (ok || before >= 0) {
        before = now;
    }
    return tr_sleep_touch(1, rise) ? now : 0;
}

// Sleep: the camera's power off (it also feeds the light sensor), and the
// motion sensor suspended (PWR_CTRL 0x7D off, then PWR_CONF 0x7C advanced
// power save). Waking undoes both and sets the light sensor up again.
void tr_sensors_sleep(bool asleep, bool camera, bool motion)
{
    if (!lock) {
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if (motion && motion_ready) {
        motion_off = asleep;
        if (asleep) {
            wr(MOTION, 0x7D, 0x00);
            wr(MOTION, 0x7C, 0x01);
        } else {
            wr(MOTION, 0x7C, 0x00);
            esp_rom_delay_us(1000); // Bosch: 450 us after power save off
            wr(MOTION, 0x7D, 0x0E);
        }
    }
    xSemaphoreGive(lock);
    if (camera && !tr_cam_started()) {
        light_off = asleep;
        if (asleep) {
            tr_cam_power_off();
        } else if (tr_cam_power() == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(100));
            xSemaphoreTake(lock, portMAX_DELAY);
            light_init();
            xSemaphoreGive(lock);
        }
    }
}
