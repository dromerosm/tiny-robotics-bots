# 07-kitchen

The CoreS3 Lite as a kitchen magnet. It sticks to the fridge door and shows a big clock. One tap starts a timer. A swipe shows the weather, the next trams and buses, the plugs of the house and your photos. It also knows when the fridge door opens. When nobody uses it for 5 minutes it sleeps, and it wakes when you come back.

| | |
| --- | --- |
| **Robot** | CoreS3 Lite (ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Browser emulator, with the screen, the touch and the sensors (no sound), and made-up data on every card. The virtual motion sensor has no queue, so the door detector and the recording get no readings there. Native `esp-emu` has no screen: it checks that Wi-Fi and updates start |
| **Hardware used** | Screen, touch, speaker, light and proximity sensor (LTR-553), motion sensor (BMI270), clock (BM8563), power chip (AXP2101) |
| **Also needs** | For real data: the [kitchen Worker](../../workers/kitchen) and, for the plugs, a bridge on your home network. Without them the cards show made-up data |

## The screens

The rest screen and four cards sit side by side. A swipe to the side goes from one to the next, around and around. So does a tap on the dots at the bottom. A swipe up or down stays in the screen that is open and shows more of it: the next photo, the next hours of the weather, the next page of stops. The rule is the same on every screen, so no screen has to be long.

| Screen | What it does |
| --- | --- |
| **Rest** | The home screen. With no timer: the time in white digits 70 px high, the date, and the weather in short (a tap on it opens the Weather card). On battery, a small battery and its percent stand to the left of the weather, in red under 15 %. When the top line is full, the percent is left out first, and then the weekday of the date. Under the clock, four small pictures open the cards with one tap: the sky, a bus, a plug and a photo. With timers: their countdowns in amber take the place of the clock and the pictures, and the time moves to the top line. At the bottom, three quick timers (3, 10 and 18 minutes) and a plus for the Timers app. The gear at the top right opens Status |
| **Weather** | AEMET's forecast, in four pages. **Now:** the sky, the temperature, the weather station's last reading and a line when a warning is in force. **Hours:** the next hours, six at a time. **Days:** the week, with each day's range of temperatures as a bar. **Alerts:** AEMET's warnings. When AEMET did not answer, the card says that the warnings are not known. It never says "no warnings" without knowing. A tap on a name at the top opens that page. A swipe up goes through all of it as one long page (Now, each six hours, the days, the alerts), and a swipe down goes back |
| **Bus and tram** | When the next ones leave from the stops near home, asked again every 30 seconds while the card is open. One stop on each page, with its next four arrivals: the line, where it goes and the minutes in large digits. The bus stops come first, with the title Bus, and then the tram stops, with the title Tram. A swipe up shows the next stop and a swipe down the one before; a tap also goes on to the next one |
| **Home** | The fridge door on top: closed or open and for how long, how many times it was opened today, and the longest time. These numbers are kept in NVS, so a restart does not lose them. Under it, one button for each plug. Blue is on. A tap switches it, and the dot turns amber until the bridge says it is done. A tap on the fridge panel opens **Teach the door** |
| **Photos** | The pictures of a private bucket, one at a time, the whole screen, as a roll that goes up and down. Move a finger up on the photo: the photo follows the finger, and the next one comes in from below. Move it down for the one before. Let go after 60 pixels and the board goes on to that photo; after less, the photo goes back to its place. Taps on the lower and upper halves do the same in one go. Left alone, the card moves on every 20 seconds, and that photo fades in. The board keeps 8 photos in memory around the one on the screen, so the next one is there before you ask |
| **Timers** | Two pages; swipe up or down to change, or tap the two dots at the top right, one over the other. **Timer:** eight usual times as buttons (3, 5, 8, 10, 12, 18, 25 and 45 minutes), where one tap starts the timer, and a selector for any other time from 1 to 180 minutes. **Running:** the timers that count down, each with a red button that stops it |
| **Alarm** | Opens by itself when a timer ends, also from sleep. Three beeps every 1.5 s for two minutes, or until you tap the screen |
| **Teach the door** | A guided recording for the door model. The screen asks for one thing at a time, with a beep: stand still, open the door, close it. It takes 22 seconds. It is short on purpose, so the fridge does not lose its cold: record one session each time you go to the fridge. The board keeps what the accelerometer felt and sends it to the Worker's private bucket. See [The door model](#the-door-model) |
| **Status** | From [03-apps](../evo-03-apps), drawn again for the dark screen: the board's state, the sensors, brightness, volume, low power and the off button. Two pages, Status and Sensors; swipe up or down to change, or tap the two dots at the top right |

Up to three timers run at the same time. With one timer, the rest screen shows it in large digits with a bar that empties. With two or three, it shows one row for each, and the one that ends first is at the top.

The alarm is never quieter than 70 %, whatever the volume setting. A timer that ends in silence is worse than no timer.

## Where the data comes from

```
AEMET, tram and bus pages, R2 bucket  ->  Worker workers/kitchen  ->  the board (HTTPS, HTTP/2)
the board's recordings                ->  Worker workers/kitchen  ->  a second R2 bucket
home bridge on the home network       ->  the board (plain HTTP)
```

The board never talks to AEMET or to the transport pages. The [kitchen Worker](../../workers/kitchen) does that, keeps the API key, and sends the board a few lines of plain text that are easy to read in C. The photos are made on a computer with [tools/kitchen-photos](../../tools/kitchen-photos): 320 x 240 pixels, already in the screen's 16-bit colors, so the board only copies them.

Four settings say where to ask. They come from the same file as the Wi-Fi settings (`WIFI_ENV`) and are never in git:

| Setting | |
| --- | --- |
| `KITCHEN_URL` | The Worker's address: `https://...`, no slash at the end |
| `KITCHEN_TOKEN` | The robot token that the Worker expects |
| `KITCHEN_PLUGS_URL` | The home bridge: `http://...`, no slash at the end |
| `KITCHEN_PLUGS_TOKEN` | The bridge's token |

A build without them shows made-up data (`demo.c`), in the same formats, so the same parsers and screens run. The Home card then says "demo".

### Why HTTP/2, written by hand

The Worker's zone challenges every HTTP/1.1 request that is not from a known bot, and ESP-IDF's `esp_http_client` only speaks HTTP/1.1. The first fix was the nghttp2 library. It worked, but it added 71.6 KB to the firmware for one GET at a time.

So this evo has its own client: `h2core.c` (plain C) and `h2.c` (the TLS part). It does only what a small client needs: a GET, or a POST with a body, one request at a time, no push, no priorities, and a header table of size 0, so it keeps nothing from one answer to the next. It allocates nothing.

The connection stays open between requests, because a new TLS handshake takes this chip seconds. If the Worker has closed it meanwhile, the request is made once more on a new connection.

## The fridge door

A door turns around its hinges, which stand upright. So a board on the door turns around the line of gravity. The board has two ways to see that, and it uses one at a time:

| Detector | When | How |
| --- | --- | --- |
| `door.c`, the gyroscope | With USB power | It adds up the turn around the line of gravity. More than 10 degrees is open; back within 5 is closed |
| `door_nn.c`, a small neural network | On battery | It reads the accelerometer alone, in its low power mode, and says "opening" or "closing" after each move. 1,859 parameters, 7.3 KB |

An open door turns the screen on. A door left open for 60 seconds gives a beep and shows the Home card. After half an hour the board gives up and counts the door as closed: it missed the close.

**The detectors have seen very little of a real door.** The gyroscope one passes its tests on a computer with made-up moves. The model learned from synthetic data only. Both run on the board at the right rate (50 readings a second). On two short recordings from a real fridge door (2026-12-29 and 2026-12-30, one opening and one closing each), the model found both closings and missed both openings: it said "opening" with 0.6 to 0.9, but not on two runs in a row. Two recordings are too few to train with.

### The door model

The model is trained with [tools/door-nn](../../tools/door-nn), from recordings that the board makes:

1. Put the board on the fridge door, open the Home card and tap the fridge panel. Or send `POST /record?start=1`.
2. Do what the screen asks, once, after each beep. A higher beep means open, a lower one means close.
3. When the session ends, the board sends the recording to the Worker (`POST /recordings/<id>`), and the last page says "Saved in the cloud". If there is no answer it tries again every minute, up to 10 times. On battery with the screen off, Wi-Fi stays on for this for 15 minutes at most; after that the recording waits until the board wakes. So you can record one session after another.
4. On the computer, bring the recordings with `door_nn.py fetch` and train. The tool's README has the commands and says how many recordings it wants.

The last recording also stays in the board's memory until the next one or a restart: `GET /record` gives it. A build with no Worker has only that way.

The beep itself shakes the board. On a desk, a 990 Hz beep showed as a move of 0.05 g. So the beeps are lower now (440 to 660 Hz), and each request is written down 0.4 s after its beep began.

## Sleep and low power

After 5 minutes with no touch the board sleeps: the screen and the backlight go off, and the chip rests between ticks (light sleep, with the CPU between 40 and 80 MHz). **A running timer keeps the board awake.** The 5 minutes start again when the last timer is over.

What happens next depends on the power:

| | With USB power | On battery |
| --- | --- | --- |
| Wi-Fi | Stays connected: the board answers on the network and takes updates | Off. The board cannot be reached until it wakes |
| Door detector | Gyroscope | Accelerometer and model. The gyroscope is off |
| Motion sensor | 50 readings a second, read every 40 ms | 50 readings a second in its low power mode, read once a second |

These things wake it:

| What | How |
| --- | --- |
| A touch | The touch chip is read every 100 ms. The waking touch does nothing else, so it cannot start a timer by mistake |
| A hand near the screen | The proximity sensor reads more than 40 above what it read when the board went to sleep, twice in a row |
| The room's light turned on | The light is more than 2.5 times what it was 2 s before, plus 8 lux. Dawn is too slow to count |
| A move | The accelerometer changes by more than 0.15 g between two readings |
| The fridge door | The door detector says it opened |
| A timer that ends | The alarm opens |

The proximity sensor only reaches about 20 mm ([03-apps](../evo-03-apps) has the setup), so it sees a hand that almost touches the board, not a person who walks in. The light, the move and the door cover that case.

Low power is on from the first boot. It can be turned off in Status.

### The motion sensor cannot wake the chip, so it keeps a queue

The plan was that the BMI270 wakes the chip with an interrupt when the door moves. On this board that is not possible: the schematic shows the sensor's two interrupt pins with no connection.

The BMI270 has a queue of its own (a FIFO). So the sensor keeps taking readings while the chip does other things or rests, and the chip empties the queue in one read. No reading is lost and the door is still counted. On battery the chip reads the sensor once a second, not 50 times.

One trap, found on the board: while the sensor saves power (advanced power save), its queue cannot be read well. The same entries came again, and the rate looked like 124 to 193 readings a second. The driver now turns power saving off for the read and on again after it. With that, the rate is 49.4 to 50.4 in both modes.

The touch chip's interrupt line was also tried as a wake source. It goes through the port expander (AW9523), and its input never changed in any mode of the touch chip. So the touch is still read every 100 ms.

**Not measured yet.** The AXP2101 has no battery current reading, so we do not know what the board draws asleep. StackChan, with the same chips, went from 111 mA to about 15 mA with these Wi-Fi sleep settings ([20-sleep](../../stackchan/evo-20-sleep)). The 200 mAh battery is small: plan for USB power.

## Who can do what

- **Every endpoint of the board needs the update token**, also the ones that only read (`CONFIG_TR_OTA_PRIVATE_READS=y`). The state of the door says when somebody is at home.
- **The Worker is asked over TLS**, and the board checks its certificate against one root (`certs/`), with the dates. The robot token only travels inside that connection.
- **The recordings go to a private bucket**, one folder for each robot. The Worker only keeps a whole `.kdr` file of at most 5 minutes, and at most 200 for each robot. A recording has no names and no place, but it says when a fridge door moved in a session that somebody started.
- **The plugs go over plain HTTP on the home network**, with the bridge's token in the request. Anybody who can listen on that network can read it. If your bridge has a token that can only switch plugs, give the board that one.
- **A tap on a plug that could not be sent within 10 seconds is dropped.** A plug must not switch long after the tap.
- **The update images are not signed.** Whoever has the update token can flash the board, and the token crosses the home network in clear text when it is used.

The parsers are tested for this. `h2core.c` and `kdata.c` have host tests that run with the address and undefined-behaviour sanitizers, and `h2core.c` is also fuzzed with libFuzzer (`scripts/fuzz.sh`, also in CI). The fuzzer drives both a GET and a POST, counts the two send windows on its own and checks every body byte. A longer run on 2026-12-28 gave it 23.5 million inputs in 7 minutes with no crash and no sanitizer report, at 97.0 % line coverage.

## What you learn

- How to keep a screen's logic in small apps, with one task that reads the touch and calls the open app
- How to keep the network away from the screen: one task asks, and the screens read whole answers
- How to write the small part of HTTP/2 that a GET needs, and how to test and fuzz it on a computer
- How to read a motion sensor through its own queue
- How to find a door's angle from a gyroscope, and when a small neural network is the cheaper way
- How to record data on the board to train that network
- How to let a board sleep and still wake by itself, with the sensors it already has

## Build

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-07-kitchen
```

Output: `out/cores3-lite-evo-07-kitchen-esp32s3.bin` (merged image) and `cores3-lite/evo-07-kitchen/build/kitchen.bin` (app image for updates over Wi-Fi). With the four kitchen settings in the file, the app image is 1,349,088 bytes.

## Run it

**In the browser.** Build with no `WIFI_ENV`, choose CoreS3 Lite in the [emulator](https://robotics.diegoromero.es/emulator/) and drop the merged image on it. The screen, the touch, the light and the proximity sensor work there, and every card shows made-up data. Hold a click for a moment: a very short one is over before the firmware reads the touch.

That build never enters light sleep. In the native `esp-emu` 0.50.0 the firmware stopped at its first light sleep and never joined Wi-Fi. The screen still goes off after 5 minutes.

**On the board.** Send it over Wi-Fi, as the other evos:

```bash
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-07-kitchen/build/kitchen.bin http://cores3-lite.local/update
```

It uses the same partition table as the other CoreS3 Lite evos, so an update works in both directions.

**On your computer.** `scripts/test-host.sh` runs the tests of the timers, the door, the door model, the Worker's text, the HTTP/2 client, the photo memory and the photo effects. `tests/host/h2_live.c` asks real servers through `openssl s_client`. Run that one by hand, and never with a real token.

Every endpoint needs the header `X-Token`:

| Endpoint | |
| --- | --- |
| `GET /kitchen` | Awake or asleep and what woke it, the light and the proximity reading, the timers, each kind of data (its age, failed or not), the door (`by` gyro or model, `hz`, `lost`, `same`, `score`), the power (`battery`, `wifi`, `wifi_off_s`) and the last recording (`samples`, and `upload`: none, waiting, sending, saved or failed) |
| `POST /kitchen?sleep=1`, `?wake=1` | Sleep now, or wake now |
| `POST /kitchen?after=N` | Seconds with no touch before it sleeps (10 to 86400), until a restart |
| `POST /kitchen?prox=N` | How far above its rest value the proximity reading must go to wake the board (5 to 2000), until a restart |
| `POST /kitchen?door=open\|close` | As if the door opened or closed now: it counts, wakes the screen and is saved. For tests |
| `POST /kitchen?deep=N` | Sleep now as if on battery for N seconds (10 to 900), with the cable in: Wi-Fi off, the model on. For tests. The board cannot be reached until it is over |
| `POST /ui?tap=160,120`, `?swipe=left\|right\|up\|down`, `?drag=160,200,160,60,600`, `?card=weather\|transit\|home\|photos\|rest` | A touch, as a finger, or a card, for tests. A drag goes down at the first point, moves to the second in that many milliseconds (100 to 5000) and goes up. A point outside the screen gets 400 |
| `GET /screen.jpg` | What the apps last drew |
| `GET /record` | The last recording as a `.kdr` file. 404 if there is none, 409 while one runs |
| `POST /record?start=1`, `?stop=1` | Start a recording, or end it |
| `GET /power`, `POST /power?off=1` | As in 03-apps |

## Expected output

In the browser emulator, on 2026-12-28, with a build that has no Worker. That build had the first session script, with 31 requests; today's has 3. A swipe and taps on the dots opened the cards, a tap on the fridge panel opened the recording, and a tap stopped it. The virtual sensor has no queue, so it recorded nothing. The board slept 300 s later:

```
I (154) tr_ota: kitchen v0.9.0-49-g1a86f27-dirty, built Dec 28 2026 15:58:01, running from ota_0 (valid)
I (174) tr_ota: ready
I (604) net: no Worker in this build: made-up data
I (1124) fridge: door detector: gyroscope
I (4584) tr_ota: Wi-Fi: robot at 192.168.4.2, http://cores3-lite.local/
I (22674) ui: open weather
I (40564) ui: open transit
I (51194) ui: open home
I (55294) ui: open record
I (67954) record: recording: 31 requests
I (68024) fridge: door detector: accelerometer and model
I (78054) record: recorded 0 readings, 3 requests
I (78114) fridge: door detector: gyroscope
I (378074) ui: sleep: nobody here
```

The emulator also prints `i2s_channel_disable ... the channel has not been enabled yet` at each sound. It has the speaker chip's settings but no sound. The board prints the same line.

On the board, on 2026-12-28, with the real Worker and the real bridge. The app went in over Wi-Fi and every step was driven over the network. Requests with no token got 403. Each card fetched its data with the new HTTP/2 client, and a photo of 153,600 bytes came in under a second. Then the board slept, woke on request, and slept for 60 s as if on battery:

```
I (1456) tr_ota: kitchen v0.9.0-49-g1a86f27-dirty, built Dec 28 2026 16:01:57, running from ota_1 (on trial)
I (2146) net: the kitchen Worker is set
I (2946) fridge: door detector: gyroscope
I (12386) net: /weather: ok in 6526 ms
W (44736) tr_ota: /record: 403, wrong or missing X-Token
W (45346) tr_ota: /kitchen: 403, wrong or missing X-Token
I (46286) ui: open weather
I (52636) ui: open transit
I (53336) net: /transit: ok in 704 ms
I (58976) ui: open home
I (65326) ui: open photos
I (65626) net: /photos: ok in 292 ms
I (66566) net: photo 1 of 3 in 944 ms
I (71676) ui: open rest
I (78016) ui: sleep: nobody here
I (106106) ui: wake: request
I (109446) ui: sleep: asked
I (109696) ui: power: battery
I (110906) tr_ota: Wi-Fi: lent to the app
I (110906) ui: Wi-Fi off
I (111006) fridge: door detector: accelerometer and model
I (164376) ui: power: USB
I (164376) tr_ota: Wi-Fi: back from the app
I (164386) ui: Wi-Fi on
I (164496) fridge: door detector: gyroscope
```

After it, `GET /kitchen` showed the 59 seconds without Wi-Fi and a rate of 49.4 readings a second with none lost:

```json
"door":{"sensor":true,"upright":false,"open":false,"count":0,"by":"gyro","hz":49.4,"lost":0,"same":21,"score":0.0},
"power":{"battery":false,"wifi":true,"wifi_off_s":59}
```

A whole recording on a desk, the same day, with the first session script (31 requests): 219 s, 10,966 readings (50.1 a second), 31 requests and the end mark. The file is 66,068 bytes, a little more than HTTP/2's first send window, and it was at the Worker 0.8 s after the session ended:

```
I (328839) record: recorded 10966 readings, 32 requests
I (329759) net: recording, 66068 bytes: 200 in 779 ms
I (329759) record: recording d018752cdb1a90b3 is at the Worker
```

Then `door_nn.py fetch` brought it to the computer, and it was the same, byte for byte, as what `GET /record` gave.

The Photos card with 11 photos in the bucket, the same day, with build `v0.9.0-59-geaa4081`. A tap on the photo picture of the rest screen opened it. The first photo came in 0.8 s and faded in, and the board fetched the ones around it ahead of time. Then a finger, sent over the network with `drag=`, moved the photo up 140 pixels in 0.6 s. The photo followed it for 14 frames, and the next one was all in 0.17 s after the finger went up. A move down brought the photo before, and a move of 40 pixels sent the photo back to its place:

```
I (37748) ui: open photos
I (37918) net: /photos: ok in 159 ms
I (38738) net: photo 1 of 11 in 824 ms
I (39298) photos: photo 1: fade, 5 frames in 454 ms
I (40048) net: photo 2 of 11 in 1289 ms, ahead of time
I (40938) net: photo 11 of 11 in 892 ms, ahead of time
I (42048) net: photo 3 of 11 in 1102 ms, ahead of time
I (56518) photos: photo 1: followed the finger for 14 frames in 620 ms, let go at 140 px
I (56748) photos: photo 2: from below, 5 frames in 170 ms
I (60008) photos: photo 2: followed the finger for 14 frames in 609 ms, let go at 140 px
I (60258) photos: photo 1: from above, 5 frames in 176 ms
I (62868) photos: photo 1: followed the finger for 6 frames in 263 ms, let go at 40 px
I (63028) photos: photo 1: back to its place, 4 frames in 122 ms
I (66728) photos: photo 1: followed the finger for 35 frames in 1480 ms, let go at 220 px
I (66978) photos: photo 2: from below, 4 frames in 160 ms
I (72118) photos: photo 4: from below, 9 frames in 408 ms
I (74858) photos: photo 3: from above, 9 frames in 438 ms
```

The last two lines are taps on the lower and the upper half. That is 22 to 29 frames a second. A whole frame takes 31 ms to go to the screen, so 32 a second is the most this screen takes.

The same run went through the gestures of every screen. On Weather, ten swipes up from Now showed the seven pages of Hours, then Days, then Alerts, and stopped there. Swipes down went back the same way. On Bus and tram, a swipe up showed page 2 of 2 and a second one stayed there. On Timers and Status, a swipe up and a swipe down changed the page. A swipe to the side from the Photos card opened the Home card on one side and the rest screen on the other.

On the rest screen, a tap on each of the three pictures opened its card: Bus and tram, Home and Photos. A tap on the weather opened the Weather card. With a timer running the pictures were gone, and a tap in their place opened the running timers. With 8 photos in memory and the two pictures of the effect, the board had 6,334 KB of memory free.

The first request for the weather takes about 6 seconds: the TLS handshake, and the Worker asks AEMET. The next ones use the open connection (0.3 to 0.9 s).

**Still to check on the board, by a person:**

- Both door detectors on a real fridge door, and a real recording to train the model.
- That the alarm and the door beep are heard.
- A real finger on each button, and the wake by a hand, by the light and by a move.
- A real finger that moves a photo. The moves here were sent over the network, and `GET /screen.jpg` shows what the apps drew, not what the panel showed while the photo moved.
- A whole day on battery. The battery tests here were forced with the cable in.
- A recording that cannot be sent: the tries every minute and the "Not saved" line were not seen on the board.
- A photo deleted from the bucket while the board still has the old list. The board should ask for a new list at once, but this was not seen on the board.
- The current asleep. It is not measured.

## How it works

| File | |
| --- | --- |
| `ui.c` | One task that reads the touch every 20 ms, turns presses into taps and swipes, calls the open app, moves the timers on, and decides when the board sleeps, what wakes it and when Wi-Fi goes off. Also `GET /kitchen` and the test endpoints |
| `app_rest.c`, `app_timers.c`, `app_alarm.c`, `timers.c` | The rest screen, the Timers app, the alarm, and the three timers in plain C |
| `app_weather.c`, `app_transit.c`, `app_home.c`, `app_photos.c` | The four cards |
| `pcache.c`, `fx.c` | For the Photos card: which photos stay in memory, and the fade and the slide of a photo that comes in. Plain C |
| `net.c` | One task that does every request, one at a time. The answers are parsed into a spare copy and swapped in under a lock, so the screens always read a whole answer. Everything big lives in PSRAM |
| `h2.c`, `h2core.c` | The HTTP/2 client: the TLS part, and the protocol in plain C |
| `kdata.c` | The Worker's text and the bridge's JSON as C structs. Plain C. A number further from 0 than 1,000,000 counts as missing |
| `demo.c` | Made-up data for a build with no Worker. The place is not a real one |
| `fridge.c` | Collects the motion sensor's readings, gives them to a detector and keeps what the Home card shows |
| `door.c`, `door_nn.c`, `door_model.h` | The two detectors and the model's weights. Plain C |
| `record.c`, `app_record.c` | The guided recording, its way to the Worker, and its screen |
| `sensors.c` | From 03-apps, plus the motion sensor's queue |
| `icons.c` | The weather, the battery and the four shortcuts of the rest screen as small pictures, drawn with circles, lines and boxes, so they need no image files |
| `gfx.c`, `ui_draw.c` | The canvas from 03-apps with smooth edges, and what every screen draws with |
| `fonts/make_fonts.py`, `font_inter.h` | Inter as bitmaps with 16 levels of gray. The largest size, 96 px, has only the digits and the colon |
| `sound.c`, `settings.c`, `app_status.c`, `status.c`, `power.c` | From 03-apps, with small changes |

`gfx.c`, `ui.c` and the files in the last row started as copies from 03-apps, as in 04-talk. Three evos now carry them, so the next step for that code is a shared component.

The screen is dark on purpose. It gives less light in a kitchen at night, and white digits on black are easy to read from the other side of the room.

The timers count with the time since boot (`esp_timer`), not with the wall clock. The clock comes from the network a few seconds after boot, and it jumps then. A timer must not jump with it.

## Try next

- Record real sessions on the fridge door and train the model with them.
- Tune the proximity and light limits with the board on the fridge: `GET /kitchen` shows the readings.
- Measure the current asleep with a USB power meter, on battery.
- Give the emulator's virtual BMI270 a queue, so the door detector runs there too.
- Move `gfx.c` and `ui.c` into a shared component for 03-apps, 04-talk and this evo.
