// The StickS3 board: the M5PM1 power chip (battery, USB, charging, screen
// power) and the two buttons, KEY1 (G11) and KEY2 (G12).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum { STICK_SRC_USB, STICK_SRC_5V_PORT, STICK_SRC_BATTERY, STICK_SRC_UNKNOWN } stick_source_t;

typedef struct {
    bool ok;               // false if the M5PM1 did not answer
    int battery_mv;
    int battery_pct;       // estimated from the voltage
    int vin_mv;            // USB-C
    stick_source_t source;
    uint8_t src_bits;      // raw power source register, for checking
    bool charging;
    bool key_down[2];      // KEY1, KEY2
    uint32_t key_presses[2];
    bool imu_ok;           // false if the BMI270 did not start
    float accel[3];        // g, board axes (as M5Unified: x = chip y, y = -chip x)
    float gyro[3];         // deg/s, same axes
    float imu_temp;        // C, the BMI270's own temperature
    int rotation;          // quarter turns of the screen text, from gravity (0 = the first layout)
} stick_state_t;

// Starts I2C, sets up the M5PM1 (screen power on, charging on, speaker off),
// the BMI270 and the task that reads them and the buttons. on_key runs in
// that task on each press: key 0 is KEY1, 1 is KEY2.
esp_err_t stick_start(void (*on_key)(int key));
void stick_get(stick_state_t *out);
const char *stick_source_name(stick_source_t s);
// One line for GET /.
void stick_status(char *text, size_t size);
