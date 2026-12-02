/* How long one I2C read to a virtual part takes, seen by the firmware.
 *
 * Talks to the SHT31 example part at 0x44 with the stock i2c_master driver:
 * a single-shot measurement (0x2400), then a read of 1, 6 or 14 bytes (the
 * part sends 0xFF after its 6 bytes). Each read is timed with esp_timer and
 * done twice: with a 100 ms timeout and with a 5 ms one.
 * Pins: SDA 21 / SCL 22 on the ESP32, SDA 5 / SCL 6 elsewhere.
 * Build with -DGLITCH=N to change glitch_ignore_cnt (default 7).
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"

#ifndef GLITCH
#define GLITCH 7
#endif

#if CONFIG_IDF_TARGET_ESP32
#define SDA 21
#define SCL 22
#else
#define SDA 5
#define SCL 6
#endif

static void one(i2c_master_dev_handle_t dev, unsigned hz, int len, int timeout_ms)
{
    const uint8_t cmd[2] = {0x24, 0x00};
    uint8_t b[14];
    i2c_master_transmit(dev, cmd, sizeof cmd, 100);
    vTaskDelay(pdMS_TO_TICKS(20));
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = i2c_master_receive(dev, b, len, timeout_ms);
    int64_t us = esp_timer_get_time() - t0;
    printf("I2C_TIMING: %u Hz, read %2d bytes, timeout %3d ms: %6lld us, %s", hz, len, timeout_ms,
           us, esp_err_to_name(err));
    for (int i = 0; err == ESP_OK && i < len; i++)
        printf(" %02x", b[i]);
    printf("\n");
}

void app_main(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = 0,
        .sda_io_num = SDA,
        .scl_io_num = SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = GLITCH,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    const unsigned speeds[] = {100000, 400000};
    for (int s = 0; s < 2; s++) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = 0x44,
            .scl_speed_hz = speeds[s],
        };
        i2c_master_dev_handle_t dev;
        ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &dev));
        const int lens[] = {1, 6, 14};
        for (int i = 0; i < 3; i++) {
            one(dev, speeds[s], lens[i], 100);
            one(dev, speeds[s], lens[i], 5);
        }
        i2c_master_bus_rm_device(dev);
    }
    printf("I2C_TIMING: done\n");
}
