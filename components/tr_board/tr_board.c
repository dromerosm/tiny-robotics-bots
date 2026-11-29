// tr_board: see include/tr_board.h.
#include "tr_board.h"
#include "tr_board_priv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define I2C_SDA     12
#define I2C_SCL     11
#define I2C_HZ      400000
#define I2C_TIMEOUT 50 // ms

// INA226 (TI datasheet). Registers are 16 bits, high byte first.
#define INA226_ADDR      0x41
#define INA226_SHUNT     0x01 // signed, 2.5 uV per bit
#define INA226_BUS       0x02 // 1.25 mV per bit
#define INA226_CONFIG    0x00
#define INA226_MAKER     0xFE // 0x5449, "TI"
#define INA226_MAKER_TI  0x5449
#define SHUNT_MICRO_OHMS 10000 // 10 mOhm in the body (schematic)
// Continuous shunt and bus, 1.1 ms each, average of 64: a new value every
// 141 ms. The average smooths the Wi-Fi bursts, so one read means more.
#define INA226_SETUP 0x4727

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t ina226;
static bool ina226_checked;
static SemaphoreHandle_t lock;

esp_err_t tr_board_i2c(i2c_master_bus_handle_t *out)
{
    if (!bus) {
        const i2c_master_bus_config_t cfg = {
            .i2c_port = TR_I2C_PORT, // fixed, so the camera driver can share it
            .sda_io_num = I2C_SDA,
            .scl_io_num = I2C_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        esp_err_t err = i2c_new_master_bus(&cfg, &bus);
        if (err != ESP_OK) {
            return err;
        }
    }
    *out = bus;
    return ESP_OK;
}

static esp_err_t read16(uint8_t reg, uint16_t *value)
{
    uint8_t buf[2];
    esp_err_t err = i2c_master_transmit_receive(ina226, &reg, 1, buf, 2, I2C_TIMEOUT);
    *value = (uint16_t)(buf[0] << 8 | buf[1]);
    return err;
}

// Find the INA226 once. The status page and the example may call from two tasks.
static esp_err_t ina226_open(void)
{
    if (!lock) {
        lock = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (!ina226_checked) {
        ina226_checked = true;
        i2c_master_bus_handle_t b;
        err = tr_board_i2c(&b);
        if (err == ESP_OK && i2c_master_probe(b, INA226_ADDR, I2C_TIMEOUT) != ESP_OK) {
            err = ESP_ERR_NOT_FOUND;
        }
        if (err == ESP_OK) {
            const i2c_device_config_t dev = {
                .dev_addr_length = I2C_ADDR_BIT_LEN_7,
                .device_address = INA226_ADDR,
                .scl_speed_hz = I2C_HZ,
            };
            err = i2c_master_bus_add_device(b, &dev, &ina226);
        }
        uint16_t maker = 0;
        if (err == ESP_OK && (read16(INA226_MAKER, &maker) != ESP_OK || maker != INA226_MAKER_TI)) {
            err = ESP_ERR_NOT_FOUND; // something else answers at 0x41
            i2c_master_bus_rm_device(ina226);
        }
        // Our setup, every start: the chip keeps its own while the battery
        // lasts, and once a glitch on the bus left it stuck on one reading.
        if (err == ESP_OK) {
            const uint8_t setup[3] = {INA226_CONFIG, INA226_SETUP >> 8, INA226_SETUP & 0xFF};
            err = i2c_master_transmit(ina226, setup, 3, I2C_TIMEOUT);
        }
        if (err != ESP_OK) {
            ina226 = NULL;
        }
    }
    if (!ina226 && err == ESP_OK) {
        err = ESP_ERR_NOT_FOUND;
    }
    xSemaphoreGive(lock);
    return err;
}

esp_err_t tr_battery_read(tr_battery_t *battery)
{
    esp_err_t err = ina226_open();
    if (err != ESP_OK) {
        return err;
    }
    uint16_t raw_bus, raw_shunt;
    xSemaphoreTake(lock, portMAX_DELAY);
    err = read16(INA226_BUS, &raw_bus);
    if (err == ESP_OK) {
        err = read16(INA226_SHUNT, &raw_shunt);
    }
    xSemaphoreGive(lock);
    if (err != ESP_OK) {
        return err;
    }
    battery->millivolts = raw_bus * 125 / 100;
    // 2.5 uV per bit over 10 mOhm = 0.25 mA per bit.
    const int32_t shunt_nanovolts = (int16_t)raw_shunt * 2500;
    battery->milliamps = shunt_nanovolts / SHUNT_MICRO_OHMS;
    return ESP_OK;
}

void tr_board_status(char *text, size_t size)
{
    tr_battery_t b;
    const esp_err_t err = tr_battery_read(&b);
    tr_power_t p;
    if (err == ESP_ERR_NOT_FOUND && tr_power_read(&p) == ESP_OK && p.battery) {
        // No body (CoreS3 Lite): the power chip's own reading.
        snprintf(text, size, "battery: %d.%02d V, %d%% (%s)\n", p.millivolts / 1000,
                 (p.millivolts % 1000) / 10, p.percent, p.state);
    } else if (err == ESP_ERR_NOT_FOUND) {
        snprintf(text, size,
                 "battery: none found (no INA226 at 0x41, no battery on the power chip)\n");
    } else if (err != ESP_OK) {
        snprintf(text, size, "battery: read failed (%s)\n", esp_err_to_name(err));
    } else {
        snprintf(text, size, "battery: %d.%02d V, %d mA (%s)\n", b.millivolts / 1000,
                 (b.millivolts % 1000) / 10, abs(b.milliamps),
                 b.milliamps > 0   ? "discharging"
                 : b.milliamps < 0 ? "charging"
                                   : "idle");
    }
    size_t at = strlen(text);
    const int m = tr_battery_minutes_left();
    if (m >= 0 && at < size) {
        at += snprintf(text + at, size - at,
                       "battery use: average %.0f mA, about %d h %02d min left\n",
                       tr_battery_average_ma(), m / 60, m % 60);
    }
    if (at < size) {
        tr_sleep_status(text + at, size - at);
    }
}

int tr_board_scan(uint8_t *found, int max)
{
    i2c_master_bus_handle_t b;
    if (tr_board_i2c(&b) != ESP_OK) {
        return 0;
    }
    int n = 0;
    for (uint8_t addr = 0x08; addr < 0x78 && n < max; addr++) {
        if (i2c_master_probe(b, addr, 20) == ESP_OK) {
            found[n++] = addr;
        }
    }
    return n;
}

// A Grove port has its own two pins, so it gets its own bus (I2C port 1),
// made for the scan and removed after it.
int tr_board_scan_port(int sda, int scl, uint8_t *found, int max)
{
    tr_tof_release(); // the distance sensor may hold I2C port 1
    // An idle bus has both lines high. A unit with no power holds them low,
    // and then every probe would wait for its timeout.
    const gpio_config_t in = {
        .pin_bit_mask = 1ULL << sda | 1ULL << scl,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&in);
    vTaskDelay(pdMS_TO_TICKS(5));
    const bool idle = gpio_get_level(sda) && gpio_get_level(scl);
    gpio_reset_pin(sda);
    gpio_reset_pin(scl);
    if (!idle) {
        return -1;
    }
    const i2c_master_bus_config_t cfg = {
        .i2c_port = 1,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t b;
    if (i2c_new_master_bus(&cfg, &b) != ESP_OK) {
        return 0;
    }
    int n = 0;
    for (uint8_t addr = 0x08; addr < 0x78 && n < max; addr++) {
        if (i2c_master_probe(b, addr, 20) == ESP_OK) {
            found[n++] = addr;
        }
    }
    i2c_del_master_bus(b);
    return n;
}

// AW9523 IO expander (0x58). It also drives power lines of the CoreS3, so we
// change only the pins asked for and keep the others as they are. (Espressif's
// AW9523 driver resets all 16 pins to low outputs, which could cut power.)
// The LCD, camera, audio and port code change AW9523 pins from different
// tasks. Each change is a read, then a write: without a lock, two at once can
// undo each other.
static StaticSemaphore_t aw_lock_buf;
static SemaphoreHandle_t aw_lock;
static portMUX_TYPE aw_mux = portMUX_INITIALIZER_UNLOCKED;

static void aw_take(void)
{
    if (!aw_lock) {
        taskENTER_CRITICAL(&aw_mux);
        if (!aw_lock) {
            aw_lock = xSemaphoreCreateMutexStatic(&aw_lock_buf);
        }
        taskEXIT_CRITICAL(&aw_mux);
    }
    xSemaphoreTake(aw_lock, portMAX_DELAY);
}

static esp_err_t aw_bits(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t set, uint8_t clear)
{
    uint8_t v = 0;
    esp_err_t err = i2c_master_transmit_receive(dev, &reg, 1, &v, 1, I2C_TIMEOUT);
    if (err != ESP_OK) {
        return err;
    }
    const uint8_t now = (v | set) & ~clear;
    const uint8_t data[2] = {reg, now};
    return now == v ? ESP_OK : i2c_master_transmit(dev, data, 2, I2C_TIMEOUT);
}

esp_err_t tr_board_aw9523_on(uint8_t port0, uint8_t port1)
{
    i2c_master_bus_handle_t b;
    esp_err_t err = tr_board_i2c(&b);
    if (err != ESP_OK) {
        return err;
    }
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x58,
        .scl_speed_hz = I2C_HZ,
    };
    i2c_master_dev_handle_t aw;
    err = i2c_master_bus_add_device(b, &cfg, &aw);
    if (err != ESP_OK) {
        return err;
    }
    aw_take();
    err = aw_bits(aw, 0x11, 0x10, 0); // port 0 push-pull, as the BSP sets it
    // Output level first, then direction (0 = output), so the pins never drive low.
    if (err == ESP_OK) {
        err = aw_bits(aw, 0x02, port0, 0);
    }
    if (err == ESP_OK) {
        err = aw_bits(aw, 0x03, port1, 0);
    }
    if (err == ESP_OK) {
        err = aw_bits(aw, 0x04, 0, port0);
    }
    if (err == ESP_OK) {
        err = aw_bits(aw, 0x05, 0, port1);
    }
    xSemaphoreGive(aw_lock);
    i2c_master_bus_rm_device(aw);
    return err;
}

esp_err_t tr_board_aw9523_off(uint8_t port0, uint8_t port1)
{
    uint8_t v;
    aw_take();
    esp_err_t err = tr_board_reg_read(0x58, 0x02, &v);
    if (err == ESP_OK && (v & port0)) {
        err = tr_board_reg_write(0x58, 0x02, v & ~port0);
    }
    if (err == ESP_OK) {
        err = tr_board_reg_read(0x58, 0x03, &v);
    }
    if (err == ESP_OK && (v & port1)) {
        err = tr_board_reg_write(0x58, 0x03, v & ~port1);
    }
    xSemaphoreGive(aw_lock);
    return err;
}

static esp_err_t reg_dev(uint8_t addr, uint32_t hz, i2c_master_dev_handle_t *dev)
{
    i2c_master_bus_handle_t b;
    esp_err_t err = tr_board_i2c(&b);
    if (err != ESP_OK) {
        return err;
    }
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = hz,
    };
    return i2c_master_bus_add_device(b, &cfg, dev);
}

// Register access for debugging. Split write and read (the PY32 needs it), 100 kHz.
esp_err_t tr_board_reg_read(uint8_t addr, uint8_t reg, uint8_t *value)
{
    i2c_master_dev_handle_t dev;
    esp_err_t err = reg_dev(addr, 100000, &dev);
    if (err != ESP_OK) {
        return err;
    }
    err = i2c_master_transmit(dev, &reg, 1, I2C_TIMEOUT);
    if (err == ESP_OK) {
        err = i2c_master_receive(dev, value, 1, I2C_TIMEOUT);
    }
    i2c_master_bus_rm_device(dev);
    return err;
}

esp_err_t tr_board_reg_write(uint8_t addr, uint8_t reg, uint8_t value)
{
    i2c_master_dev_handle_t dev;
    esp_err_t err = reg_dev(addr, 100000, &dev);
    if (err != ESP_OK) {
        return err;
    }
    const uint8_t data[2] = {reg, value};
    err = i2c_master_transmit(dev, data, 2, I2C_TIMEOUT);
    i2c_master_bus_rm_device(dev);
    return err;
}
