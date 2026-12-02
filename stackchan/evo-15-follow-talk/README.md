# StackChan 15: follow a face, then talk

[14-record](../evo-14-record), plus a head that follows your face while nobody talks to the robot. The face tracking comes from [11-track](../evo-11-face-track) and the talk from [12-talk](../evo-12-talk). Here they are in the same firmware.

They can't run at the same time. Motors make noise in the microphones. The face finder and the echo canceller need the same core, and both need internal RAM. So they take turns:

- **No talk, no recording.** The camera and the face model run. The head follows the biggest face, and looks around when it sees none. The eyes and the mouth lead the head.
- **A talk or a recording starts.** The finder stops, the camera and the model give their memory back, and the servos lose their power. The head stays where it was: on you. Then the echo canceller starts to work.
- **It ends.** The echo canceller rests, and the head follows again about 0.6 s later.

The speaker is also louder than in 14-record: volume 75 instead of 60, with less microphone gain (21 dB instead of 30).

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | Camera (GC0308), two head servos, both microphones (ES7210), speaker (AW88298), 8 MB PSRAM, screen, touch, head touch |
| **Also needs** | The same as 14-record: the Workers in [workers/talk-key](../../workers/talk-key) and [workers/rec](../../workers/rec), and their URLs and tokens in `wifi.env` |

## What you learn

- How two features that don't fit together can share a small chip by taking turns
- Why internal RAM, not total RAM, is the limit on an ESP32-S3 with PSRAM, and how to measure it
- What can move to PSRAM (task stacks, small allocations) and what can't (the echo canceller, DMA buffers)
- Why a louder speaker needs less microphone gain

## How it works

```
no talk:   camera -> finder task (core 1): esp-dl face model -> where the face is
                                                |
           face task: track_step() -> head servos, eyes and mouth on the screen

a talk:    talk.c calls the quiet hook -> track_quiet(): finder stops, camera and
           model freed, servo power off -> the echo canceller works on core 1
```

