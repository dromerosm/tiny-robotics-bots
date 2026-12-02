# M5Stack Fire

M5Stack Fire is the main controller of **BALA2 Fire**. It sits on top of the BALA2 motor base. The base has its own controller (STM32F030), two N20 encoder motors, a 1200 mAh battery and 8 servo channels.

- Docs: https://docs.m5stack.com/en/core/Fire
- Store: https://shop.m5stack.com/products/m5stack-fire-iot-development-kit-psram-v2-6 (EOL: not sold on its own any more; it comes in the BALA2 Fire kit)
- BALA2 Fire docs: https://docs.m5stack.com/en/app/Bala2-Fire

## Specs

From the official M5Stack docs.

| Part | Value |
| --- | --- |
| SoC | ESP32-D0WDQ6, Xtensa LX6 dual core, 240 MHz, 520 KB SRAM |
| Flash / PSRAM | 16 MB / 8 MB (quad) |
| Wireless | 2.4 GHz Wi-Fi. Bluetooth LE also works on our unit (tested on 2026-11-12, see the [evo-06-balance README](../evo-06-balance/README.md), test 25) |
| Screen | 2" 320×240 IPS (ILI9342C) |
| IMU | MPU6886 (6-axis) + BMM150 magnetometer (older units: SH200Q) |
| Audio | 1 W speaker, BSE3729 analog MEMS microphone |
| Other | 10 SK6812 RGB LEDs (M5GO base), 3 buttons, microSD (up to 16 GB), IP5306 power chip at I2C 0x75 |
| Ports | USB-C, Grove A (I2C); the M5GO base adds B (GPIO) and C (UART) |
| Size / weight | 54.0 × 54.0 × 28.6 mm / 62.6 g |

## Notes

- **PSRAM pins:** GPIO 16 and 17 go to the PSRAM. Do not use them for other modules.
- **Power:** one click on the red button turns it on, a quick double click turns it off. It stays on while USB is connected.
- **LEDs:** a normal Fire has 10 SK6812 LEDs in its base, on GPIO 15. Our BALA2 Fire does not: the BALA2 base takes that place. We drove GPIO 15 and nothing lit (2026-11-12). The two small green LEDs on the lower part of the robot belong to the BALA2 base, and our firmware cannot change them.
- **Magnets:** the Fire has a magnetic back. Magnets near the BMM150 give wrong readings.
- **Emulator:** the original ESP32 runs in Espressif QEMU (see `bala2-fire/emulator/`), not in the ESP32-S3 emulator.
