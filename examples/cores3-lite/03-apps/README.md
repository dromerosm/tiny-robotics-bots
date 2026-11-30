# 03-apps

A small menu on the CoreS3 Lite's screen, with three apps. Touch to open one; the blue arrow at the top left goes back. The look is the one of M5Stack's factory demo (colors from `m5stack/cores3-lite/ui-kit.md`), with our own icons, drawn in code.

| App | What it does |
| --- | --- |
| **Status** | Battery, power, Wi-Fi, IP, uptime, chip temperature and the time. Below, three settings kept across restarts: brightness and volume (− and +), and low power (CPU at 80 MHz, light sleep when idle) |
| **Wi-Fi** | The networks around, strongest first: name, channel, signal bars, a lock when it has a password, and dBm. Tap Scan to look again (about 2.5 s) |
| **Photocall** | **Slideshow:** the five photos, a new one every 5 s; tap or swipe for the next. **Photo booth:** the camera in a white frame on one of the photos, like a mirror. Swipe to change the photo, tap to take a picture: 3, 2, 1, shutter. The picture stays 2.5 s on the screen, and `http://cores3-lite.local/photo.jpg` serves it |

The menu shows the time, the Wi-Fi signal and the battery at the bottom.

**Screen off:** after 60 s with no touch the screen turns off (panel asleep, backlight off). A touch turns it on again, and that touch does nothing else, so it cannot open an app by mistake. The slideshow and the photo booth keep the screen on, since they are watched, not touched. While the screen is off the touch is read every 100 ms instead of 20, so the chip can sleep longer in low power mode.

**Low power** (in Status) sets the CPU between 40 and 80 MHz, with light sleep when no task has work; Wi-Fi stays connected in modem sleep. It does not touch the screen. The AXP2101 has no battery current reading, so we have not measured what it saves.

## The photos

The photos are never built into the app or kept in git. They live in a flash partition of their own (`photos`, 1 MB, see `partitions.csv`), and `photos.sh` sends them over Wi-Fi:

```bash
examples/cores3-lite/03-apps/photos.sh path/to/photos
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
| `GET /photo.jpg` | The last booth picture, as a JPEG |
| `GET /power` | The AXP2101's state, read-only: USB, battery, charger state and settings, TS pin, charge LED mode, the fault flags (battery temperature, safety timer, die temperature, over voltage), and the raw registers. From the AXP2101 datasheet V1.4 |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh examples/cores3-lite/03-apps
```

Send it over Wi-Fi as the other examples:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @examples/cores3-lite/03-apps/build/apps.bin http://cores3-lite.local/update
```

The `photos` partition is in this example's `partitions.csv`, but a board that came from 01-ota or 02-check still has tr_ota's table, and a partition table only changes over USB. So when the table has no `photos`, the app declares the same partition at run time, at the same place (`esp_partition_register_external` on the main flash, from 0xA00000, just after ota_1, where tr_ota's table leaves the flash free). No USB flash is needed, and the photos stay where they are if the board later gets this table over USB:

```bash
esptool --port /dev/cu.usbmodem101 write-flash 0 out/cores3-lite-03-apps-esp32s3.bin
```

That merged image erases NVS, so the update token changes; the board prints the new one on the USB port. The app slots are the same as in tr_ota's table, so 01-ota and 02-check can still be sent over Wi-Fi.

## How it is made

| File | |
| --- | --- |
| `gfx.c` | A 320 × 240 canvas in PSRAM, in the screen's byte order: rectangles, circles, arcs, thick lines, and text of any size with tr_board's 5x7 font. Whole rows go to the screen with `tr_lcd_blit` |
| `ui.c` | The menu, the icons, and one task that reads the touch every 20 ms and turns presses into taps and swipes |
| `app_status.c`, `app_wifi.c`, `app_photo.c` | The three apps |
| `photos.c` | The `photos` partition (mapped into memory) and its endpoints |
| `sound.c` | Clicks, beeps and the shutter, from their own task; the amplifier pauses after 2 s of silence |
| `settings.c` | Brightness, volume and low power, in NVS |
| `power.c` | `GET /power` |
| `status.c` | The board's state for the screens. The system clock comes from the BM8563 (UTC), shown in Spanish time (CET/CEST) |

While the camera runs, a power lock keeps the chip out of light sleep. The camera stops when you leave the booth.
