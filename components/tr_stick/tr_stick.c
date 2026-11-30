// The StickS3 board. One task owns the I2C bus: it reads the buttons every
// 20 ms, the BMI270 every CONFIG_TR_STICK_IMU_MS (100 ms by default) and the
// M5PM1 every 2 s. Others read a copy of the state.
//
// M5PM1 registers and the start-up steps come from M5Stack's M5PM1 library
// and M5Unified (MIT license). The BMI270 setup is tr_board's (tr_sensors.c),
// with Bosch's config file (bmi270_config.h, BSD-3-Clause).
#include "tr_stick.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bmi270_config.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "stick";

#define PIN_SDA  47
#define PIN_SCL  48
#define PIN_KEY1 11
#define PIN_KEY2 12
#define PM1_ADDR 0x6E

// M5PM1 registers
// Bits: [0] USB, [1] 5V port, [2] battery. M5Unified reads it as bits; the
// M5PM1 library's comment says a number, but the stick on USB reads 5.
#define PM1_PWR_SRC    0x04
#define PM1_PWR_CFG    0x06 // [0] charging on. Cleared after a reset or download mode
#define PM1_I2C_CFG    0x09 // [3:0] I2C sleep timeout, 0 = never sleep
#define PM1_GPIO_MODE  0x10
#define PM1_GPIO_OUT   0x11
#define PM1_GPIO_IN    0x12 // [0] charge status, low = charging
#define PM1_GPIO_DRV   0x13
#define PM1_GPIO_FUNC0 0x16
#define PM1_VBAT       0x22 // mV, 16 bits, low byte first
#define PM1_VIN        0x24 // mV, 16 bits: 5 V needs more than 12

#define TICK_MS   20
#define PM1_EVERY (2000 / TICK_MS)
#define IMU_EVERY (CONFIG_TR_STICK_IMU_MS / TICK_MS)
// A new screen rotation must hold for 0.5 s of IMU reads.
#define TURN_READS (500 / (IMU_EVERY * TICK_MS))

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t pm1, imu;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static stick_state_t state;
static void (*key_cb)(int key);

static esp_err_t pm1_read(uint8_t reg, uint8_t *buf, size_t n)
{
    esp_err_t err = i2c_master_transmit_receive(pm1, &reg, 1, buf, n, 50);
    if (err != ESP_OK) {
        // The chip may be asleep: a START wakes it up. Try once more.
        i2c_master_probe(bus, PM1_ADDR, 10);
        vTaskDelay(pdMS_TO_TICKS(10));
        err = i2c_master_transmit_receive(pm1, &reg, 1, buf, n, 50);
    }
    return err;
}

static esp_err_t pm1_write(uint8_t reg, uint8_t val)
{
    const uint8_t b[2] = {reg, val};
    return i2c_master_transmit(pm1, b, 2, 50);
}

static esp_err_t pm1_bits(uint8_t reg, uint8_t mask, bool on)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(pm1_read(reg, &v, 1), TAG, "read 0x%02x", reg);
    return pm1_write(reg, on ? (v | mask) : (v & ~mask));
}

static esp_err_t pm1_setup(void)
{
    i2c_master_probe(bus, PM1_ADDR, 10); // wake it up
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(pm1_write(PM1_I2C_CFG, 0x00), TAG, "no answer from the M5PM1");
    // Its GPIO2 turns on the power for the screen.
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_FUNC0, 0x04, false), TAG, "screen power");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_MODE, 0x04, true), TAG, "screen power");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_DRV, 0x04, false), TAG, "screen power");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_OUT, 0x04, true), TAG, "screen power");
    // GPIO3 is the speaker amplifier: keep it off.
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_FUNC0, 0x08, false), TAG, "speaker");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_MODE, 0x08, true), TAG, "speaker");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_DRV, 0x08, false), TAG, "speaker");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_OUT, 0x08, false), TAG, "speaker");
    // GPIO0 is an input: the charger's status.
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_FUNC0, 0x03, false), TAG, "charge status");
    ESP_RETURN_ON_ERROR(pm1_bits(PM1_GPIO_MODE, 0x01, false), TAG, "charge status");
    // Charging is cleared by every reset and by download mode. Turn it back on.
    return pm1_bits(PM1_PWR_CFG, 0x01, true);
}

static esp_err_t imu_write(uint8_t reg, uint8_t val)
{
    const uint8_t b[2] = {reg, val};
    return i2c_master_transmit(imu, b, 2, 50);
}

static esp_err_t imu_read(uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(imu, &reg, 1, buf, n, 50);
}

