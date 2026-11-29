// tr_bmm150: the BMM150 behind a BMI270. See include/tr_bmm150.h.
//
// The AUX setup follows M5Stack's CoreS3 factory demo (Bosch BMI270 API):
// pull-ups on, AUX on, manual mode for setup, then automatic reads.
#include "tr_bmm150.h"
#include "bmm150.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "tr_bmm150";

// BMI270 registers.
#define BMI_ADDR      0x69
#define BMI_STATUS    0x03 // bit 2: AUX busy
#define BMI_AUX_DATA  0x04 // 0x04-0x0B: the 8 bytes read from the BMM150
#define BMI_AUX_DEV   0x4B
#define BMI_AUX_CONF  0x4C // bit 7 manual, bits 3:2 manual burst, bits 1:0 auto burst
#define BMI_AUX_RD    0x4D
#define BMI_AUX_WR    0x4E
#define BMI_AUX_WDATA 0x4F
#define BMI_AUX_TRIM  0x68 // AUX pull-ups: 3 = 2 kOhm
#define BMI_IF_CONF   0x6B
#define BMI_AUX_ODR   0x44
#define BMI_PWR_CONF  0x7C
#define BMI_PWR_CTRL  0x7D // bit 0: AUX on
#define BMM_ADDR      0x10
#define BMM_DATA_X    0x42

static i2c_master_dev_handle_t bmi;
static struct bmm150_dev bmm;
static SemaphoreHandle_t lock;
static bool ready;

static esp_err_t wr(uint8_t reg, uint8_t v)
{
    const uint8_t b[2] = {reg, v};
    return i2c_master_transmit(bmi, b, 2, 50);
}

static esp_err_t rd(uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(bmi, &reg, 1, buf, n, 50);
}

static void aux_wait(void)
{
    uint8_t s = 0;
    for (int i = 0; i < 10 && rd(BMI_STATUS, &s, 1) == ESP_OK && (s & 0x04); i++) {
        esp_rom_delay_us(500);
    }
}

// Bosch's driver reaches the BMM150 through these. Manual mode: one register
// per transfer, or a burst of 2, 6 or 8 bytes (the BMI270's burst lengths),
// so a data read stays one snapshot.
static BMM150_INTF_RET_TYPE bmm_read(uint8_t reg, uint8_t *data, uint32_t len, void *ctx)
{
    const uint8_t burst = len == 8 ? 0x0C : len == 6 ? 0x08 : len == 2 ? 0x04 : 0x00;
    const uint32_t step = burst ? len : 1;
    for (uint32_t at = 0; at < len; at += step) {
        if (wr(BMI_AUX_CONF, 0x80 | burst) != ESP_OK ||
            wr(BMI_AUX_RD, (uint8_t)(reg + at)) != ESP_OK) {
            return BMM150_E_COM_FAIL;
        }
        aux_wait();
        if (rd(BMI_AUX_DATA, data + at, step) != ESP_OK) {
            return BMM150_E_COM_FAIL;
        }
    }
    return BMM150_OK;
}

