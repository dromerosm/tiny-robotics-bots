# 02-check

Checks every part of the CoreS3 Lite with the shared StackChan code (tr_board, tr_web). The Lite has the same chips on the same pins as the CoreS3 in StackChan's head, but no body. Updates over Wi-Fi as in [01-ota](../01-ota).

| | |
| --- | --- |
| Screen | Color bars at boot. Touch the screen and a red dot follows your finger, with its x and y. After 3 s with no finger the dots go away |
| `GET /i2c` | The chips on the internal bus and on port A |
| `GET /sensors` | Motion, clock, power chip, light, distance (port A), touch, chip temperature |
| `GET /camera.jpg` | One 320 × 240 picture |
| `GET /test/mic` | 1 s from the ES7210's four inputs: level and peak of each |
| `GET /test/mic.wav?s=2` | MIC1 and MIC2 as a stereo WAV at 16 kHz, 1 to 5 s |
| `POST /test/tone?hz=1000&ms=1000&vol=60` | Token needed. Plays a tone and records it at the same time, and gives the tone's level in each input against the silence before it. If the microphones hear it, the speaker works |
| `GET /test/compass` | The BMM150, through the BMI270's AUX bus: x, y, z in µT (raw, no Bosch trim correction), the field and a heading, plus the raw registers |
| `GET /test/compass?off=spk,boost,lcd,cam,chg` | Turns parts with a current off first (`on=` turns them back on), then reads: the amplifier, port A's 5 V boost, the screen, the camera and the charger |
| `GET /test/compass?diag=1` | Checks the AUX bus and the BMM150 with Bosch's own driver: 200 chip ID reads per pull-up setting, the trim registers read twice, the normal and advanced self-tests, and five measures with the trim correction |
| `GET /test/clock` | The BM8563 read twice, 1.1 s apart: running or not, set or not |
| `POST /test/clock?unix=<seconds>` | Token needed. Sets the BM8563 (UTC) and the system clock. At boot the system clock is set from the BM8563 when it is set |
| `GET /test/key` | Presses of the power key since boot (AXP2101 0x49: short and long) |
| `GET /test/lux` | The LTR553's two channels and lux (Lite-On's formula with the gain and time read from the chip) |