// BMI270: find it at 0x68 or 0x69, load Bosch's 8 KB config file, then turn
// on the accelerometer (+-8 g), the gyro (+-2000 deg/s) and the temperature.
static esp_err_t imu_setup(void)
{
    static const uint8_t addrs[] = {0x68, 0x69};
    uint8_t addr = 0;
    for (size_t i = 0; i < sizeof addrs && !addr; i++) {
        if (i2c_master_probe(bus, addrs[i], 20) == ESP_OK) {
            addr = addrs[i];
        }
    }
    ESP_RETURN_ON_FALSE(addr, ESP_ERR_NOT_FOUND, TAG, "no BMI270 at 0x68 or 0x69");
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev, &imu), TAG, "BMI270");
    uint8_t id = 0;
    ESP_RETURN_ON_ERROR(imu_read(0x00, &id, 1), TAG, "BMI270 id");
    ESP_RETURN_ON_FALSE(id == 0x24, ESP_ERR_NOT_FOUND, TAG, "chip id 0x%02x at 0x%02x", id, addr);
    imu_write(0x7E, 0xB6);  // soft reset; it may not ACK
    esp_rom_delay_us(2000); // 2 ms after a reset
    ESP_RETURN_ON_ERROR(imu_write(0x7C, 0x00), TAG, "power save off");
    esp_rom_delay_us(1000);
    ESP_RETURN_ON_ERROR(imu_write(0x59, 0x00), TAG, "init start");
    uint8_t buf[1 + 64];
    for (size_t i = 0; i < sizeof(bmi270_config); i += 64) {
        const uint8_t at[3] = {0x5B, (uint8_t)((i / 2) & 0x0F), (uint8_t)((i / 2) >> 4)};
        ESP_RETURN_ON_ERROR(i2c_master_transmit(imu, at, 3, 50), TAG, "config address");
        buf[0] = 0x5E;
        memcpy(buf + 1, bmi270_config + i, 64);
        ESP_RETURN_ON_ERROR(i2c_master_transmit(imu, buf, sizeof buf, 50), TAG, "config");
    }
    ESP_RETURN_ON_ERROR(imu_write(0x59, 0x01), TAG, "init end");
    uint8_t status = 0;
    for (int i = 0; i < 20 && !(status & 0x01); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        imu_read(0x21, &status, 1);
    }
    ESP_RETURN_ON_FALSE(status & 0x01, ESP_ERR_INVALID_STATE, TAG, "BMI270 status 0x%02x", status);
    ESP_LOGI(TAG, "BMI270 at 0x%02x", addr);
    return imu_write(0x7D, 0x0E); // temperature, accel and gyro on
}

// Which way is down, as a quarter turn of the screen. Only when the stick
// stands up: lying flat, gravity is on z and the last turn stays.
static int gravity_turn(const float a[3], int last)
{
    const float x = a[0], y = a[1];
    if (fabsf(x) < 0.6f && fabsf(y) < 0.6f) {
        return last;
    }
    // The winner must lead by 0.3 g, so a stick held at 45 degrees does
    // not flip back and forth.
    if (fabsf(fabsf(x) - fabsf(y)) < 0.3f) {
        return last;
    }
    // Checked on the stick in all four positions. At turn 0, +x points up
    // on the screen and +y left (z out of the screen: flat, face up, z = +1).
    if (fabsf(x) > fabsf(y)) {
        return x > 0 ? 0 : 2;
    }
    return y > 0 ? 3 : 1;
}

static void read_imu(void)
{
    static int candidate, count;
    uint8_t b[12], t[2];
    if (!imu || imu_read(0x0C, b, 12) != ESP_OK) {
        return;
    }
    int16_t v[6];
    for (int i = 0; i < 6; i++) {
        v[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8);
    }
    // Board axes as M5Unified sets them for the StickS3: x = chip y,
    // y = -chip x, z = chip z.
    const float accel[3] = {v[1] * 8.0f / 32768, -v[0] * 8.0f / 32768, v[2] * 8.0f / 32768};
    const float gyro[3] = {v[4] * 2000.0f / 32768, -v[3] * 2000.0f / 32768, v[5] * 2000.0f / 32768};
    bool temp_ok = imu_read(0x22, t, 2) == ESP_OK;

    portENTER_CRITICAL(&lock);
    int now = state.rotation;
    portEXIT_CRITICAL(&lock);
    int turn = gravity_turn(accel, now);
    if (turn != candidate) {
        candidate = turn;
        count = 0;
    } else if (count < TURN_READS) {
        count++;
    }

    portENTER_CRITICAL(&lock);
    memcpy(state.accel, accel, sizeof accel);
    memcpy(state.gyro, gyro, sizeof gyro);
    if (temp_ok) {
        state.imu_temp = 23.0f + (int16_t)(t[0] | t[1] << 8) / 512.0f;
    }
    if (count >= TURN_READS) {
        state.rotation = candidate;
    }
    portEXIT_CRITICAL(&lock);
}

