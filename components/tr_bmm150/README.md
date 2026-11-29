# tr_bmm150

The BMM150 compass behind a BMI270, as on the M5Stack CoreS3, CoreS3 Lite and the StackChan Core. The BMM150 is not on the main I2C bus: it hangs off the BMI270's AUX bus, and the BMI270 reads it. This component sets up that bus and uses Bosch's own BMM150 driver for the setup, the self-tests and the trim correction.

No example uses it yet. It was written for the CoreS3 Lite, whose magnets saturate the compass (see below), so it is kept here for the other boards.

## Use it

```c
#include "tr_board.h"
#include "tr_bmm150.h"

tr_sensors_init();                     // loads the BMI270's config file first
i2c_master_bus_handle_t bus;
tr_board_i2c(&bus);
ESP_ERROR_CHECK(tr_bmm150_init(bus));

tr_bmm150_data_t m;
if (tr_bmm150_read(&m) == ESP_OK && !m.overflow) {
    printf("%.0f %.0f %.0f uT\n", m.x, m.y, m.z);
}

bool normal, advanced;
tr_bmm150_self_test(&normal, &advanced); // advanced fails when a magnet saturates it
```

Add `tr_bmm150` to `PRIV_REQUIRES`. It needs only ESP-IDF's I2C driver, so it builds for any chip.

## How it works

- **AUX pull-ups:** the BMI270's `AUX_IF_TRIM` (`0x68`) = `0x03`, 2 kΩ, as M5Stack's factory demo sets them (Bosch BMI270 API). With no pull-ups every read is wrong.
- **Setup in manual mode:** `IF_CONF` = `0x20` (AUX on), power save off, `PWR_CTRL` = `0x0E` (AUX sensor off while we set it up), `AUX_IF_CONF` = `0x80`, `AUX_DEV_ID` = `0x10 << 1`. Bosch's driver then talks to the BMM150 through manual reads and writes (bursts of 2, 6 or 8 bytes, so a data read is one snapshot).
- **Bosch's setup:** `bmm150_init` (power bit, chip ID `0x32`, trim registers), the regular preset (9 x/y and 15 z repetitions), normal mode.
- **Automatic reads:** `AUX_IF_CONF` = `0x0F` (8 bytes, no FCU write), read address `0x42`, 100 Hz, `PWR_CTRL` = `0x0F`. The BMI270 then keeps the last 8 bytes in `0x04`-`0x0B`, and `tr_bmm150_read` corrects them with the trim values (`bmm150_aux_mag_data`).
- **tr_board's sleep** writes `PWR_CTRL` = `0x0E` on wake, which turns the AUX off and freezes the data. `tr_bmm150_read` turns it back on.

`bmm150/` is Bosch's [BMM150 SensorAPI](https://github.com/boschsensortec/BMM150_SensorAPI) (BSD-3-Clause), unchanged, from the commit in `bmm150/SOURCE.txt`. Its own `.clang-format` turns formatting off, so it stays the same as Bosch's.

## On the CoreS3 Lite (2026-11-29)

It does not work there: the Lite's magnets saturate the sensor. What we measured on our unit:

| Check | Result | What it means |
| --- | --- | --- |
| 200 chip ID reads with 2k, 10k and 40k pull-ups | 0 errors each. With no pull-ups, all 200 wrong | The AUX bus works |
| Trim registers, read twice | The same, with normal values (x2/y2 27, z1 23103, z2 728, xy1 29, xy2 -3, xyz1 6578) | Long reads work too |
| `bmm150_init` | Pass, chip ID 0x32 | |
| Normal self-test | Pass | The X, Y and Z sensors have no open or short circuit |
| Advanced self-test | Fail | Z cannot see the test coil's field: it is at the end of its range |
| Measures with the trim correction | X about 400 µT or overflow, Y overflow, Z -2047 µT every time | A steady field of about 1.5 mT, past the sensor's range (±1300 µT on X and Y, ±2500 µT on Z) |
| Amplifier, port A boost, screen, camera and charger off | Y and Z did not change | Not a current on the board |
| M5Stack's factory demo | Its compass line stays still when the board turns | Not our code |

The Lite holds its back plate with magnets. M5Stack's 3D files ([M5_Hardware](https://github.com/m5stack/M5_Hardware/tree/master/Products/K128-Lite_CoreS3-Lite/Structures)) show four pockets in that plate, which is fixed with the four M3 screws and also holds the battery. The [CoreS3 Lite docs](https://docs.m5stack.com/en/core/CoreS3-Lite) say, under "BMM150 Magnetic Interference", that magnets may give abnormal readings and to remove them. A hard-iron calibration cannot help: it subtracts an offset, but it cannot bring back a saturated axis. With the magnets taken out, try again. `tr_bmm150_self_test` is the quick check: the advanced test passes only when the sensor is not saturated.

Some things made no difference, so nobody has to try them again. We tried the FCU write on and off (`AUX_IF_CONF` `0x4F` or `0x0F`). We read the BMM150's registers by hand instead of the BMI270's copy. And we tried the other pull-up values.
