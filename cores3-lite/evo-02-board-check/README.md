# 02-check

Checks every part of the CoreS3 Lite. The Lite has the same chips on the same pins as the CoreS3 in StackChan's head, but no body, so this app uses the shared [tr_board](../../components/tr_board) as it is. It does not use [tr_web](../../components/tr_web): that page is StackChan's (head, servos, side LEDs, head touch). The Lite has its own page in `web.c` and `panel.html`, with only the parts it has. Updates over Wi-Fi as in [01-ota](../evo-01-ota).

| | |
| --- | --- |
| Screen | Color bars at boot. Touch the screen and a red dot follows your finger, with its x and y. After 3 s with no finger the dots go away |
| `GET /app` | The page, in three groups. **Sensors:** motion, touch (the last one), light, distance, camera, microphones, clock, power key, temperature. **Actuators:** screen (a dimmer for the backlight), speaker, port A 5 V, energy. **Power and system:** battery, Wi-Fi and firmware, I2C, the token. In the look of M5Stack's factory demo (colors from `m5stack/cores3-lite/ui-kit.md`) |
| `GET /api/state` | The page's data as JSON |
| `POST /test/screen?bright=50` | Token needed. The backlight, 1 to 100 % (the page's dimmer) |
| `POST /test/power?...` | Token needed. `screen`, `cam`, `audio`, `port` = `on` or `off`; `mode` = `low` (CPU 80 MHz, light sleep when idle) or `normal` (240 MHz); `sleep=<5..3600>` deep sleep, then a restart; `off=1` the AXP2101 turns the board off (the left button turns it on) |
| `GET /i2c` | The chips on the internal bus and on port A |
| `GET /camera.jpg` | Token needed. One 320 × 240 picture |
| `GET /test/mic` | 1 s from the ES7210's four inputs: level and peak of each |
| `GET /test/mic.wav?s=2` | Token needed. MIC1 and MIC2 as a stereo WAV at 16 kHz, 1 to 5 s |
| `POST /test/tone?hz=1000&ms=1000&vol=60` | Token needed. Plays a tone and records it at the same time, and gives the tone's level in each input against the silence before it. If the microphones hear it, the speaker works |
| `GET /test/clock` | The BM8563 read twice, 1.1 s apart: running or not, set or not |
| `POST /test/clock?unix=<seconds>` | Token needed. Sets the BM8563 (UTC) and the system clock. At boot the system clock is set from the BM8563 when it is set |
| `GET /test/key` | Presses of the power key since boot (AXP2101 0x49: short and long) |
| `GET /test/lux` | The LTR553's two channels and lux (Lite-On's formula with the gain and time read from the chip) |

`test.c` has the screen and audio tests, and keeps the last touch. `parts.c` has the clock, key and lux; it uses its own I2C handles at 400 kHz and reads each block in one transfer. `power.c` has the power control, and `web.c` the page. The page asks for the update token for the camera, the recording, the tone and the clock, and keeps it in the browser only. A picture or a recording is private, so it needs the token too. The page gets them with `fetch` and the `X-Token` header.

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-02-board-check
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-02-board-check/build/check.bin http://cores3-lite.local/update
```

Build settings (tested on the board): CPU at 240 MHz, PSRAM at 80 MHz, an 8 KB camera DMA buffer and `-Os`. The camera JPEG went from 170 ms to 81 ms. `-O2` made the app 73 KB bigger and was no faster. Without tr_web the app is 1,035 KB.

## On our board (2026-11-29)

| Part | Result |
| --- | --- |
| I2C | All 10 chips answer: GC0308, LTR553, AXP2101, AW88298, FT6336, ES7210, BM8563, AW9523, BMI270, and the VL53L1X on port A. The BMM150 compass is on the BMI270's own bus, so it is not in the list |
| Screen | ILI9342E (from the touch firmware ID 0x12). Color bars and text look right |
| Touch | The dot follows the finger |
| Motion | z = +1.00 g lying flat, gyro under 0.5 deg/s |
| Power chip | Battery 100 %, 4.11 V. USB 5.13 V |
| Camera | A good 320 × 240 picture: 81 ms per JPEG |
| Distance (ToF4M) | 183 to 195 mm to a wall. Under 40 mm it says "too close" |
| Microphones | Quiet room: -52 to -71 dBFS |
| Speaker | A 1 kHz tone at volume 60 came back 79 to 89 dB over the silence in inputs 1 to 3. Input 4 does not hear it |
| Clock | Set from the Mac. It kept the time with the board off |
| Power key | One short press counted |
| Light | 0.9 to 1.7 lux in a dark room (CH0 1-2, CH1 3-4) |
| Backlight | The dimmer sets it (40 % read back from the board) |
| Power control | Screen, camera, audio and port A off and on again. With them off, the camera answers 503 and the audio tests an error. In low power mode the page still answers in 34 to 43 ms. Deep sleep for 30 s: back after about 32 s, "wake from deep sleep". `off=1` not tried (it needs the button to come back). The AXP2101 has no battery current reading, so we cannot say what each step saves |
| Compass | **Taken out of this firmware**: the Lite's magnets saturate it. See below |

Not tested: the microSD (no driver yet).

## The compass, and why it is not here

The BMM150 sits in a steady field of about 1.5 mT, 30 times the Earth's: X about +400 µT, Y and often X at overflow, Z stuck at -2047 µT. No calibration can give a heading from a saturated axis, so this app no longer reads the compass. We checked, with Bosch's own driver:

- **The bus and the chip work.** 600 chip ID reads with no error, the trim registers read the same twice, and the normal self-test passes. The advanced self-test fails, because Z is already at the end of its range.
- **It is not a current on the board.** Turning off the amplifier, port A's 5 V boost, the screen, the camera and the charger did not change Y or Z.
- **M5Stack's factory demo** (V0.15, flashed back from our backup) shows the same: its compass line stays still when the board turns.
- **It is the magnets.** The Lite holds its back plate with magnets. M5Stack's 3D files of the Lite ([M5_Hardware](https://github.com/m5stack/M5_Hardware/tree/master/Products/K128-Lite_CoreS3-Lite/Structures)) show four pockets in that plate, which is fixed with the four M3 screws and also holds the battery. The [CoreS3 Lite docs](https://docs.m5stack.com/en/core/CoreS3-Lite) have a section "BMM150 Magnetic Interference": magnets may give abnormal readings, so remove them. The store page lists the compass with no warning. On 2026-11-29 we found no issue or forum thread about it.

The driver and the whole diagnosis moved to [tr_bmm150](../../components/tr_bmm150), for the boards whose compass works (or a Lite with its magnets taken out). With the magnets out, add it back here: `tr_bmm150_init()` after `tr_sensors_init()`, then `tr_bmm150_read()`.
