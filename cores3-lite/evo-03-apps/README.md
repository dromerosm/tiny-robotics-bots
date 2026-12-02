# 03-apps

A small menu on the CoreS3 Lite's screen: four apps as icons in a 2 × 2 grid, with no labels. Touch to open one; the blue arrow at the top left goes back. The look is the one of M5Stack's factory demo (colors from `m5stack/cores3-lite/ui-kit.md`), with our own icons, drawn in code.

| App | What it does |
| --- | --- |
| **Status** | Two pages; swipe to change. **Status:** battery, power, Wi-Fi, IP, uptime, chip temperature and the time; below, three settings kept across restarts: brightness (Auto, or 10 to 100 %), volume, and low power (CPU at 80 MHz, light sleep when idle). **Sensors:** a bubble level from the accelerometer (lying flat or standing up; green within 1 degree of level), pitch and roll, pan from the gyroscope (tap the level to set it to 0), the light in lux, the proximity sensor, the temperatures (BMI270 / chip) and the battery voltage |
| **Wi-Fi** | The networks around, strongest first: name, channel, signal bars, a lock when it has a password, and dBm. Tap Scan to look again (about 2.5 s) |
| **Photocall** | **Slideshow:** the five photos, a new one every 5 s; tap or swipe for the next. **Photo booth:** the camera in a white frame on one of the photos, like a mirror. Swipe to change the photo, tap to take a picture: 3, 2, 1, shutter. The picture stays 2.5 s on the screen, and `http://cores3-lite.local/photo.jpg` serves it (with the token) |
| **Talk** | A spoken conversation, as StackChan's [12-talk](../../stackchan/evo-12-talk): GPT-Live (`gpt-live-1.1`) through our Worker ([talk-key](../../workers/talk-key)), which hands searches to `gpt-6-luna`. A face: grey eyes with no talk, pale blue while it connects, blue once it listens; the mouth opens with the voice, and it blinks. Tap to start, tap to end (it also ends after 5 minutes) |

The menu shows the time, the Wi-Fi signal and the battery at the bottom.

**The board reacts to how you use it** (`sensors.c`, `ui.c`):

- **Auto-brightness** (the default): every second the light sensor sets the backlight, 10 % in the dark to 100 % in daylight on a log scale (1 lux 17 %, 15 lux 40 %, 100 lux 60 %, 1000 lux 85 %), at most 10 points per step so it does not flicker. On our desk, 15 lux gave 40 % (2.8 V on DLDO1, in `GET /power`).
- **Pick it up and the screen turns on.** While the screen is off, the accelerometer is read every 100 ms; a movement wakes it (not when it lies face down). Moving it in the hand also counts as a touch, so the screen stays on.
- **Face down for a second and the screen turns off** (unless an app keeps it on).

Picking it up, face down and auto-brightness (covering the light sensor dims the screen) were checked by hand on 2026-11-30.

The bubble of the level redraws only the place it left and the place it goes (`gfx_flush_rect`, about 1 KB per frame), from a copy of the rings drawn once. Measured on the board: 47 updates a second at 0.4 ms each, where redrawing the whole square gave 19 a second at 11.5 ms each.
- **The clock comes from the network** (SNTP, `pool.ntp.org`) once Wi-Fi is up, and goes into the BM8563, so it stays right without Wi-Fi. On our board it was set 7 s after boot.
- **Off button:** the power icon at the top right of the Status page asks "Turn off?". Off turns the backlight off, and then the AXP2101 cuts the power. Cancel, a tap anywhere else, or 5 s with no answer keeps it on. The power button turns the board on again. Checked by hand on 2026-11-30.
- **Low battery:** under 15 % with no USB the battery shows in red (menu bar and Status). Under 10 % the board goes to low power and keeps the backlight at 30 % or less, until USB is plugged in. On 2026-11-30 the battery went from 65 % to 9 % in an afternoon of talks with no warning, and the board turned off.
- **Proximity** comes from the LTR553, next to the camera. It is set up as the datasheet measures its range (about 20 mm): 100 mA LED pulses at 60 kHz, 4 pulses, a reading every 50 ms, gain x16. The Sensors page shows the reading, from 0 to 2047 (higher is nearer). With nothing in front, our board reads about 15.
- **No ToF4M and no compass for now.** Port A's 5 V stays off. The BMM150 compass is not used, because the Lite's magnets saturate it (its self-test fails on our unit). The `tr_bmm150` driver is still in `components/`.
- The menu bar no longer reads every sensor every 5 s: only the battery and Wi-Fi. The chip temperature (which reads them all) is read only on the Status pages.

