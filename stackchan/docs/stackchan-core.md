# StackChan Core

StackChan Core (SKU C156) is the main controller of **StackChan**. It sits in the head of the robot. The chip, screen, camera, sound and most sensors are in it. The robot body adds the servos, battery, LEDs, IR, touch panel and NFC.

M5Stack sells it on its own as a replacement for the robot's controller. Its specs are those of the CoreS3, and the StackChan docs send you to the CoreS3 page for the details, such as the pin map.

- Docs: https://docs.m5stack.com/en/core/StackChan_Core
- Store: https://shop.m5stack.com/products/stackchan-core-esp32-s3
- CoreS3 docs (pin map): https://docs.m5stack.com/en/core/CoreS3
- StackChan docs: https://docs.m5stack.com/en/StackChan

## Specs

From the official M5Stack docs.

| Part | Value |
| --- | --- |
| SoC | ESP32-S3, Xtensa LX7 dual core, 240 MHz |
| Flash / PSRAM | 16 MB / 8 MB (quad) |
| Wireless | 2.4 GHz Wi-Fi and Bluetooth LE |
| Screen | 2.0" 320×240 capacitive touch IPS (ILI9342C / ILI9342E) |
| Camera | GC0308, 0.3 MP |
| Proximity and light | LTR-553ALS-WA |
| IMU | BMI270 (6-axis) + BMM150 magnetometer |
| Audio | AW88298 I2S amp with 1 W speaker, ES7210 codec with two microphones |
| Power | AXP2101 PMU |
| Other | BM8563 RTC, microSD, USB-C with OTG and CDC, power and reset buttons |
| Size / weight | 54.0 × 54.0 × 15.5 mm / 40.6 g |

## Notes

- **Download mode:** hold RESET for 3 seconds until the green LED turns on, then let go.
- **Screen:** units made from 2026-08-07 have the ILI9342E in place of the ILI9342C. It needs M5GFX 0.2.27 or later.
- **Magnets:** magnets near the BMM150 give wrong readings.
- **Emulator:** the ESP32-S3 emulator on the site runs firmware built for this board (see `stackchan/emulator/`). Its virtual part is still called `cores3`.
- **StackChan app:** it only connects to original StackChan cores: the one in the robot, the one in the Remote Controller Kit, and this replacement. It does not connect to a plain CoreS3, CoreS3 SE or CoreS3 Lite.
