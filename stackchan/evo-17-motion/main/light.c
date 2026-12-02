// light: see light.h.
//
// The LTR553 shares the camera's cable and power. tr_board sets it up at
// boot and again after each wake (light on with gain x1, proximity on with
// the chip's defaults). We set it up our way, and again whenever PS_CONTR
// says that tr_board's setup came back:
// - light: gain x4 (0.25 to 16000 lux), a new value every 100 ms instead of
//   500 ms;
// - proximity: as cores3-lite/03-apps, the way Lite-On's datasheet measures
//   its range: 100 mA LED pulses at 60 kHz, 4 pulses, a reading every 50 ms,
//   gain x16.
// One read of 7 bytes (0x88 to 0x8E) gives both values.
//
// On StackChan the sensor sits behind the front cover, and gets little of
// either (2026-12-02): about 1 lux in a lit room, a room lamp moved it from
// 0.9 to 1.7 lux, and a hand 1 to 2 cm in front gave proximity 43 to 56,
// against 0 to 11 with nothing there. So there is no check for a change of
// light: at 3 to 7 counts it can't tell a lamp from noise. The camera copes
// with that itself (track.c takes away the change of the whole frame).
#include "light.h"

#include <stdio.h>
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "tr_board.h"

static const char *TAG = "light";

#define LTR553_ADDR    0x23
#define PS_CONTR       0x81
#define PS_CONTR_OURS  0x22 // active, gain x16, saturation flag
#define LIGHT_EVERY_MS 200
// Below this the camera's picture is mostly noise. On 2026-12-02, in an
// evening room, the sensor read 1 lux and the camera still saw no false
// movement, so 0.5.
#define DARK_LUX 0.5f
// Near: proximity this far above the reading with nothing in front. That
// reading is the lowest seen, so it follows the board and the room. A hand
// gave 43 to 56 above it, noise up to 11.
#define NEAR_ABOVE 30

static i2c_master_dev_handle_t als;
static volatile float lux = -1;
static volatile int proximity = -1, floor_ps = 2047, raw0, raw1;
static volatile float dark_lux = DARK_LUX;
static volatile int near_above = NEAR_ABOVE;
static volatile bool dark, near;
static int64_t next_read;

static esp_err_t setup(void)
{
    // ALS_CONTR 0x80: active, gain x4. ALS_MEAS_RATE 0x85: 100 ms, every
    // 100 ms. PS_LED 0x82, PS_N_PULSES 0x83, PS_MEAS_RATE 0x84, then PS_CONTR.
    static const uint8_t regs[][2] = {{0x80, 0x09}, {0x85, 0x01}, {0x82, 0x7F},
                                      {0x83, 0x04}, {0x84, 0x00}, {PS_CONTR, PS_CONTR_OURS}};
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        ESP_RETURN_ON_ERROR(i2c_master_transmit(als, regs[i], 2, 50), TAG, "setup");
    }
    return ESP_OK;
}

esp_err_t light_start(void)
{
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(tr_board_i2c(&bus), TAG, "I2C");
    const i2c_device_config_t cfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                     .device_address = LTR553_ADDR,
                                     .scl_speed_hz = 400000};
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &als), TAG, "add");
    return setup();
}

// Lux from the two channels, with Lite-On's formula, for gain x4 and 100 ms.
static float to_lux(int ch0, int ch1)
{
    const float k = 4.0f;
    const float ratio = ch0 + ch1 ? (float)ch1 / (ch0 + ch1) : 0;
    if (ratio < 0.45f) {
        return (1.7743f * ch0 + 1.1059f * ch1) / k;
    }
    if (ratio < 0.64f) {
        return (4.2785f * ch0 - 1.9548f * ch1) / k;
    }
    return ratio < 0.85f ? (0.5926f * ch0 + 0.1185f * ch1) / k : 0;
}

void light_poll(int64_t now)
{
    if (!als || now < next_read) {
        return;
    }
    next_read = now + LIGHT_EVERY_MS * 1000LL;
    uint8_t reg = PS_CONTR, ctrl, b[7];
    if (i2c_master_transmit_receive(als, &reg, 1, &ctrl, 1, 50) != ESP_OK) {
        lux = -1; // asleep (no power), or the bus is busy: try again later
        proximity = -1;
        dark = near = false;
        return;
    }
    if (ctrl != PS_CONTR_OURS) {
        // tr_board set it up again (after a wake): ours again, and the
        // next read has our values.
        if (setup() != ESP_OK) {
            ESP_LOGW(TAG, "setup failed");
        }
        return;
    }
    reg = 0x88;
    if (i2c_master_transmit_receive(als, &reg, 1, b, sizeof(b), 50) != ESP_OK) {
        return;
    }
    // 0x88-0x89 channel 1 (infrared), 0x8A-0x8B channel 0 (visible and
    // infrared), 0x8C status, 0x8D-0x8E proximity: 11 bits, bit 7 of 0x8E
    // set when strong sunlight saturates it.
    raw0 = b[2] | b[3] << 8;
    raw1 = b[0] | b[1] << 8;
    const float now_lux = to_lux(raw0, raw1);
    const int ps = b[6] & 0x80 ? -2 : (b[5] | b[6] << 8) & 0x7FF;
    lux = now_lux;
    dark = now_lux < dark_lux;
    proximity = ps;
    if (ps >= 0 && ps < floor_ps) {
        floor_ps = ps;
    }
    near = ps >= 0 && ps > floor_ps + near_above;
}

float light_lux(void)
{
    return lux;
}

bool light_dark(void)
{
    return dark;
}

bool light_near(void)
{
    return near;
}

int light_status(char *text, size_t size)
{
    if (!als || lux < 0) {
        return snprintf(text, size, "light: no reading\n");
    }
    const int ps = proximity;
    char prox[56];
    if (ps == -2) {
        snprintf(prox, sizeof(prox), "saturated (sunlight)");
    } else {
        snprintf(prox, sizeof(prox), "%d (nothing in front: %d, near: +%d)", ps, floor_ps,
                 near_above);
    }
    return snprintf(text, size,
                    "light: %.1f lux (channels %d and %d), dark below %.1f%s, proximity %s%s\n",
                    lux, raw0, raw1, dark_lux, dark ? " (too dark for movement)" : "", prox,
                    near ? ", something in front of the camera" : "");
}

void light_set(float dark_limit, int near_limit)
{
    if (dark_limit >= 0) {
        dark_lux = dark_limit;
    }
    if (near_limit > 0) {
        near_above = near_limit;
    }
}