**Screen off:** after 60 s with no touch the screen turns off (panel asleep, backlight off). A touch turns it on again, and that touch does nothing else, so it cannot open an app by mistake. The slideshow and the photo booth keep the screen on, since they are watched, not touched. While the screen is off the touch is read every 100 ms instead of 20, so the chip can sleep longer in low power mode.

**Low power** (in Status) sets the CPU between 40 and 80 MHz, with light sleep when no task has work; Wi-Fi stays connected in modem sleep. It does not touch the screen. The AXP2101 has no battery current reading, so we have not measured what it saves.

## The photos

The photos are never built into the app or kept in git. They live in a flash partition of their own (`photos`, 1 MB, see `partitions.csv`), and `photos.sh` sends them over Wi-Fi:

```bash
cores3-lite/evo-03-apps/photos.sh path/to/photos
```

It takes the first five pictures in the folder (JPG, HEIC, PNG...) and makes each one 320 × 240:

- **People first.** `frame.swift` finds the faces with macOS Vision and takes the largest 4:3 window around the people, with room for hair and shoulders, a little above the middle. When they do not fit (two heads one above the other in a tall photo), they are shown whole, as large as the screen allows, on a blurred copy of the photo. A photo with no face is cropped in the middle (or, if it is tall, shown whole on a blurred copy).
- **Color.** iPhone photos are Display P3, and the screen is close to sRGB, so the colors are turned into sRGB. After the big shrink (4032 to 320 pixels) the photo gets a little sharpening and a little more vibrance.
- **No bands.** RGB565 keeps only 5, 6 and 5 bits, so the conversion uses 4 × 4 ordered dithering (Bayer): skies and skin stay smooth. The board does no work for it.

The board shows the photos straight from flash, with no JPEG decoding and no copy. The script leaves a PNG of each one in `photocall-out/`, next to the folder, made from the RGB565 data, so it is what the screen will show. It needs the update token (`CORES3_LITE_OTA_TOKEN`, or `~/.secrets/cores3-lite.env`). On our five photos (2026-11-30) it found two faces in each and took about 8 s for all of them.

| Endpoint | |
| --- | --- |
| `GET /photos` | The five slots, and whether there is a booth picture |
| `POST /photos?n=0` | Token needed. The 153600 bytes of photo n (0 to 4). The header is written last, so a cut upload leaves no broken photo |
| `POST /photos?n=0&delete=1` | Token needed. Empties slot n |
| `GET /photo.jpg` | Token needed. The last booth picture, as a JPEG |
| `GET /power` | The AXP2101's state, read-only: USB, battery, charger state and settings, TS pin, charge LED mode, the fault flags (battery temperature, safety timer, die temperature, over voltage), and the raw registers. From the AXP2101 datasheet V1.4 |
| `POST /power?off=1` | Token needed. Turns the board off, as the Off button does |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-03-apps
```

Send it over Wi-Fi as the other examples:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-03-apps/build/apps.bin http://cores3-lite.local/update
```

The `photos` partition is in this example's `partitions.csv`, but a board that came from 01-ota or 02-check still has tr_ota's table, and a partition table only changes over USB. So when the table has no `photos`, the app declares the same partition at run time, at the same place (`esp_partition_register_external` on the main flash, from 0xA00000, just after ota_1, where tr_ota's table leaves the flash free). No USB flash is needed, and the photos stay where they are if the board later gets this table over USB:

```bash
esptool --port /dev/cu.usbmodem101 write-flash 0 out/cores3-lite-evo-03-apps-esp32s3.bin
```

That merged image erases NVS, so the update token changes; the board prints the new one on the USB port. The app slots are the same as in tr_ota's table, so 01-ota and 02-check can still be sent over Wi-Fi.

## Talk

`talk.c` is a copy of 12-talk's (full duplex, esp-sr's echo canceller on both microphones, the WebSocket to the Worker), plus `talk_suspend()` and `talk_resume()`: here the audio and the echo canceller run only while the Talk app is open, so the other apps keep the speaker, and GPIO0's green LED stays off. It is a copy, not a shared component, because StackChan was not to be changed at the time; moving it into a component (`tr_talk`) for both is a step for later. It needs `TALK_URL` and `TALK_TOKEN` in the `WIFI_ENV` file, as 12-talk. The Worker speaks as StackChan.