static BMM150_INTF_RET_TYPE bmm_write(uint8_t reg, const uint8_t *data, uint32_t len, void *ctx)
{
    for (uint32_t i = 0; i < len; i++) {
        if (wr(BMI_AUX_WDATA, data[i]) != ESP_OK || wr(BMI_AUX_WR, (uint8_t)(reg + i)) != ESP_OK) {
            return BMM150_E_COM_FAIL;
        }
        aux_wait();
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

// Manual mode, so Bosch's driver can talk to the BMM150.
static esp_err_t manual_mode(void)
{
    ESP_RETURN_ON_ERROR(wr(BMI_AUX_TRIM, 0x03), TAG, "AUX pull-ups");
    ESP_RETURN_ON_ERROR(wr(BMI_IF_CONF, 0x20), TAG, "AUX on");
    ESP_RETURN_ON_ERROR(wr(BMI_PWR_CONF, 0x00), TAG, "power save off");
    ESP_RETURN_ON_ERROR(wr(BMI_PWR_CTRL, 0x0E), TAG, "AUX sensor off");
    ESP_RETURN_ON_ERROR(wr(BMI_AUX_CONF, 0x80), TAG, "manual");
    return wr(BMI_AUX_DEV, BMM_ADDR << 1);
}

// Bosch's setup, then the BMI270 reads the 8 data bytes at 100 Hz by itself.
static esp_err_t setup(void)
{
    ESP_RETURN_ON_ERROR(manual_mode(), TAG, "manual mode");
    bmm = (struct bmm150_dev){.intf = BMM150_I2C_INTF,
                              .read = bmm_read,
                              .write = bmm_write,
                              .delay_us = bmm_delay,
                              .intf_ptr = &bmm}; // the driver wants it set
    if (bmm150_init(&bmm) != BMM150_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    struct bmm150_settings set = {.preset_mode = BMM150_PRESETMODE_REGULAR};
    ESP_RETURN_ON_FALSE(bmm150_set_presetmode(&set, &bmm) == BMM150_OK, ESP_FAIL, TAG, "preset");
    set.pwr_mode = BMM150_POWERMODE_NORMAL;
    ESP_RETURN_ON_FALSE(bmm150_set_op_mode(&set, &bmm) == BMM150_OK, ESP_FAIL, TAG, "normal mode");
    ESP_RETURN_ON_ERROR(wr(BMI_AUX_CONF, 0x0F), TAG, "auto read"); // 8 bytes, no FCU write
    ESP_RETURN_ON_ERROR(wr(BMI_AUX_RD, BMM_DATA_X), TAG, "read address");
    ESP_RETURN_ON_ERROR(wr(BMI_AUX_ODR, 0x08), TAG, "100 Hz");
    return wr(BMI_PWR_CTRL, 0x0F); // temperature, accel, gyro and AUX on
}

esp_err_t tr_bmm150_init(i2c_master_bus_handle_t bus)
{
    if (ready) {
        return ESP_OK;
    }
    if (!lock) {
        lock = xSemaphoreCreateMutex();
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = BMI_ADDR,
            .scl_speed_hz = 400000,
        };
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &bmi), TAG, "BMI270");
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const esp_err_t err = setup();
    ready = err == ESP_OK;
    xSemaphoreGive(lock);
    return err;
}

esp_err_t tr_bmm150_read(tr_bmm150_data_t *data)
{
    ESP_RETURN_ON_FALSE(ready, ESP_ERR_INVALID_STATE, TAG, "not set up");
    uint8_t raw[8], pwr = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = rd(BMI_PWR_CTRL, &pwr, 1);
    if (err == ESP_OK && !(pwr & 0x01)) {
        err = wr(BMI_PWR_CTRL, pwr | 0x01);
    }
    if (err == ESP_OK) {
        err = rd(BMI_AUX_DATA, raw, sizeof(raw));
    }
    xSemaphoreGive(lock);
    ESP_RETURN_ON_ERROR(err, TAG, "read");
    struct bmm150_mag_data m;
    ESP_RETURN_ON_FALSE(bmm150_aux_mag_data(raw, &m, &bmm) == BMM150_OK, ESP_FAIL, TAG, "data");
    // Without floating point, Bosch's driver gives whole uT, and -32768 on overflow.
    data->overflow = m.x == BMM150_OVERFLOW_OUTPUT || m.y == BMM150_OVERFLOW_OUTPUT ||
                     m.z == BMM150_OVERFLOW_OUTPUT;
    data->x = m.x;
    data->y = m.y;
    data->z = m.z;
    return ESP_OK;
}

esp_err_t tr_bmm150_self_test(bool *normal_ok, bool *advanced_ok)
{
    ESP_RETURN_ON_FALSE(ready, ESP_ERR_INVALID_STATE, TAG, "not set up");
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = manual_mode();
    if (err == ESP_OK) {
        *normal_ok = bmm150_perform_self_test(BMM150_SELF_TEST_NORMAL, &bmm) == BMM150_OK;
        *advanced_ok = bmm150_perform_self_test(BMM150_SELF_TEST_ADVANCED, &bmm) == BMM150_OK;
        err = setup(); // the advanced test ends with a soft reset
    }
    xSemaphoreGive(lock);
    return err;
}
