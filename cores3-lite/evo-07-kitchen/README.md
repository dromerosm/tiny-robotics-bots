# 07-kitchen

The CoreS3 Lite as a kitchen magnet. It sticks to the fridge, shows a big clock, and starts a timer with one tap. When nobody uses it for 5 minutes it sleeps, and it wakes when you come back.

This is the base of the kitchen app. Weather, bus times, plugs and photos come in later evos.

| | |
| --- | --- |
| **Robot** | CoreS3 Lite (ESP32-S3) |
| **Level** | Intermediate |
| **Emulator** | ✅ Browser emulator, with the screen, the touch and the sensors (no sound). Native `esp-emu` has no screen: it checks that Wi-Fi and updates start |
| **Hardware used** | Screen, touch, speaker, light and proximity sensor (LTR-553), accelerometer (BMI270), clock (BM8563), power chip (AXP2101) |

## The screens

| Screen | What it does |
| --- | --- |
| **Rest** | The home screen. With no timer: the time in white digits 70 px high, and the date. With timers: their countdowns in amber, and the time moves to the top line. At the bottom, three quick timers (3, 10 and 18 minutes) and a plus for the Timers app. The gear at the top right opens Status |
| **Timers** | Two pages; swipe to change. **Timer:** eight usual times as buttons (3, 5, 8, 10, 12, 18, 25 and 45 minutes), where one tap starts the timer, and a selector for any other time from 1 to 180 minutes. Tap the line to jump to a multiple of 5, use minus and plus for single minutes, then Start. **Running:** the timers that count down, each with a red button that stops it |
| **Alarm** | Opens by itself when a timer ends, also from sleep. Three beeps every 1.5 s for two minutes, or until you tap the screen |
| **Status** | From [03-apps](../evo-03-apps), drawn again for the dark screen: the board's state, the sensors, brightness, volume, low power and the off button |

Up to three timers run at the same time. With one timer, the rest screen shows it in large digits with a bar that empties. With two or three, it shows one row for each, and the one that ends first is at the top.

The alarm is never quieter than 70 %, whatever the volume setting. A timer that ends in silence is worse than no timer.

## Sleep

After 5 minutes with no touch the board sleeps: the screen and the backlight go off, and the chip rests between ticks (light sleep, with the CPU between 40 and 80 MHz). Wi-Fi stays connected, so the board still answers on the network and takes updates.

**A running timer keeps the board awake.** The 5 minutes start again when the last timer is over.

Five things wake it:

| What | How |
| --- | --- |
| A touch | The touch chip is read every 100 ms. The waking touch does nothing else, so it cannot start a timer by mistake |
| A hand near the screen | The proximity sensor reads more than 40 above what it read when the board went to sleep, twice in a row |
| The room's light turned on | The light is more than 2.5 times what it was 2 s before, plus 8 lux. Dawn is too slow to count |
| A move | The accelerometer changes by more than 0.15 g between two readings, as when the fridge door opens |
| A timer that ends | The alarm opens |

The proximity sensor only reaches about 20 mm ([03-apps](../evo-03-apps) has the setup), so it sees a hand that almost touches the board, not a person who walks in. The light and the move cover that case.

Low power is on from the first boot. It can be turned off in Status.

**Not measured yet.** The AXP2101 has no battery current reading, so we do not know what the board draws asleep. StackChan, with the same chips, went from 111 mA to about 15 mA with these Wi-Fi sleep settings ([20-sleep](../../stackchan/evo-20-sleep)). The 200 mAh battery is small: plan for USB power.

## What you learn

- How to keep a screen's logic in small apps, with one task that reads the touch and calls the open app
- How to make a font for one job: 12 characters at 96 px for the clock, which take 23 KB of flash
- How to draw round shapes with smooth edges on a canvas with no graphics library
- How to count time with a clock that only goes forward, so a change of the wall clock does not move a timer
- How to test that logic on your computer, with no board
- How to let a board sleep and still wake by itself, with the sensors it already has

## Build

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-07-kitchen
```

Output: `out/cores3-lite-evo-07-kitchen-esp32s3.bin` (merged image) and `cores3-lite/evo-07-kitchen/build/kitchen.bin` (app image for updates over Wi-Fi).

## Run it

**In the browser.** Choose CoreS3 Lite in the [emulator](https://robotics.diegoromero.es/emulator/) and drop the merged image on it. The screen, the touch, the light and the proximity sensor work there. Hold a click for a moment: a very short one is over before the firmware reads the touch.

The emulator needs a build with no home Wi-Fi, and that build never enters light sleep. In the native `esp-emu` 0.50.0 the firmware stopped at its first light sleep and never joined Wi-Fi. The screen still goes off after 5 minutes.

**On the board.** Send it over Wi-Fi, as the other evos:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-07-kitchen/build/kitchen.bin http://cores3-lite.local/update
```

It uses the same partition table as the other CoreS3 Lite evos, so an update works in both directions.

**The timers on your computer.** `scripts/test-host.sh` runs `tests/host/test_timers.c`.