`test.c` has the screen and audio tests, `parts.c` the compass, clock, key and lux. `bmm150/` is Bosch's BMM150 SensorAPI (BSD-3-Clause), unchanged, from the commit in `bmm150/SOURCE.txt`. Its own `.clang-format` turns formatting off, so it stays the same as Bosch's. `parts.c` uses its own I2C handles at 400 kHz and reads each block in one transfer.

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh examples/cores3-lite/02-check
curl -m 300 -H "X-Token: <token>" --data-binary @examples/cores3-lite/02-check/build/check.bin http://cores3-lite.local/update
```

## On our board (2026-11-29)

| Part | Result |
| --- | --- |
| I2C | All 10 chips answer: GC0308, LTR553, AXP2101, AW88298, FT6336, ES7210, BM8563, AW9523, BMI270, and the VL53L1X on port A. The BMM150 compass is on the BMI270's own bus, so it is not in the list |
| Screen | ILI9342E (from the touch firmware ID 0x12). Color bars and text look right |
| Touch | The dot follows the finger |
| Motion | z = +1.00 g lying flat, gyro under 0.5 deg/s |
| Power chip | Battery 100 %, 4.11 V. USB 5.13 V |
| Light and proximity | They answer (a dark room: 3 raw) |
| Camera | A good 320 × 240 picture: 81 ms per JPEG with the build settings below (170 ms before) |
| Distance (ToF4M) | 183 to 195 mm to a wall. It read 0 mm while something was very close to it |
| Microphones | Quiet room: -52 to -60 dBFS |
| Speaker | A 1 kHz tone at volume 60 came back 79 to 89 dB over the silence in inputs 1 to 3. Input 4 does not hear it |
| Clock | Set from the Mac with `POST /test/clock`. It kept the time with the board off (power on, then "running, set") |
| Power key | One short press counted |
| Light in lux | 0.9 to 1.7 lux in a dark room (CH0 1-2, CH1 3-4) |
| Compass | **Does not work on this unit.** See below |

Not tested: the microSD (no driver yet).

### The compass

The BMM150 answers (chip ID 0x32) and measures, but it sits in a field of about 1.5 mT, 30 times the Earth's: X about +357 µT, Y stuck at overflow (raw `0x8001`, past ±1300 µT), Z about -850 µT. With Y saturated, no calibration can give a heading. Taking off the magnetic back cover did not change it.

M5Stack's factory demo (V0.15, flashed back from our backup) shows the same: after its 10 s calibration, the red line of its compass stays still on the screen when the board turns. So this is the hardware (the magnets in the case, see below), not our code.

On 2026-11-29 we found no issue or forum thread about this on M5Stack's GitHub (M5Unified, M5CoreS3, CoreS3-UserDemo) or community forum. M5Stack's CoreS3 docs only warn that magnets nearby give abnormal readings. On Bosch's forum, -4096 is the BMM150's saturation value, and a strong magnet can magnetize parts near the sensor, so the offset can stay after the magnet is gone.

`/test/compass?diag=1` on our unit (2026-11-29):

| Check | Result | What it means |
| --- | --- | --- |
| 200 chip ID reads with 2k, 10k and 40k pull-ups | 0 errors each. With no pull-ups, all 200 wrong | The AUX bus works |
| Trim registers, read twice | The same, with normal values (x2/y2 27, z1 23103, z2 728, xy1 29, xy2 -3, xyz1 6578) | Long reads work too |
| Bosch's `bmm150_init` | Pass, chip ID 0x32 | |
| Normal self-test | Pass | The X, Y and Z sensors have no open or short circuit |
| Advanced self-test | Fail | Z cannot see the test coil's field: it is at the end of its range |
| Five measures with the trim correction | X 424 to 487 µT (once overflow), Y overflow, Z -2047 µT every time | The field is outside the range |

Turning off each part with a current (the amplifier, port A's 5 V boost, the screen, the camera, the charger), one at a time and all together, did not change Y (overflow) or Z (about -801 µT). Taking out the ToF4M did not either. X moves between about 352 and 437 µT with or without them. So the field does not come from a current our firmware turns on: it is steady, from a magnet or a magnetized part.

So the chip, the bus and our code work, and the sensor is in a steady field it cannot measure. The cause is the Lite's design: the board itself sticks to metal with the cover off, so the case has magnets of its own (to hold the magnetic cover, in place of the CoreS3's DIN base). They sit next to the BMM150. So the compass of a CoreS3 Lite is very likely unusable on every unit, not only ours. Do not plan on it.

M5Stack knows: the [CoreS3 Lite docs](https://docs.m5stack.com/en/core/CoreS3-Lite) have a section "BMM150 Magnetic Interference" that says products with magnets may give abnormal readings, and to remove the magnets. The store page lists the compass with no such warning. If the case magnets can be taken out, try the compass again. Software cannot fix that: a hard-iron calibration subtracts an offset, but it cannot bring back a saturated axis. The likely cause is a magnet, or a part magnetized by the cover's magnets, next to the BMM150.

What we checked on the way, so nobody has to do it again:

- The setup is the factory demo's: AUX pull-ups (BMI270 `0x68` = `0x03`), AUX on, BMM150 power bit and normal mode, the BMI270 reading 8 bytes from `0x42` on its own. With and without the FCU write (`0x4F` or `0x0F` in `AUX_IF_CONF`): the same data.
- The raw registers read by hand (manual mode) give the same `0x8001` for Y, so it is not the BMI270's copy.
- tr_board's sleep writes `PWR_CTRL` = `0x0E` on wake, which turns the AUX off, and the data then froze. The test turns it back on (`0x0F`).

Build settings (tested on the board): CPU at 240 MHz, PSRAM at 80 MHz, an 8 KB camera DMA buffer and `-Os`. The camera JPEG went from 170 ms to 81 ms. `-O2` made the app 73 KB bigger and was no faster.