- **track.c** is 11-track's finder and head moves, without the glances, and with the changes from 2026-11-30 (see [What changed after it](#what-changed-after-it)). One task owns the camera and the model. It starts them when the face task wants to follow, and stops and frees them when `track_quiet()` asks.
- **talk.c** calls a hook before each talk, test or recording. The hook is `track_quiet()`. It returns only when the camera is off and the servos have no power, so no motor is heard in the talk.
- **The echo canceller** takes its memory once, at boot, and keeps it. It works only during a talk. With no talk, the "cleaned" sound is the average of both microphones as they are, and the recorder gets that.
- **One microphone.** The echo canceller works on microphone a only. On both microphones it takes 136 KB of internal RAM, and on one 92 KB. Those 44 KB are what the camera and the model need.
- **The camera view.** Tap the left eye: the screen shows the camera, 320 x 240, with a box on each face the finder sees (green for the one the head follows) and the center of the frame. It is there to check that following works. With it open the finder works at full speed. It also works with following off: the camera runs, and the head stays still. A tap closes it. A talk, a recording or sleep closes it too, because the camera stops.
- **The radar.** Tap above the eyes, or press **Radar** on the page. It needs the distance sensor on port A (a Unit ToF4M). The head turns from -80 to 80 degrees and back, 5 degrees every 150 ms, and the screen shows a dot for the distance at each angle: half a circle of 2 m, with a ring every 0.5 m. The distance and the angle are on top. The camera and the finder stop while it is open, because the radar moves the head. A tap closes it, and the head goes back to the middle. A talk, a recording or sleep closes it too. The dots are at the head's angle: if the sensor looks to one side, the picture is turned by that much. The code is in `radar.c`.
- **The StickS3 remote.** With [sticks3/02-remote](../../sticks3/evo-02-remote), you move the head by tilting the stick. The stick sends its tilt over ESP-NOW, on the channel of the home Wi-Fi, and `remote.c` listens. While the stick is in remote mode (a message in the last 1.5 s), following stops and the camera rests. While its KEY1 is held, the head goes to the tilt: roll turns it (1.5 degrees of yaw per degree, up to ±80), pitch makes it look up and down (from 5 to 60 degrees, 20 with the stick level). Let go of KEY1 and the head stays where it is. The head also stops if no live message comes for 300 ms. When the stick leaves remote mode, following starts again. The remote does nothing during a talk or a recording, or while the radar or the camera view is open. The stick and the robot are paired and the messages are encrypted, so StackChan takes them only from that stick (see [Pairing](../../sticks3/evo-02-remote/README.md#pairing)). Build 15-follow with the same four `REMOTE_*` lines in the env file as the stick. Each message carries an epoch and a sequence number, and `remote.c` drops one that is not newer than the last (`tr_remote_fresh()`), so a recorded frame sent again does not move the head. `GET /` has a line with the messages received, lost, replayed (dropped as old), and dropped because they came from another address. Flash the stick and the robot together: both need message version 2. On the robot, 2000 messages came in and none were lost, with the Wi-Fi's power save on. ESP-NOW takes about 1 KB of internal RAM.
- **The page** at `http://stackchan.local/app` makes its Face buttons from the lines of `GET /face`: **Start a talk**, **End the talk**, **Record**, **Stop recording**, **Follow faces**, **Don't follow**, **Blink**, and the views **Face**, **Status** and **Faces** (the camera view).
- **`POST /face?follow=0`** stops following. The camera and the model give their memory back, unless the camera view is open. `follow=1` starts it again.
- **Sleep.** The robot does not sleep by itself, but "Sleep now" on the page (`POST /sleep?now=1`) works. The finder, the camera, the servos and the screen stop, as in 11-track. The speaker, the microphones and I2S stop too (`tr_audio_pause()`), so the CPU can use light sleep. A touch wakes the robot. So does a talk or a recording started from the page.

## What we found on the way

The problem was internal RAM. This is what we tried, in order:

| Try | Result |
| --- | --- |
| Free the echo canceller after each talk, and make it again for the next one | The robot restarted at the first talk. After a while the biggest free block of internal RAM is 34 KB, the new echo canceller does not fit, and esp-sr crashes instead of returning an error |
| Keep the echo canceller from boot (136 KB), follow in what is left | 23 KB free with no camera, 6 KB with it, lowest 0 KB. Too little |
| The camera writes its frames straight into PSRAM (`CONFIG_CAMERA_PSRAM_DMA`) | No 32 KB buffer in internal RAM, but the camera timed out on most frames. Undone |
| Allocations above 256 bytes go to PSRAM (2 KB in 14-record) | Only a few KB more. Kept |
| Stacks of the face, finder, send and talk tasks in PSRAM | 22 KB of stacks out of internal RAM. Kept |
| **The echo canceller on one microphone** | **92 KB instead of 136 KB. Now it all fits** |
| The camera's buffer in internal RAM, 8 KB instead of 32 KB | No timeouts, and the finder is as fast as in 11-track. Kept |

### Sleep

At first, "asleep" used more power than 14-record awake: 146 mA. Only the screen and the servos were off. The camera, the finder and the audio kept running, and the finder turned the servos on again for each look.

| Try | Result |
| --- | --- |
| A sleep hook stops the finder, the audio task stops the audio, light sleep on (`CONFIG_PM_ENABLE`) | 45 to 55 mA asleep |
| Light sleep with the CPU powered down (the default) | It takes about 18 KB of internal RAM to save the CPU's state: 19 KB free while following, not 35 KB. Off (`CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=n`). The current asleep stayed in the same range |
| The face task started the camera at the moment sleep cut its power | The camera failed, and following stayed off. `track_step()` now checks again after it takes the lock, and a camera that worked before gets another try after 10 s |
| The reference delay of the echo canceller (79 samples in 12-talk) | After each wake the time from the speaker to the microphones is different: 13 to 140 samples. With 79 and a real delay of 13, only 8 dB of echo went away. Now the delay is 0, so the reference always comes first: 53 to 72 dB once the filter has learned again |

### The face model did not load

esp-sr 2.6.1 gives esp-dl a list of the operations its own models need, and then esp-dl builds only what is on a list. The face model needs others, so it failed to load: `Do not support Concat, please implement and register it first`. `main/face-req.yml` adds the face model's list.

### The speaker and the microphones

More volume alone made things worse. The microphones clip on the robot's own voice, and then the echo canceller can't remove it. `POST /talk?test=aec` plays noise bursts and says how much echo is gone:

| Volume | Microphone gain | Microphone a (rms) | Echo removed |
| --- | --- | --- | --- |
| 60 | 30 dB (14-record) | 15300 | 22 to 33 dB |
| 75 | 24 dB | 15300 | 22 dB |
| **75** | **21 dB** | **10500** | **66 dB** |
| 80 | 21 dB | 20300 | 13 dB |
| 85 | 18 dB | 10300 | 69 dB |
| 100 | 18 dB | 16000 | 21 dB |
| 100 | 12 dB | 8700 | 56 dB |

The echo canceller works while microphone a stays below about 11000 rms. Above 15000 it does not. Each 10 points of volume are about 4 dB. So 14-record's own setting was already at the edge. This example uses 75 and 21 dB. `POST /talk?volume=85&gain=18` tries a louder pair without a new build.

## Build

```bash
WIFI_ENV=../../../m5stack/wifi.env scripts/build.sh stackchan/evo-15-follow-talk
```

Output: `out/stackchan-evo-15-follow-talk-esp32s3.bin` (merged image) and `stackchan/evo-15-follow-talk/build/follow.bin` (app image for updates over Wi-Fi).

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/evo-15-follow-talk/build/follow.bin http://stackchan.local/update
```

Stand in front of the robot: the head turns to you. Tap the left eye to see what the camera and the finder see. Touch the head to talk, and touch it again to end the talk. Tap the right eye to record. Tap above the eyes for the radar. The page has a button for each of these.

| Endpoint | What |
| --- | --- |
| `GET /track.csv` | The record of what following did (`events.c`, see below) |
| `GET /cam` | The camera test: frames per second straight from the camera, brightness and contrast. Then the GC0308 registers for the frame time and the exposure |
| `POST /cam?reg=0x01&val=0x40` | Write one GC0308 register (page 0), to try a setting without a new build. A restart of the camera (a talk, sleep) loads the driver's values again |
| `GET /face` | The view on the screen, the talk, the recording, following on or off, and the finder: faces, time per find, frame age, wait for a frame, finds per second, the follow settings, and frames per second on the screen while the camera view is open |
| `POST /face?half=21,16.5&fix=1&kick=y15` | To compare follow settings until a restart: degrees from the center to the frame's edge (yaw, pitch), the delay fix on or off, and a kick of the head (`y` or `p` and degrees) that following then undoes |
| `POST /face?view=face\|status\|track\|radar` | Change the screen. `track` is the camera view, `radar` the distance sensor's |
| `POST /face?follow=0\|1` | Stop or start following faces |
| `POST /talk?volume=75` | Speaker volume, 0 to 100 |
| `POST /talk?gain=21` | Microphone gain in dB, to try. A recording sets it back to 21 when it ends |
| `GET /talk` | As in 12-talk, plus "echo canceller: at work" or "resting" |
| `POST /sleep?now=1`, `?wake=1` | Sleep now, or wake (tr_web). The page has buttons for both |
| The rest of `/talk`, `/rec` and `/face` | As in 14-record |

## Checked on the robot

On 2026-11-11, on battery:

| | Internal RAM free | Notes |
| --- | --- | --- |
| Following, no face | 34 KB (biggest block 13 KB) | 2.0 finds per second, 82 to 88 ms per find, no camera timeouts |
| In a talk | 54 KB (biggest block 31 KB) | 14-record had 18 KB here |
| Lowest since boot | 19 KB | 14-record: 1 to 5 KB |

- A talk of 17 s from `POST /talk?start=1`: the session opened in 3.7 s, 312 of 312 frames every 10 s, 0 frames lost by the echo canceller, 6.5 ms per frame (10.5 ms on two microphones).
- The camera and the model stop in 7 ms and start again in 0.6 s. Three stops and starts in a row gave the same free memory each time.
- After the talk, the finder was back by itself.
- Echo removed at the new volume and gain, three runs after boot: 55, 47 and 33 dB. After a sleep and a wake: 9 dB in the first run, while the filter learns again, then 56 and 62 dB.
- Battery current, the robot's own 20 s average, at 3.6 to 3.7 V: 191 mA awake and following with no face in sight, 45 to 55 mA asleep (three sleeps of 130 to 150 s).
- Awake again in about 0.2 s. Four sleeps and wakes in a row, each just after an echo test: the finder came back every time.
- A talk started from the page while the robot slept: it woke, and the talk kept real time (312 of 312 frames).
- Every request the page's buttons send answered 200 with the token, and 403 without it. A recording of 14 s: 2 pieces uploaded, 0 retries, 0 s dropped.
- The camera view from the page: 7 to 10 finds per second with it open, about 100 ms per find, and 6 to 10 frames per second on the screen (`GET /face` says both). 33 to 35 KB of internal RAM free. A talk and a sleep closed it. With following off it opened too, and the servos stayed without power.

Not checked yet:

- A person in front of the camera: that the head follows, and that it stays on the person during the talk.
- A real talk at the new gain. The microphones give 9 dB less, so check that the robot still understands you from where you sit.
- The sound of the robot's own voice at volume 75, by ear, and 85 with 18 dB.
- How a recording sounds, and its text. The recorder now gets both microphones with no echo canceller in between.
- The camera view by eye, and the boxes on a real face. The numbers say frames reach the screen, but nobody looked at it yet.
- A long run, and battery use in a talk. Awake it uses more than 14-record (191 mA against about 130 mA): the camera, the face model and the head moves.
- Why asleep is 45 to 55 mA and not 11-track's 32 mA. The amplifier and the ES7210 only go to standby.

## The record (GET /track.csv)

As in [11-track](../evo-11-face-track#the-record-get-trackcsv): the last 16384 events, in PSRAM. A restart clears it. 15-follow adds these. They help to find out why the head moves so much before it centers a face:

- `age_ms` on each find: how old the frame was when the find ended, from the camera's own time stamp (taken when the frame starts).
- `pose` lines: where both servos really are, read at each find with a face that does not move the head. A failed read (the servos have no power) takes 10 ms, so the reads stop until the next move.
- `torque_off` and `power_off` when the head rests, `quiet` when a talk, a recording or sleep stops following, and `kick` for each `POST /face?kick=`.

### First run, 2026-11-30

About 70 s in front of the robot, with the camera view open. The robot searched and found the face. Then the person stayed still, moved left and right, and sat down and stood up.

| | Value |
| --- | --- |
| Age of the frame at the end of a find | **291 ms** (median), 239 to 352 ms (10 % to 90 %). The find itself takes 100 to 125 ms |
| Error once following, yaw | 0.04 (median), 0.22 (90 %) |
| Error once following, pitch | 0.11 (median), 0.24 (90 %) |
| Head moves | 81 yaw, 148 pitch |
| A move, then one the other way within 0.7 s | 1 in yaw, **17 in pitch** |
| Pitch while the torque is off | It does not move: the same reading at every find (8 rests, 2 to 41 reads each) |

What it means:

- **The head does not sink.** With the torque off the pitch servo holds its place, so gravity is not the cause.
- **The frames are old.** A move lasts 150 ms, but the next finds still come from frames taken before or during that move. Each one adds its error again on top of where the head already is, so the steps add up. Going up, three moves in a row took the pitch from 54 to 65 degrees, and then it had to come back down to 62.
- Yaw swings back much less in this run, but it has the same delay.

### What changed after it

| Change | Why |
| --- | --- |
| **A goal from where the head was when the camera took the frame.** The face task keeps the last 8 moves sent on each axis. For a frame taken before the last move ended, the goal is the head's place at that time (on a straight line between the move's start and end) plus the error. If the head stood still since, it is read from the servo, as before | So old frames no longer add a move that was already made |
| **A brake.** A frame that sees the face in the dead zone, while the head still goes somewhere else, stops it where the face is. It can only cut a move short, never turn back | The first version could turn back, and yaw swung: 5.6 turns back a minute instead of 0.9 |
| **18 and 12 degrees became 21 and 16.5.** That is 90 % of half the camera's view (about 47 by 37 degrees, see 11-track) | The old values were kept low on purpose so the head would stop short. With the goals above that is not needed |
| **The newest frame.** With 3 frames and `CAMERA_GRAB_LATEST`, the camera driver keeps up to 2 ready frames and hands out the older one first. The finder now takes any newer one and gives the old one back | Each frame reached the finder one frame (50 ms) late |
| **Servo power off only after a minute with no face.** Before, it went off after each search look. In the rests only the torque goes off | Power on takes 0.86 s, and the face task waits for it: the eyes froze and the first turn toward a new face came late. Before: about 11 power-ons a minute. Now: none in the first minute |

Three runs with a person, the same steps each time. Only the time while the robot followed counts:

| | Run 1 (before) | Run 2 | Run 3 (now) |
| --- | --- | --- | --- |
| Age of the frame at the end of a find (median) | 291 ms | 199 ms | 208 ms |
| Face score (median) | 0.80 | 0.87 | 0.89 |
| Pitch error, median / 90 % | 0.11 / 0.24 | 0.06 / 0.14 | 0.07 / 0.21 |
| Pitch moves a minute | 128 | 43 | 85 |
| Pitch turns back within 0.7 s, a minute | 14.7 | 7.9 | 11.6 |
| Yaw error, median / 90 % | 0.04 / 0.21 | 0.08 / 0.23 | 0.10 / 0.35 |
| Yaw turns back within 0.7 s, a minute | 0.9 | 5.6 | 2.5 |

Run 2 had the brake that could turn back. In run 3 the person moved much more from side to side: 167 yaw moves a minute, against 70 and 91. How the person moves changes these numbers more than the settings do. Still, the frame age and the pitch error got better in both runs.

We also tried a test where the person stays still and the robot turns its own head away (`POST /face?kick=`). It did not help: with the same settings, 24 kicks took from 34 to 1164 ms to settle. With only 4 kicks per setting, the settings could not be told apart.

### Camera and speed, 2026-11-30

`GET /cam` takes 21 frames in a row with no find and gives the camera's own frame rate, plus the brightness and contrast of a frame. On this robot the camera gives **19.9 frames a second** (one every 50 ms), even in a dim room. The camera is not the slow part. The time goes to:

| Part | Time |
| --- | --- |
| Reading the frame out of the camera | about 50 ms |
| Wait from the end of the frame to the finder (median) | about 25 ms (it was about 75 ms with the older frame) |
| The find | 95 ms with no face, 105 to 120 ms with one |

Espressif gives 36 ms for MSR and 6.6 ms for each MNP check, on a chip with octal PSRAM. The CoreS3 has quad PSRAM, and the model reads its weights from it. That is why the find is slower here.

What we tried and did not keep:

| Try | Result |
| --- | --- |
| Frames of 160 x 120 instead of 320 x 240. The first model (MSR) works at 160 x 120 anyway (the log says `MSR input 120 x 160 x 3`) | Find 78 ms instead of 94, and the camera's copy task 7 % of a core instead of 24 %. But the second model (MNP) checks each face cut from the frame, and in a small frame a face far away has too few pixels: the person had to come closer. Back to 320 x 240 |
| 64-byte data cache lines (`CONFIG_ESP32S3_DATA_CACHE_LINE_64B`) | The frames came out grey and no face was found. The find looked faster (81 ms) only because a flat frame has nothing to check. Undone. The camera test now gives the contrast too: about 75 on a good frame |
| Less horizontal blanking on the GC0308 (register 0x01 0x40, 0x0F 0x00, anti-flicker step 0xE3 0x9E for 50 Hz light) | 26.3 frames a second instead of 19.9, but frames only 10 ms younger, and the find did not change. More copying, and a risk of flicker. Not kept. `POST /cam?reg=&val=` can set it again to try |
| The other face models in the package (ESPDet 224 and 416) | Slower, 130 and 444 ms by Espressif's numbers |
| Flash in QIO mode | Not needed: the model copies its weights from flash to PSRAM when it loads, so the flash speed only counts for those 0.6 s |

### Battery and talk, 2026-11-30

The robot's own current readings, every 2 s, the median:

| | Current |
| --- | --- |
| Following a face | 183 mA |
| Following off, servos off | 119 mA |
| Following off, servos on with no torque | 143 mA (the servo power costs 24 mA) |
| Asleep | 16 mA (single readings, not the 20 s average used above, so not the same measure) |

So keeping the servo power on for the first minute with no face costs 24 mA, only during that minute.

A 15 s talk from `POST /talk?start=1`: the session opened in 4.3 s, 312 of 312 frames, 0 frames lost by the echo canceller, 5.2 to 7.7 ms per frame. Internal RAM: 49 to 50 KB free in the talk (biggest block 31 KB), 30 KB while following (biggest block 7 to 9 KB), 14 KB the lowest since boot (19 KB on 2026-11-11). Following came back by itself after the talk.

## Try next

- Many more kicks per setting (about 20), to choose the gains with numbers.
- After a minute with no face the servo power still goes off between search looks, and each look waits 0.86 s again. Look less often after that minute, or power the servos on in another task.
- Follow with the eyes only during a talk. The camera would have to run next to the echo canceller: check the RAM first.
- Free more internal RAM, and try the echo canceller on both microphones again.

## Note (2026-11-29)

`tr_board` changed during the CoreS3 Lite work: the AXP2101 charging setup, a lock on the AW9523 pins, screen clipping and locking, audio that can retry a failed start, and `TR_TOF_TOO_CLOSE`. On 2026-11-30 this example ran with those changes on StackChan: following, a talk, sleep and waking all worked (see above). See [tr_board](../../components/tr_board/README.md#on-a-cores3-lite-2026-11-29).

2026-11-30: `tr_audio_pause()` now lets GPIO0 go while paused, so the CoreS3's green LED (LED2, next to RESET, wired to GPIO0, which is also the audio MCLK) is off when there is no sound, and MCLK comes back on resume. Tested on the CoreS3 Lite (03-apps); not yet on StackChan.

2026-11-30: `tr_sensors_init()` now turns off the AXP2101's power-off on a DC-DC dip (REG 23 bits 0-4), as M5Unified sets the CoreS3. On the CoreS3 Lite loud speech on a low battery turned the board off. Not yet tested on StackChan.
