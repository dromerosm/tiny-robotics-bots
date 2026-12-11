# StackChan 17: turn toward movement

[15-follow](../evo-15-follow-talk), with one change: how the robot looks for people. In 15, with no face for 5 s, the head looked at a random spot every few seconds. Here it stays still and watches. When something moves in front of the camera, the head turns toward it. If it finds a face there, it follows the face as before.

The light and proximity sensor next to the camera (LTR553) helps in two cases:

- **Too dark:** the camera's picture is mostly noise, so movement does not count.
- **Something right in front of the camera** (a hand, 1 to 2 cm away): no turns, and the eyes close.

On StackChan this sensor sits behind the front cover and gets very little light. See [Checked on the robot](#checked-on-the-robot).

Faces far away are found more often than in 15. The face model shrinks each frame to half, so this evo also looks in a crop of the middle of the frame, at full size: a zoom of 2. See [The zoom](#the-zoom).

The radar from 15 is gone, and so is its tap above the eyes. Without the radar, the robot no longer turns on the 5 V of the Grove ports. Everything else is as in 15: talk, record, the camera view, the StickS3 remote, sleep, and the page at `http://stackchan.local/app`.

### Controls

The controls are not the same as in 15. Now each one does one thing:

- **Tap the mouth** to start a talk. Tap it again to end it. In 15, a touch on the head did this.
- **Touch the head** and the robot is happy: its eyes turn into `^ ^` for 1.5 s. Nothing else happens.
- **Hold a hand in front of the camera** (1 to 2 cm) for 1 s to open the status screen. Do it again, or tap X, to close it. In 15, a tap on the mouth opened it.
- **Tap the left eye** for the camera view, and **the right eye** to record, as in 15.

The 12 side LEDs show the talk, like the face's color:

- **Connecting:** yellow. One more LED lights on each side every 200 ms, then it starts again.
- **Listening:** all blue, and they stay on.
- **No talk:** off.

The LEDs need USB power or a battery at 3.6 V or more. Below that they stay off.

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | Camera (GC0308), light and proximity sensor (LTR553), two head servos, both microphones (ES7210), speaker (AW88298), 8 MB PSRAM, screen, touch, head touch |
| **Also needs** | The same as 15-follow: the Workers in [workers/talk-key](../../workers/talk-key) and [workers/rec](../../workers/rec), their URLs and tokens, and the `REMOTE_*` lines for the stick, all in the env file |

## What you learn

- How to find movement with a camera that sits on a moving head: compare frames only while the head is still
- How to make frame differences cheap: small cells instead of pixels, and the change of the whole frame taken away
- How a second, simple sensor can tell when a camera's picture should not be trusted
- Why a face model that works at 160 x 120 misses faces far away, and how a crop fixes that for free

## How it works

```
each frame:  camera -> finder task (core 1): esp-dl face model -> faces
                               |-> motion_find(): 40 x 30 cells -> what moved, and where
face task:   track_step():  a face?      -> follow it (as in 15)
                            no face?     -> motion_step(): turn toward what moved
             light_poll():  every 200 ms -> lux, proximity: too dark? something near?
```

- **Cells.** `motion_find()` in `track.c` cuts each 320 x 240 frame into 40 x 30 cells of 8 x 8 pixels. Each cell gets its brightness from 16 of its pixels. A cell changed if its brightness moved by more than 10 (on a scale of 0 to 155) since the last frame, once the average change of all cells is taken away. That average is the camera's own exposure, which moves the whole picture together. The two cell tables take 2.4 KB of PSRAM.
- **What counts as movement.** 6 changed cells or more, but not more than 40 % of the frame. Fewer is noise. More means the whole picture changed: the head moved, or the light did. The head turns so that the center of the changed cells comes to the center of the frame, with the same angles as for a face. Movement already in the middle does not move the head: the face finder sees it there.
- **Only with the head still.** The camera is on the head, so any head move changes the whole picture. After each move, the next 0.4 s of frames do not count. That time is for the small shake as the head stops, and for the camera's exposure. Both frames in a comparison must come after it.
- **The head slips.** When the torque goes off after a move, the head sinks about 1 degree, slowly, over several seconds. The camera saw that as movement, and the head turned again and again: one push of the head, with nobody in front, gave 7 turns in a row, one every 2 s. Two things stop it now. Frames of the 2.5 s after the torque goes off do not count. And at each find the face task reads both servos: if the head moved more than 0.3 degrees since the last find, the movement in that frame is the head's own, and it does not count. After this, a push gave 0 to 2 turns instead of 7.
- **A hand that goes away.** When something leaves the front of the camera, the frames with it and without it differ. That is not movement in the room, so the next 0.4 s of frames do not count either.
- **A face wins.** While the head follows a face, movement does nothing.
- **The light sensor** (`light.c`). The LTR553 shares the camera's cable and power. `tr_board` sets it up at boot and after each wake. `light.c` then sets it up its own way. When it sees that `tr_board`'s setup is back (after a wake), it does it again. Light is read with gain x4 (0.25 to 16000 lux) and a new value every 100 ms. Proximity is set up as in [cores3-lite/03-apps](../../cores3-lite/evo-03-apps): 100 mA LED pulses, a reading every 50 ms, gain x16. One read of 7 bytes gives both, every 200 ms, from the face task.
  - **Dark:** below 0.5 lux. On the first evening the sensor read 1 lux, and the camera still saw no false movement, so 3 lux (the first guess) was too strict.
  - **Near:** proximity 30 above the lowest reading seen since boot (the reading with nothing in front). The first guess was 150, but behind the cover a hand gives only 40 to 270.
  - **No check for a change of light.** The first version had one, but behind the cover a room lamp moved the reading only from 0.9 to 1.7 lux, 3 to 7 counts. At that level a lamp and noise look the same. The camera copes with a change of light itself: it takes away the change of the whole frame, and it ignores a change of more than 40 % of the frame.
- **The camera view is a mirror.** Tap the left eye, as in 15. The picture is flipped left to right, so when you move right, you move right on the screen. Only the screen gets the flipped picture. The face finder and the movement use the frame as the camera gives it.
- **Servo power.** As in 15, it goes off after a minute with no face. Here a turn toward movement counts too.

## The zoom

The face model has two steps. The first one (MSR) looks for places that may be a face, and it works at 160 x 120: the log says `MSR input 120 x 160 x 3`. So each 320 x 240 frame is shrunk to half before it looks. A face 3 m away is about 40 pixels wide in the frame, and only 20 for MSR. That is too small.

- **The crop.** With no face, finds take turns: the whole frame, then a 160 x 120 crop of its middle. The crop goes into MSR as it is, so every face in it has twice the pixels on each side. It costs nothing more: MSR gets the same size, and a find still takes about 94 ms. The middle is where the head turns the movement to, so the crop looks where something moved.
- **A face in the crop** keeps the zoom on it: the next crops have the face in their center. The zoom ends when the face is lost, or when it is 64 pixels wide or more (then the whole frame is enough).
- **The scores.** MSR needs a score of 0.35 now, not Espressif's 0.5. The second step (MNP) still checks each place with 0.5, so a place must still look like a face.
- **In the camera view** a grey box shows the crop, when the find used it.
- **The noise.** `GET /face` says how noisy the camera is: the average change of a cell between two frames, with the head still and nothing that counts as movement. Under 0.5 in all our tests, while a cell needs a change of 10 to count.

### What we tried

On 2026-12-02, in the evening, a person 3 m from the robot, facing it and still, 35 s for each setting:

| Setting | Finds with a face |
| --- | --- |
| No zoom, MSR 0.5 (as in 15) | 0 |
| Zoom, MSR 0.5 | 5 |
| **Zoom, MSR 0.35** | **14** |

The faces were 33 to 51 pixels wide in the frame, with scores of 0.69 to 1.0. It is one short test for each setting, so the numbers are a first look. `POST /face?zoom=0&score=0.5,0.5` brings back 15's way, to compare again.

**Fewer frames per second, for less noise: not used.** In a dim room the camera already exposes each frame as long as it can (480 lines) and then adds gain, which is noise. With the frame made longer (10 frames per second, up to 960 lines, through `POST /cam`), the camera did use the longer time. But the noise stayed the same: 0.36 and 0.37 at 10 frames per second, 0.36 and 0.36 at 20. The light in the room changed during the test, so the contrast numbers do not compare. With no gain, and frames twice as old while the head follows a face, it stays at 20. **More light** helps the most, for the noise and for faces far away.

### Another face model and a bigger data cache: not used

On 2026-12-11 we tried the other face model in the package, ESPDet-Pico at 224 x 224. It has one step, not two. A test build could change the model while it ran, with `POST /face?model=msr|pico`. Espressif gives 137 ms for a find on its own board, and a better score on its test set: 0.50 against 0.37.

The time of one find, on the robot:

| | Data cache of 32 KB (as now) | Data cache of 64 KB |
| --- | --- | --- |
| MSR + MNP, no face | 94 to 95 ms | 87 to 90 ms |
| ESPDet-Pico | 401 to 405 ms, no face | 357 ms, with a face |
| Internal RAM free once the camera and MSR + MNP are up | 24 to 27 KB | 5 KB (biggest block 1 KB) |

- **ESPDet-Pico is 4 times slower here.** It gives 2 finds per second at most, and following needs about 12. It did find a face 65 pixels wide, with scores of 0.89 to 0.91. A face 3 m away was not tried. The app grows from 2.06 to 2.68 MB, and `face-req.yml` needs five more operations: Add, MaxPool, RequantizeLinear, Resize and Split.
- **The 64 KB data cache** (`CONFIG_ESP32S3_DATA_CACHE_64KB`, with lines of 32 bytes) is what Espressif's timings use. The camera's frames stayed good: 19.9 frames per second, contrast 22. But a find was only 7 % faster with MSR + MNP and 11 % with ESPDet-Pico, and the internal RAM free fell from 24 to 5 KB. A talk needs that RAM.
- **Each number comes from one short test,** in a dim room (1.2 lux at the sensor). The ESPDet-Pico times were taken with the camera view open.

The test build also froze the screen. It loaded a model while the camera view was drawing, and two sends to the screen failed. The fault was in `tr_lcd.c`: after a send that failed, the screen waited for ever. Pull request 25 fixes it.

## Smoother moves

The head moved in jumps. The servos (SCS0009) move at one speed and stop hard: they have no ramp. And each follow move took 150 ms, while the next goal came about 180 ms later. So the head stopped and started about 5 times a second. Also, 19 % of the moves turned back, because the face's box moves about 2 degrees from frame to frame.

What changed:

- **Longer follow moves.** A follow move takes 250 ms or more. The next goal comes before it ends, so the head keeps moving.
- **Part of the way.** Each move goes 65 % of the way to the face, not all of it. The box's noise moves the head less.
- **Two dead zones.** The head starts to follow when the face is 0.15 from the center, and stops at 0.08.
- **Slower turns toward movement:** 50 ms per degree, 400 ms or more, as 15's search looks.
- **The torque stays on** for 10 s after a turn toward movement. Before, it went off 0.3 s after each turn, and the head sank. Holding costs about 15 mA (236 against 221 mA, a few readings).

One minute with the new settings and one with the old, the same person moving the head the same way, about 1 m from the robot:

| | New | Old |
| --- | --- | --- |
| Finds with a face | 464 | 463 |
| Stops between moves | **17 a minute** | 83 a minute |
| Moves that turn back | 5 % | 7 % |
| Face error, yaw (median / 90 %) | 0.22 / 0.36 | 0.22 / 0.32 |
| Face error, pitch (median / 90 %) | 0.08 / 0.21 | 0.08 / 0.20 |

The face stays as centered as before, with a fifth of the stops. `POST /face?smooth=150,1,0.15` brings back the old way, to compare again.

## Build

```bash
WIFI_ENV=<env file with wifi.env and the REMOTE_* lines> scripts/build.sh stackchan/evo-17-motion
```

Output: `out/stackchan-evo-17-motion-esp32s3.bin` (merged image) and `stackchan/evo-17-motion/build/motion.bin` (app image for updates over Wi-Fi).

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/evo-17-motion/build/motion.bin http://stackchan.local/update
```

Walk past the robot, or wave a hand at the side of its view: the head turns toward you. Put a hand right in front of the camera: the eyes close. The rest is as in 15-follow.

| Endpoint | What |
| --- | --- |
| `GET /face` | As in 15-follow, plus three lines. `zoom:` on or off, the finds with a face in the crop and in the whole frame, the scores, and the camera's noise. `movement:` turns made, turns skipped because it was too dark or something was near, frames skipped because the head slipped, the size of the last movement in cells, and the settings. `light:` lux, the sensor's two channels, the dark limit, proximity and the near limit |
| `POST /face?smooth=250,0.65,0.08` | To compare follow settings until a restart: the shortest follow move in ms, the part of the way to the face each move goes, and where following stops |
| `POST /face?zoom=0\|1&score=0.35,0.5` | To compare until a restart: the crop off or on, and the score each face model needs (MSR, MNP) |
| `POST /face?motion=10,6,0.5,2500,30` | To try movement settings until a restart: the change that makes a cell count, the fewest cells that count, the lux below which the room is too dark, the wait in ms after the torque goes off, and how far above the empty reading proximity counts as near |
| `POST /face?view=face\|status\|track` | Change the screen. No `radar` any more |
| `GET /track.csv` | As in 15-follow, plus `motion` lines (the center of the movement in `cx`, `cy`, the changed cells in `box_w`, and the error in `err_x`, `err_y`), `near`, and `pose` lines when the head slipped. No `search` lines any more |
| The rest | As in 15-follow |

## Checked on the robot

On 2026-12-02, in the evening:

- The update over Wi-Fi worked, and the camera and the model started in 0.64 s. 27 KB of internal RAM free at that moment (biggest block 7 KB). 15-follow had 34 KB while following, measured later in a run, so this is not the same moment. To watch.
- The finder: 2 finds per second with no face, 93 ms each, as in 15.
- With nothing moving, 40 s gave 0 changed cells and no turns. So the camera's noise stays below the cell limit, even in this light.
- **A person walking past,** in a test of 90 s: 20 turns. Most were 42 to 164 cells, far above the 6 that count. Three times the robot found the face right after a turn, and then followed it.
- **The head slipping** (see [How it works](#how-it-works)): 7 turns after a push of the head before the fix, 0 to 2 after it.
- **The light sensor** read 1 lux in a lit room (channels 3 to 7 and 9 to 14). The camera agreed that the room is dim: brightness 34 of 255, contrast 13. A room lamp off and on moved it only from 0.9 to 1.7 lux. A hand very close made it 0.0 lux.
- **A hand in front of the camera:** proximity 40 to 270, against 0 to 11 with nothing there. With the near limit at 30, all of it counted as near, and 5 turns were skipped. Some turns still came right after the hand went away. The 0.4 s that now follow it are not tested yet.
- **The camera view** is a mirror: checked by eye.
- **A face 3 m away:** found in 14 finds in 35 s with the zoom and MSR at 0.35, and in none without the zoom (see [What we tried](#what-we-tried)).

Not checked yet:

- That the eyes close with a hand in front, by eye.
- That no turn follows when a hand goes away (the last change).
- How long `motion_find()` takes. It reads 19200 pixels from PSRAM per frame. It should be under 2 ms, next to the 93 ms of the face model.
- The sensor in daylight.