What we changed for the Lite, all checked on the board on 2026-11-30:

| Change | Why | Result |
| --- | --- | --- |
| Full speed while the app is open (240 MHz, no light sleep), even with low power on | The power lock only asks for the configured maximum, 80 MHz in low power, and the talk felt slow | The log shows `CPU_MAX: 240 ... Light sleep: DISABLED` when Talk opens |
| No Wi-Fi power save while the app is open | In modem sleep the radio waits for the router's next beacon | Answers start 1.1 s (direct) and 1.7 s (through `gpt-6-luna`) after your last words; StackChan: 0.5 to 1.3 s |
| Microphones at 24 dB, not 30 | The speaker is close to them; at 30 dB they clipped | Echo removed: 20 to 31 dB at 30 dB, 47 to 53 dB at 24 dB (sweep of volume 30 to 60 and gain 18, 24 and 30 dB); 49.8 dB at volume 50 |
| The speaker at the Status volume (50 by default), not 12-talk's fixed 60 | Fewer current peaks, and it is your choice | |
| The face: only the eyes on a change, only the mouth's strip at 10 frames a second | The whole face 15 times a second used enough PSRAM time that the canceller fell behind | AEC overruns: 50 in 31 s of talk before, 0 in 71 s after |
| Internal RAM: the stacks of the send and session tasks and of the sound task in PSRAM, Wi-Fi code out of IRAM, 6 fixed Wi-Fi receive buffers | After the canceller only 9 KB was left, and opening a talk reset the board | 194 KB free at rest (was 160), 53 KB after the canceller, 38 KB at the lowest during a talk. With under 40 KB, Talk says "Not enough memory" instead of resetting |
| `talk.c` built with `-O2`, as 12-talk; the rest with `-Os` | | |

The audio keeps up in real time (312 of 312 frames per 10 s); the canceller takes about 12 ms of each 32 ms frame. `GET /talk` shows the state, the counts and the answer delay; `POST /talk?test=lanes` measures the delay of each input with a tone, `?test=aec` the echo removed, and `?volume=` and `?gain=` (03-apps) set the speaker and the microphones. Talking drains the 200 mAh battery fast (from 65 % to 9 % in one afternoon of tests); with a nearly empty battery the board turns off under load.

## Tests over the network

| Endpoint | |
| --- | --- |
| `POST /ui?tap=160,120` or `?swipe=left\|right` | Token needed. A touch, as a finger, for tests |
| `GET /screen.jpg` | Token needed. What the apps last drew. The camera window and the slideshow go straight to the screen, so they may be missing |

## How it is made

| File | |
| --- | --- |
| `gfx.c` | A 320 × 240 canvas in PSRAM, in the screen's byte order: rectangles, circles, arcs, thick lines, and antialiased text in Inter. Whole rows go to the screen with `tr_lcd_blit` |
| `font_inter.h` | Inter as 4-bit bitmaps, one font per text scale: 11, 17, 34 and 52 px (the biggest has only capitals and digits), about 58 KB. Digits are tabular, so numbers do not move. Made by `fonts/make_fonts.py` from Inter 4.001; Inter is under the SIL Open Font License (`fonts/OFL.txt`) |
| `ui.c` | The menu, the icons, and one task that reads the touch every 20 ms and turns presses into taps and swipes |
| `app_status.c`, `app_wifi.c`, `app_photo.c` | The three apps |
| `sensors.c` | Accel, gyro, light and proximity for the apps: one I2C transfer per read, on its own handles at 400 kHz |
| `talk.c`, `app_talk.c` | The talk (from 12-talk) and its app |
| `photos.c` | The `photos` partition (mapped into memory) and its endpoints |
| `sound.c` | Clicks, beeps and the shutter, from their own task; the amplifier pauses after 2 s of silence |
| `settings.c` | Brightness, volume and low power, in NVS |
| `power.c` | `GET /power`, and turning the board off (the AXP2101 cuts the power: REG 10, bit 0) |
| `status.c` | The board's state for the screens. The system clock comes from the BM8563 (UTC), shown in Spanish time (CET/CEST) |

While the camera runs, a power lock keeps the chip out of light sleep. The camera stops when you leave the booth.
