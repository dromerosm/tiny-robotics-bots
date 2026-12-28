# CoreS3 Lite

A CoreS3 with a smaller battery and a magnetic back cover. StackChan's head holds a StackChan Core, which has the specs of a CoreS3, so this board is close to it. It is not part of either robot. We use it on the desk in place of the robot's head, to test StackChan firmware while the robot keeps doing its job.

Ordered on 2026-11-15. It has arrived. We first connected it over USB on 2026-11-29: an ESP32-S3 (revision v0.2) with 16 MB of flash, running M5Stack's factory demo (CoreS3 UserDemo). The factory flash is backed up and checked against the chip. Since then it ran our test firmware ([`evo-02-board-check`](../evo-02-board-check), with its own page at `http://cores3-lite.local/app`). Since 2026-11-30 it runs [`evo-03-apps`](../evo-03-apps): a menu of icons on the screen with Status, Wi-Fi scan, Photocall (a slideshow of five photos and a photo booth with the camera) and Talk (a spoken conversation, as StackChan: gpt-live-1.1, with gpt-6-luna for searches). The photos live in their own flash partition and go over Wi-Fi, never into git. Status has a second page, Sensors: a bubble level, pitch, roll and pan, light, and the proximity sensor (the LTR553 next to the camera). Since 2026-11-30 the apps draw all their text in Inter, with smooth edges, instead of the old 5x7 pixel font. Since 2026-12-03 it runs [`evo-04-talk`](../evo-04-talk): talking is the main job, with an animated knight, a choice of voice and today's date in every talk. Photos is a slideshow only, and Status, the voice, the Wi-Fi scan and the sensors are in Settings, behind a gear. Since 2026-12-06 it runs [`evo-05-ap`](../evo-05-ap): a Wi-Fi access point for a lab, with one security profile at a time (open, OWE, WPA, WPA2, WPA2/WPA3 or WPA3-SAE). Its security tests from the lab are in [evo-05-ap-security-tests.md](evo-05-ap-security-tests.md). Every part works except the compass, and the microSD is not tested yet.

- Docs: https://docs.m5stack.com/en/core/CoreS3-Lite
- Store: https://shop.m5stack.com/products/m5stack-cores3-lite-esp32s3-iot-dev-kit
- Notes on the StackChan Core: [stackchan-core.md](../../stackchan/docs/stackchan-core.md)

## Specs

From the official M5Stack docs.

| Part | Value |
| --- | --- |
| SoC | ESP32-S3, Xtensa LX7 dual core, 240 MHz |
| Flash / PSRAM | 16 MB / 8 MB |
| Wireless | 2.4 GHz Wi-Fi |
| Screen | 2.0" 320×240 capacitive touch IPS (ILI9342C / ILI9342E) |
| Camera | GC0308, 0.3 MP |
| Proximity and light | LTR-553ALS-WA |
| IMU | BMI270 (6-axis) + BMM150 magnetometer |
| Audio | AW88298 I2S amp with 1 W speaker, ES7210 codec with two microphones |
| Power | AXP2101 PMU, AW9523B IO expander, 200 mAh battery |
| Other | BM8563 RTC, microSD, USB-C with OTG and serial/JTAG, Port A (G2, G1), M5-Bus |
| Size / weight | 54.0 × 54.0 × 16.5 mm / 54.0 g |

## Against the other CoreS3 models

| | CoreS3 Lite | CoreS3 | CoreS3 SE |
| --- | --- | --- | --- |
| Camera, proximity sensor, IMU, compass | Yes | Yes | No |
| Battery | 200 mAh | 500 mAh | None |
| Back cover | Magnetic | Base DIN | None |

## Notes

- **Our firmware:** the chips and pins are the same as on the CoreS3, so `tr_board` should work as it is. This is not tested.
- **No StackChan body:** no servos, head touch, side LEDs or NFC. The battery line of our status page reads a chip in the body, so it shows nothing here.
- **Look and feel:** the colors, layout, icons and sounds of the factory demo are noted outside this repo, for when we make our own screens. The icons belong to M5Stack, so they are not in this repo.
- **Download mode:** hold the bottom reset button until the green LED lights, then let go.
- **Screen:** units made from 2026-08-07 have the ILI9342E. `tr_lcd` already handles both.
- **Magnets:** the back cover is magnetic, and magnets near the BMM150 give wrong readings. The case has magnets too (the board sticks to metal with the cover off), next to the BMM150. On our unit the compass is saturated even without the cover (about 1.5 mT, the Y axis at overflow), and M5Stack's factory demo shows the same. The bus and the chip pass their checks, so this is the design. Do not plan on the compass of a CoreS3 Lite. M5Stack's docs say the same in "BMM150 Magnetic Interference": magnets give abnormal readings, so remove them. M5Stack's 3D files show the magnet pockets in the back plate (held by the four M3 screws, with the battery). The compass is out of our Lite firmware; its driver is kept for the other boards in bots `components/tr_bmm150`.
- **Battery:** 200 mAh is little. Plan for USB power.
- **Motion sensor, no interrupt:** in M5Stack's schematic the two interrupt pins of the motion sensor have no connection, so the BMI270 cannot wake the chip. Use the sensor's own queue (FIFO) and read it now and then: [07-kitchen](../evo-07-kitchen) reads it once a second on battery.
- **Motion sensor, the queue and power saving:** with the BMI270 in advanced power save, our unit gave the same queue entries again (2026-12-28). At 50 readings a second, the rate looked like 124 to 193. Turn power saving off for the read (register 0x7C = 0x02), then on again (0x03).
- **Touch interrupt:** the touch chip's interrupt line goes to the port expander (AW9523, port 1 pin 2). On our unit that input read 0 in every mode of the touch chip that we tried, so we could not use it to wake the chip. 07-kitchen reads the touch every 100 ms while asleep.
