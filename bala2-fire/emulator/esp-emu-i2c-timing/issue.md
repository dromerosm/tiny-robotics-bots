Posted as https://github.com/espressif/esp-emulator/issues/84 on 2026-11-27. The app in this folder is the reproducer (build it outside this folder, or add `build-*/` to `.gitignore` first).

---

**Title:** ESP32: I2C to a virtual part runs about 30 times too slow (the SDA filter register is read as a clock divider)

**What happens**

On the classic ESP32, an I2C transfer to a virtual part takes about 30 times longer in emulated time than on a real chip. With `i2c_master` at 400 kHz and the usual `glitch_ignore_cnt = 7`, a 14-byte read takes 10.2 ms. On a real bus it takes about 340 µs, and on the ESP32-S3 in esp-emu it takes 380 µs.

Firmware with a short driver timeout then fails. With a 5 ms timeout, the driver gives up in the middle of the read, resets the controller and sets up its pins again. esp-emu logs `the device answering this port changed with a transfer in flight; it is dropped`, and the next transfer often fails too (`ESP_ERR_INVALID_RESPONSE`), even with a 100 ms timeout.

The built-in `--i2c-dev` device is fast on both chips (about 56 µs at any length). So it seems to happen only when a part answers.

**Likely cause**

The slowdown follows the I2C glitch filter setting, not the bus speed:

| `glitch_ignore_cnt` | ESP32 register at offset 0x54 | That value read as `sclk_div_num` + 1 | 14-byte read at 400 kHz |
| --- | --- | --- | --- |
| 7 (the usual value) | 0x0F | 16 | 10223 µs |
| 3 | 0x0B | 12 | 7844 µs |
| 1 | 0x09 | 10 | 6581 µs |
| 0 (filter off) | 0x00 | 1 | 706 µs |

The times go as 1.55 : 1.19 : 1, and the dividers as 1.6 : 1.2 : 1.

On the ESP32-S3, offset 0x54 of the I2C block is `I2C_CLK_CONF_REG`, and its bits 7:0 are `sclk_div_num`, the clock divider. On the ESP32, offset 0x54 is `I2C_SDA_FILTER_CFG_REG`: bits 2:0 are the filter threshold and bit 3 enables it. `i2c_ll_master_set_filter()` writes the threshold and the enable bit there, so `glitch_ignore_cnt = 7` gives 0x0F. It looks like the ESP32 model takes its bit time from this register as if it were the S3's divider.