| Endpoint | |
| --- | --- |
| `GET /kitchen` | Awake or asleep and what woke it, the seconds with no touch, the light, the proximity reading and its rest value, and the timers |
| `POST /kitchen?sleep=1`, `?wake=1` | Token needed. Sleep now, or wake now |
| `POST /kitchen?after=N` | Token needed. Seconds with no touch before it sleeps (10 to 86400), until a restart |
| `POST /kitchen?prox=N` | Token needed. How far above its rest value the proximity reading must go to wake the board (5 to 2000), until a restart |
| `POST /ui?tap=160,120` or `?swipe=left\|right` | Token needed. A touch, as a finger, for tests |
| `GET /screen.jpg` | Token needed. What the apps last drew |
| `GET /power`, `POST /power?off=1` | As in 03-apps |

## Expected output

In the browser emulator, on 2026-12-28. A 1-minute timer started at 120 s, and a tap stopped its alarm at 189 s. The board slept 300 s later, and a higher proximity reading woke it:

```
I (151) tr_ota: kitchen v0.9.0-47-g0898f72-dirty, built Dec 28 2026 12:46:01, running from ota_0 (valid)
I (171) tr_ota: ready
I (901) tr_lcd: touch firmware ID 0x10: screen ILI9342C
I (4591) tr_ota: Wi-Fi: robot at 192.168.4.2, http://cores3-lite.local/
I (111621) ui: open timers
I (120081) ui: open rest
I (189701) ui: open rest
I (489701) ui: sleep: nobody here
I (542041) ui: wake: near
```

The emulator also prints `i2s_channel_disable ... the channel has not been enabled yet` at each sound. It has the speaker chip's settings but no sound. The board prints the same line.

On the board, on 2026-12-28, the app went in over Wi-Fi. Every step was then driven over the network, with `POST /ui` and `GET /screen.jpg`: a quick timer, the Timers app, the swipe to Running, the stop button, a 1-minute timer from the selector, its alarm and the tap that stops it. Then the board slept after 20 s (`POST /kitchen?after=20`), answered `GET /kitchen` in 0.3 s while asleep, and woke on request:

```
kitchen v0.9.0-48-gf9ac1d0, built Dec 28 2026 13:00:37, running from ota_0 (valid)
I (209187) ui: sleep: nobody here
I (258347) ui: wake: request
```

```json
{"screen":"off","wake":"boot","idle_s":41,"sleep_after_s":20,"proximity":21,"prox_base":15,"prox_wake":40,"lux":1.7,"brightness":21,"timers":[...]}
```

**Still to check on the board, by a person:** that the alarm is heard, a real finger on each button, and the wake by a hand, by the light and by a move. The current asleep is not measured.

## How it works

| File | |
| --- | --- |
| `timers.c` | The three timers. Plain C with no ESP-IDF in it: time comes in as milliseconds, so the host tests can move it as they like |
| `ui.c` | One task that reads the touch every 20 ms, turns presses into taps and swipes, calls the open app, moves the timers on, and decides when the board sleeps and what wakes it. Also `GET /kitchen` and the test endpoints |
| `app_rest.c` | The rest screen. It redraws only the part that changed (the top line or the middle) and sends only those rows to the screen |
| `app_timers.c`, `app_alarm.c` | The Timers app and the alarm |
| `gfx.c` | The canvas from 03-apps, with two changes. Circles, arcs, lines and the new boxes with round corners have smooth edges: a pixel on the edge takes the share of the color that the shape covers. And the colors are new: a dark screen, white text, blue for the main button and amber for a timer that runs |
| `ui_draw.c` | What every screen draws with: the header, the buttons, the big times and the row of a timer. It only uses `gfx.c`, so the screens can also be drawn on a computer |
| `fonts/make_fonts.py`, `font_inter.h` | Inter as bitmaps with 16 levels of gray. This evo adds a fifth size, 96 px, with only the digits and the colon. In the two largest sizes it also moves the colon up |
| `sound.c` | Clicks and beeps from their own task. An alarm plays at 70 % or more |
| `settings.c` | Brightness, volume and low power, in NVS (namespace `kitchen`) |
| `app_status.c` | From 03-apps, with the Status page laid out again |
| `sensors.c`, `status.c`, `power.c` | From 03-apps, unchanged |

`gfx.c`, `ui.c` and the files in the last two rows started as copies from 03-apps, as in 04-talk. Three evos now carry them, so the next step for that code is a shared component.

The screen is dark on purpose. It gives less light in a kitchen at night, and white digits on black are easy to read from the other side of the room.

Inter's colon sits low, for text in lowercase. Between digits it looks wrong. So `make_fonts.py` moves it up to the middle of the digits, in the two sizes that show times.

The timers count with the time since boot (`esp_timer`), not with the wall clock. The clock comes from the network a few seconds after boot, and it jumps then. A timer must not jump with it.

## Try next

- Show the weather from AEMET on the rest screen, and its warnings.
- Tune the proximity and light limits with the board on the fridge: `GET /kitchen` shows the readings.
- Measure the current asleep with a USB power meter.
- Move `gfx.c` and `ui.c` into a shared component for 03-apps, 04-talk and this evo.
