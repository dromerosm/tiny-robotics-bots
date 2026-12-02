# StackChan 17: turn toward movement

[15-follow](../evo-15-follow-talk), with one change: how the robot looks for people. In 15, with no face for 5 s, the head looked at a random spot every few seconds. Here it stays still and watches. When something moves in front of the camera, the head turns toward it. If it finds a face there, it follows the face as before.

The light and proximity sensor next to the camera (LTR553) helps in three cases:

- **Too dark:** the camera's picture is mostly noise, so movement does not count.
- **The light changes a lot** (a lamp goes on or off): the whole picture changes, so the frames around it do not count.
- **Something right in front of the camera** (a hand, about 2 cm away): no turns, and the eyes close.

The radar from 15 is gone, and so is its tap above the eyes. Without the radar, the robot no longer turns on the 5 V of the Grove ports. Everything else is as in 15: talk, record, the camera view, the StickS3 remote, sleep, and the page at `http://stackchan.local/app`.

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

## How it works

```
each frame:  camera -> finder task (core 1): esp-dl face model -> faces
                               |-> motion_find(): 40 x 30 cells -> what moved, and where
face task:   track_step():  a face?      -> follow it (as in 15)
                            no face?     -> motion_step(): turn toward what moved
             light_poll():  every 200 ms -> lux, proximity; a big change of light
                                            -> the next frames don't count
```

- **Cells.** `motion_find()` in `track.c` cuts each 320 x 240 frame into 40 x 30 cells of 8 x 8 pixels. Each cell gets its brightness from 16 of its pixels. A cell changed if its brightness moved by more than 10 (on a scale of 0 to 155) since the last frame, once the average change of all cells is taken away. That average is the camera's own exposure, which moves the whole picture together. The two cell tables take 2.4 KB of PSRAM.
- **What counts as movement.** 6 changed cells or more, but not more than 40 % of the frame. Fewer is noise. More means the whole picture changed: the head moved, or the light did. The head turns so that the center of the changed cells comes to the center of the frame, with the same angles as for a face. Movement already in the middle does not move the head: the face finder sees it there.
- **Only with the head still.** The camera is on the head, so any head move changes the whole picture. After each move, and each time the torque goes off, the next 0.4 s of frames do not count. That time is for the small shake as the head stops, and for the camera's exposure. Both frames in a comparison must come after it.
- **A face wins.** While the head follows a face, movement does nothing.
- **The light sensor** (`light.c`). The LTR553 shares the camera's cable and power. `tr_board` sets it up at boot and after each wake. `light.c` then sets it up its own way. When it sees that `tr_board`'s setup is back (after a wake), it does it again. Light is read with gain x4 (0.25 to 16000 lux) and a new value every 100 ms. Proximity is set up as in [cores3-lite/03-apps](../../cores3-lite/evo-03-apps): 100 mA LED pulses, a reading every 50 ms, gain x16. One read of 7 bytes gives both, every 200 ms, from the face task.
  - **Dark:** below 0.5 lux. On the first evening the sensor read 1 lux, and the camera still saw no false movement, so 3 lux (the first guess) was too strict.
  - **The light changed:** 1.5 times more or less than the last read, and at least 5 lux apart.
  - **Near:** proximity 150 above the lowest reading seen since boot (the reading with nothing in front).
- **The camera view is a mirror.** Tap the left eye, as in 15. The picture is flipped left to right, so when you move right, you move right on the screen. Only the screen gets the flipped picture. The face finder and the movement use the frame as the camera gives it.
- **Servo power.** As in 15, it goes off after a minute with no face. Here a turn toward movement counts too.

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
| `GET /face` | As in 15-follow, plus two lines. `movement:` turns made, turns skipped because of the light or something near, the size of the last movement in cells, and the settings. `light:` lux, the sensor's two channels, the dark limit, and proximity |
| `POST /face?motion=10,6,0.5` | To try movement settings until a restart: the change that makes a cell count, the fewest cells that count, and the lux below which the room is too dark |
| `POST /face?view=face\|status\|track` | Change the screen. No `radar` any more |
| `GET /track.csv` | As in 15-follow, plus `motion` lines (the center of the movement in `cx`, `cy`, the changed cells in `box_w`, and the error in `err_x`, `err_y`), `light_changed` and `near`. No `search` lines any more |
| The rest | As in 15-follow |

## Checked on the robot

On 2026-12-02, in the evening:

- The update over Wi-Fi worked, and the camera and the model started in 0.64 s. 27 KB of internal RAM free at that moment (biggest block 7 KB). 15-follow had 34 KB while following, measured later in a run, so this is not the same moment. To watch.
- The finder: 2 finds per second with no face, 93 ms each, as in 15.
- The light sensor read 1 lux (channels 5 and 9). The camera agreed that the room is dim: brightness 34 of 255, contrast 13.
- With nothing moving, 40 s gave 0 changed cells and no turns. So the camera's noise stays below the cell limit, even in this light.

Not checked yet:

- A person walking past: that the head turns toward them, and then follows their face.
- A hand right in front of the camera: the proximity reading on this robot, and the eyes closing.
- A lamp going on and off: the `light_changed` line, and no turn.
- How long `motion_find()` takes. It reads 19200 pixels from PSRAM per frame. It should be under 2 ms, next to the 93 ms of the face model.
