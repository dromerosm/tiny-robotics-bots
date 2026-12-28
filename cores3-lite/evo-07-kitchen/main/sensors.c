// sensors: the parts the apps use beyond tr_board's status lines. Each read
// is one I2C transfer on its own handle at 400 kHz, so the ui task can call
// them often.
//
// - accel (BMI270, +-8 g as tr_board sets it): pick up to wake, face down to
//   sleep, and the level on the Sensors page
// - light (LTR553, lux with Lite-On's formula): auto-brightness
// - proximity (the LTR553's infrared LED and sensor, next to the camera):
//   the Sensors page. Port A's 5 V boost stays off, and the BMM150 compass
//   is not used (the Lite's magnets saturate it).
#include "sensors.h"
#include <math.h>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "tr_board.h"

static const char *TAG = "sensors";
static i2c_master_dev_handle_t imu, als;

static esp_err_t rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *b, size_t n)
{
    return d ? i2c_master_transmit_receive(d, &reg, 1, b, n, 50) : ESP_ERR_INVALID_STATE;
}

static void add(i2c_master_bus_handle_t bus, uint8_t addr, i2c_master_dev_handle_t *d)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000};
    if (i2c_master_bus_add_device(bus, &cfg, d) != ESP_OK) {
        *d = NULL;
    }
}

void sensors_start(void)
{
    i2c_master_bus_handle_t bus;
    if (tr_board_i2c(&bus) != ESP_OK) {
        return;
    }
    add(bus, 0x69, &imu);
    add(bus, 0x23, &als);

    // Proximity, set up as Lite-On's datasheet measures its 20 mm range:
    // 100 mA LED at 60 kHz and 100 % duty (PS_LED 0x82 = 0x7F), 4 pulses
    // (PS_N_PULSES 0x83), a new reading every 50 ms (PS_MEAS_RATE 0x84), and
    // active with x16 gain and the saturation flag (PS_CONTR 0x81 = 0x22).
    const uint8_t ps[][2] = {{0x82, 0x7F}, {0x83, 0x04}, {0x84, 0x00}, {0x81, 0x22}};
    for (int i = 0; i < 4 && als; i++) {
        if (i2c_master_transmit(als, ps[i], 2, 50) != ESP_OK) {
            ESP_LOGW(TAG, "proximity setup failed");
            break;
        }
    }
}

bool sensors_accel(float g[3])
{
    uint8_t b[6];
    if (rd(imu, 0x0C, b, 6) != ESP_OK) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        g[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8) * 8.0f / 32768.0f;
    }
    return true;
}

bool sensors_gyro(float dps[3])
{
    // +-2000 deg/s as tr_board sets it: 16.4 LSB per deg/s.
    uint8_t b[6];
    if (rd(imu, 0x12, b, 6) != ESP_OK) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        dps[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8) / 16.4f;
    }
    return true;
}

float sensors_imu_temp(void)
{
    uint8_t b[2];
    if (rd(imu, 0x22, b, 2) != ESP_OK) {
        return NAN;
    }
    const int16_t raw = (int16_t)(b[0] | b[1] << 8);
    return raw == (int16_t)0x8000 ? NAN : raw / 512.0f + 23.0f;
}

float sensors_lux(void)
{
    uint8_t ctrl = 0, rate = 0, b[4];
    if (rd(als, 0x80, &ctrl, 1) != ESP_OK || rd(als, 0x85, &rate, 1) != ESP_OK ||
        rd(als, 0x88, b, 4) != ESP_OK) {
        return -1;
    }
    static const int gains[8] = {1, 2, 4, 8, 1, 1, 48, 96};
    static const int times_ms[8] = {100, 50, 200, 400, 150, 250, 300, 350};
    const float k = (float)gains[(ctrl >> 2) & 7] * times_ms[(rate >> 3) & 7] / 100.0f;
    const int ch1 = b[0] | b[1] << 8, ch0 = b[2] | b[3] << 8;
    const float ratio = ch0 + ch1 ? (float)ch1 / (ch0 + ch1) : 0;
    if (ratio < 0.45f) {
        return (1.7743f * ch0 + 1.1059f * ch1) / k;
    }
    if (ratio < 0.64f) {
        return (4.2785f * ch0 - 1.9548f * ch1) / k;
    }
    return ratio < 0.85f ? (0.5926f * ch0 + 0.1185f * ch1) / k : 0;
}

int sensors_proximity(void)
{
    // PS_DATA 0x8D/0x8E: 11 bits, more is nearer; bit 7 of 0x8E is the
    // saturation flag (strong sunlight).
    uint8_t b[2];
    if (rd(als, 0x8D, b, 2) != ESP_OK) {
        return -1;
    }
    return b[1] & 0x80 ? -2 : (b[0] | b[1] << 8) & 0x7FF;
}
