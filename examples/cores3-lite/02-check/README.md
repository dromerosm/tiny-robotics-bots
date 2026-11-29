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
| Clock | Runs, but has no time set |
| Light and proximity | They answer (a dark room: 3 raw) |
| Camera | A good picture in about 1 s |
| Distance (ToF4M) | 183 to 195 mm to a wall. It read 0 mm while something was very close to it |
| Microphones | Quiet room: -52 to -60 dBFS |
| Speaker | A 1 kHz tone at volume 60 came back 79 to 89 dB over the silence in inputs 1 to 3. Input 4 does not hear it |

Not tested: the microSD (no driver yet) and the compass (not read yet).

Known gaps on the Lite, from the shared code: the 5 V of port A is refused on battery alone (the check reads the INA226 in StackChan's body), and the status says "no INA226" instead of the AXP2101's battery.