// A rough charge level from the voltage of a Li-ion cell at rest. It reads
// high while charging.
static int battery_pct(int mv)
{
    static const int16_t curve[][2] = {{3300, 0},  {3500, 5},  {3600, 10}, {3700, 25}, {3750, 40},
                                       {3800, 50}, {3900, 65}, {4000, 80}, {4100, 90}, {4200, 100}};
    const int n = sizeof(curve) / sizeof(curve[0]);
    if (mv <= curve[0][0]) {
        return 0;
    }
    for (int i = 1; i < n; i++) {
        if (mv <= curve[i][0]) {
            return curve[i - 1][1] + (mv - curve[i - 1][0]) * (curve[i][1] - curve[i - 1][1]) /
                                         (curve[i][0] - curve[i - 1][0]);
        }
    }
    return 100;
}

static void read_power(void)
{
    uint8_t vbat[2], vin[2], src, in;
    bool ok = pm1_read(PM1_VBAT, vbat, 2) == ESP_OK && pm1_read(PM1_VIN, vin, 2) == ESP_OK &&
              pm1_read(PM1_PWR_SRC, &src, 1) == ESP_OK && pm1_read(PM1_GPIO_IN, &in, 1) == ESP_OK;
    portENTER_CRITICAL(&lock);
    state.ok = ok;
    if (ok) {
        state.battery_mv = vbat[0] | vbat[1] << 8;
        state.battery_pct = battery_pct(state.battery_mv);
        state.vin_mv = vin[0] | vin[1] << 8;
        state.source = src & 1   ? STICK_SRC_USB
                       : src & 2 ? STICK_SRC_5V_PORT
                       : src & 4 ? STICK_SRC_BATTERY
                                 : STICK_SRC_UNKNOWN;
        state.src_bits = src;
        state.charging = !(in & 1);
    }
    portEXIT_CRITICAL(&lock);
}

static void stick_task(void *arg)
{
    static const int pins[2] = {PIN_KEY1, PIN_KEY2};
    bool last[2] = {false, false}; // last raw read
    bool down[2] = {false, false}; // after debounce
    for (int tick = 0;; tick++) {
        int pressed = -1;
        for (int k = 0; k < 2; k++) {
            bool raw = gpio_get_level(pins[k]) == 0; // pressed = low
            // Two reads in a row, 20 ms apart, must agree.
            if (raw == last[k] && raw != down[k]) {
                down[k] = raw;
                portENTER_CRITICAL(&lock);
                state.key_down[k] = raw;
                if (raw) {
                    state.key_presses[k]++;
                }
                portEXIT_CRITICAL(&lock);
                if (raw) {
                    pressed = k;
                }
            }
            last[k] = raw;
        }
        if (pressed >= 0 && key_cb) {
            key_cb(pressed);
        }
        if (tick % IMU_EVERY == 0) {
            read_imu();
        }
        if (tick % PM1_EVERY == 0) {
            read_power();
        }
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

esp_err_t stick_start(void (*on_key)(int key))
{
    key_cb = on_key;
    const gpio_config_t keys = {
        .pin_bit_mask = 1ULL << PIN_KEY1 | 1ULL << PIN_KEY2,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&keys), TAG, "buttons");

    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = -1,
        .sda_io_num = PIN_SDA,
        .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "I2C");
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = PM1_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev, &pm1), TAG, "M5PM1");
    esp_err_t err = pm1_setup();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "M5PM1 setup failed: %s", esp_err_to_name(err));
    }
    state.imu_ok = imu_setup() == ESP_OK;
    if (!state.imu_ok) {
        ESP_LOGW(TAG, "no motion sensor");
    }
    read_power();
    read_imu();
    state.rotation = gravity_turn(state.accel, 0); // the task is not running yet
    ESP_LOGI(TAG, "battery %d mV, USB %d mV, %s%s", state.battery_mv, state.vin_mv,
             stick_source_name(state.source), state.charging ? ", charging" : "");
    xTaskCreate(stick_task, "stick", 3072, NULL, 5, NULL);
    return err;
}

void stick_get(stick_state_t *out)
{
    portENTER_CRITICAL(&lock);
    *out = state;
    portEXIT_CRITICAL(&lock);
}

const char *stick_source_name(stick_source_t s)
{
    switch (s) {
        case STICK_SRC_USB:
            return "USB";
        case STICK_SRC_5V_PORT:
            return "5V port";
        case STICK_SRC_BATTERY:
            return "battery";
        default:
            return "unknown";
    }
}

void stick_status(char *text, size_t size)
{
    stick_state_t s;
    stick_get(&s);
    if (!s.ok) {
        snprintf(text, size, "battery: no answer from the M5PM1\n");
        return;
    }
    snprintf(text, size, "battery: %d mV (about %d%%), power from %s%s\n", s.battery_mv,
             s.battery_pct, stick_source_name(s.source), s.charging ? ", charging" : "");
}
