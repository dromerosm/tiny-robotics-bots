// tr_bmm150: the BMM150 compass behind a BMI270, as on the M5Stack CoreS3.
//
// The BMM150 is not on the main I2C bus: it hangs off the BMI270's AUX bus,
// and the BMI270 reads it. This component sets up that bus (pull-ups, manual
// and automatic reads) and uses Bosch's own BMM150 driver (bmm150/, BSD-3) for
// the setup, the self-tests and the trim correction.
//
// Call it after the BMI270 has its config file (tr_board's tr_sensors_init
// does that). Not used by any example yet; see README.md for why the CoreS3
// Lite does not use it.
#pragma once

#include <stdbool.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Set up the AUX bus and the BMM150: normal mode, regular preset (9 x/y and
// 15 z repetitions), and the BMI270 reading 8 data bytes by itself. bus is the
// bus the BMI270 is on (0x69). ESP_ERR_NOT_FOUND: no BMM150 (chip ID not 0x32).
esp_err_t tr_bmm150_init(i2c_master_bus_handle_t bus);

typedef struct {
    float x, y, z; // uT, with Bosch's trim correction
    bool overflow; // an axis was out of range: the values mean nothing
} tr_bmm150_data_t;

// The last measure the BMI270 read. If something turned the BMI270's AUX
// off (tr_board's sleep writes PWR_CTRL = 0x0E on wake), it turns it back on.
esp_err_t tr_bmm150_read(tr_bmm150_data_t *data);

// Bosch's self-tests. normal: each axis' sensor has no open or short circuit.
// advanced: a coil makes a known field and Z must see 180 to 240 uT of
// difference; it fails when a magnet nearby saturates the sensor. Both end
// with the sensor set up again as tr_bmm150_init leaves it.
esp_err_t tr_bmm150_self_test(bool *normal_ok, bool *advanced_ok);

#ifdef __cplusplus
}
#endif