With the filter off (divider 1), the read still takes 706 µs, about twice the real time. That fits a 40 MHz source clock (the S3's XTAL) where the ESP32 uses the 80 MHz APB clock: `I2C_CLK_SRC_DEFAULT` is `SOC_MOD_CLK_APB` on the ESP32, and `i2c_ll_master_cal_bus_clk()` gives `scl_low` and `scl_high` in APB cycles (100 + 100 at 400 kHz, so 2.5 µs a bit). 16 × 2 = 32, close to the 30 times we measure.

We cannot see the emulator's source, so this comes from the measurements only.

**Proposed fix**

In the ESP32 I2C model:

1. Do not read a clock divider at offset 0x54. The ESP32's I2C has no divider, and offset 0x54 is the SDA filter configuration.
2. Count `I2C_SCL_LOW_PERIOD_REG`, `I2C_SCL_HIGH_PERIOD_REG` and the other timing registers in APB cycles (80 MHz with the default clock), not in 40 MHz XTAL cycles.

A regression check could run the app below, or `test_apps/i2c_sensor`, on the ESP32 with `glitch_ignore_cnt = 7` and expect a 6-byte read at 400 kHz to take well under 1 ms.

Separately, after a driver timeout drops a transfer, the next transfer also fails once. It may help to clear the dropped transfer's state when the controller is reset, so the next one starts clean.

**Workaround until then**

Set `glitch_ignore_cnt = 0`. Transfers are then about 2 times too slow, not 30 times. Or use longer driver timeouts.

**Steps**

1. Build the app below for `esp32` and for `esp32s3` (ESP-IDF v6.1, `CONFIG_FREERTOS_HZ=1000`) and make merged images (`idf.py merge-bin`). Add `-DGLITCH=N` to the build to change `glitch_ignore_cnt`.
2. Take `sht31.wasm` from the 1.3.0 release (`esp-emu-1.3.0-wasm/www/sht31.wasm`) and put it next to these board files.

   `board-esp32.json`:
   ```json
   { "parts": { "sensor": { "module": "sht31.wasm", "pins": { "SDA": 21, "SCL": 22 } } } }
   ```
   `board-esp32s3.json`:
   ```json
   { "parts": { "sensor": { "module": "sht31.wasm", "pins": { "SDA": 5, "SCL": 6 } } } }
   ```
3. Run:
   ```
   esp-emu --chip esp32 --firmware build-esp32/merged-binary.bin --cosim-board board-esp32.json
   esp-emu --chip esp32s3 --firmware build-esp32s3/merged-binary.bin --cosim-board board-esp32s3.json
   ```

The app asks the SHT31 for a single-shot measurement (`0x2400`), waits 20 ms, and reads 1, 6 or 14 bytes with `i2c_master_receive` (the part sends 0xFF after its 6 bytes). It times each read with `esp_timer`, once with a 100 ms timeout and once with 5 ms, at 100 kHz and at 400 kHz.

`main/CMakeLists.txt`:
```cmake
idf_component_register(SRCS "main.c" PRIV_REQUIRES esp_driver_i2c esp_timer)
if(DEFINED GLITCH)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE GLITCH=${GLITCH})
endif()
```

`main/main.c`:
```c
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
    printf("I2C_TIMING: %u Hz, read %2d bytes, timeout %3d ms: %6lld us, %s",
           hz, len, timeout_ms, us, esp_err_to_name(err));
    for (int i = 0; err == ESP_OK && i < len; i++) printf(" %02x", b[i]);
    printf("\n");
}

void app_main(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = 0, .sda_io_num = SDA, .scl_io_num = SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = GLITCH,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    const unsigned speeds[] = {100000, 400000};
    for (int s = 0; s < 2; s++) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x44, .scl_speed_hz = speeds[s],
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
```

**Log, ESP32, `glitch_ignore_cnt = 7`**

```
I2C_TIMING: 100000 Hz, read  1 bytes, timeout 100 ms:   6031 us, ESP_OK 62
I2C_TIMING: 100000 Hz, read  1 bytes, timeout   5 ms:   6030 us, ESP_OK 62
I2C_TIMING: 100000 Hz, read  6 bytes, timeout 100 ms:  20204 us, ESP_OK 62 be ad 73 33 01
[WARN  i2c] the device answering this port changed with a transfer in flight; it is dropped
E (186) i2c.master: I2C software timeout
I2C_TIMING: 100000 Hz, read  6 bytes, timeout   5 ms:   5057 us, ESP_ERR_INVALID_RESPONSE
I2C_TIMING: 100000 Hz, read 14 bytes, timeout 100 ms:   3507 us, ESP_ERR_INVALID_RESPONSE
[WARN  i2c] the device answering this port changed with a transfer in flight; it is dropped
E (243) i2c.master: I2C software timeout
I2C_TIMING: 100000 Hz, read 14 bytes, timeout   5 ms:   5056 us, ESP_ERR_INVALID_RESPONSE
I2C_TIMING: 400000 Hz, read  1 bytes, timeout 100 ms:   1622 us, ESP_ERR_INVALID_RESPONSE
I2C_TIMING: 400000 Hz, read  1 bytes, timeout   5 ms:   1467 us, ESP_OK 62
I2C_TIMING: 400000 Hz, read  6 bytes, timeout 100 ms:   4837 us, ESP_OK 62 be ad 73 33 01
I2C_TIMING: 400000 Hz, read  6 bytes, timeout   5 ms:   4837 us, ESP_OK 62 be ad 73 33 01
I2C_TIMING: 400000 Hz, read 14 bytes, timeout 100 ms:  10223 us, ESP_OK 62 be ad 73 33 01 ff ff ff ff ff ff ff ff
E (400) i2c.master: I2C software timeout
I2C_TIMING: 400000 Hz, read 14 bytes, timeout   5 ms:   5056 us, ESP_ERR_INVALID_RESPONSE
I2C_TIMING: done
```

The 1-byte read at 100 kHz passes with a 5 ms timeout even though it takes 6 ms. We think the driver only checks the timeout between its interrupt steps.

**Log, ESP32, `glitch_ignore_cnt = 0`** (100 ms lines; no timeouts)

```
I2C_TIMING: 100000 Hz, read  1 bytes, timeout 100 ms:    425 us, ESP_OK 62
I2C_TIMING: 100000 Hz, read  6 bytes, timeout 100 ms:   1320 us, ESP_OK 62 be ad 73 33 01
I2C_TIMING: 100000 Hz, read 14 bytes, timeout 100 ms:   2748 us, ESP_OK 62 be ad 73 33 01 ff ff ff ff ff ff ff ff
I2C_TIMING: 400000 Hz, read  1 bytes, timeout 100 ms:    138 us, ESP_OK 62
I2C_TIMING: 400000 Hz, read  6 bytes, timeout 100 ms:    360 us, ESP_OK 62 be ad 73 33 01
I2C_TIMING: 400000 Hz, read 14 bytes, timeout 100 ms:    706 us, ESP_OK 62 be ad 73 33 01 ff ff ff ff ff ff ff ff
```

**Log, ESP32-S3, `glitch_ignore_cnt = 7`** (same app and part; the 5 ms lines are the same and all pass)

```
I2C_TIMING: 100000 Hz, read  1 bytes, timeout 100 ms:    236 us, ESP_OK 62
I2C_TIMING: 100000 Hz, read  6 bytes, timeout 100 ms:    688 us, ESP_OK 62 be ad 73 33 01
I2C_TIMING: 100000 Hz, read 14 bytes, timeout 100 ms:   1408 us, ESP_OK 62 be ad 73 33 01 ff ff ff ff ff ff ff ff
I2C_TIMING: 400000 Hz, read  1 bytes, timeout 100 ms:     86 us, ESP_OK 62
I2C_TIMING: 400000 Hz, read  6 bytes, timeout 100 ms:    200 us, ESP_OK 62 be ad 73 33 01
I2C_TIMING: 400000 Hz, read 14 bytes, timeout 100 ms:    380 us, ESP_OK 62 be ad 73 33 01 ff ff ff ff ff ff ff ff
```

| Read at 400 kHz | Real bus (address and data, 9 bits a byte) | ESP32-S3 | ESP32, filter off | ESP32, filter 7 |
| --- | --- | --- | --- | --- |
| 6 bytes | about 160 µs | 200 µs | 360 µs | 4837 µs |
| 14 bytes | about 340 µs | 380 µs | 706 µs | 10223 µs |

**What we checked**

- In the `--cosim-log`, the part answers each piece in the same emulated nanosecond as the request. A split read comes as `read_len: 13` and then a `continues` piece with `read_len: 1`, as the docs say. The time passes between the two pieces, while the controller clocks the bytes.
- Another part (a register-file part at 0x68) gives the same times. It also answers at once.
- It does not depend on the rest of the firmware. A bare app does the same with or without power management, on core 0 or core 1, with or without more devices on the bus, and with or without a NACKed probe first.
- The time scales with the bus speed (about 4.2 times longer at 100 kHz than at 400 kHz) and with the filter value, as in the table above.
- `test_apps/i2c_sensor` passes on the ESP32 because it uses 100 ms timeouts and 6-byte reads (about 20 ms at 100 kHz).

**Versions**

- esp-emu 1.3.0, `esp-emu-1.3.0-aarch64-apple-darwin`
- ESP-IDF v6.1 (`espressif/idf:v6.1` Docker image)
- `sht31.wasm` from the esp-emu 1.3.0 WASM release, SHA-256 `40ddcaccc54313d8684d698f443be86ac64855538611351757b3443d128914d2`
