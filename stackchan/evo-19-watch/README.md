# StackChan 19: look for movement more often

[18-aim](../evo-18-aim), with one change: how the robot sees that something moved when there is no face. In 18 (and 17) it looked 2 times per second, compared each frame with the one before, and one pair was enough for a turn. Here a small module (`watch.c`) looks 10 times per second, compares each frame with the one from 0.4 s before, and asks for 2 frames of the last 3 to agree.

Everything else is as in 18: the face the head follows and where it aims, the zoom, the light sensor, talk, record, the camera view, the StickS3 remote, sleep, and the page at `http://stackchan.local/app`. The controls are the same too.

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | The same as 17-motion |
| **Also needs** | The same as 17-motion: the Workers in [workers/talk-key](../../workers/talk-key) and [workers/rec](../../workers/rec), their URLs and tokens, and the `REMOTE_*` lines for the stick, all in the env file |

## What you learn

- Why the look for movement does not need the face model, and can run more often than it
- Why a frame is better compared with an older one than with the last one
- How a vote over a few frames tells a person from noise
- How to test all that on a computer, with no camera

## What was wrong in 17 and 18

- **Too many turns for nothing.** One pair of frames with a few changed cells was enough. On 2026-12-02 the head turned 20 times in 90 s, and only 3 turns ended with a face.
- **Two looks per second.** With no face the finder sleeps 0.4 s between finds, to save power, and the look for movement was part of the find. Something short was not seen. And to ask for 2 or 3 pairs in a row would have cost 1 to 1.5 s.
- **A long wait after each turn.** Both frames of a pair had to be taken with the head still, and they were 0.5 s apart.

## How it works

```
camera frame (20 per second)
   |
   v
finder task, with no face: one frame every 100 ms
   |-- the cells' brightness (40 x 30) --> watch.c --> "something moved, at x, y"
   |                                                        |
   '-- every 400 ms: the face models (94 ms)                v
                                             face task: turn the head there
```

- **Apart from the face find.** The camera gives 20 frames per second anyway. With no face, the finder takes one every 100 ms and only looks for movement in it. The face models, the costly part, still run every 400 ms.
- **Against 0.4 s before.** `watch.c` keeps the cells of the last 8 frames. Each new frame is compared with the newest one that is 0.4 s old. Something slow changes a cell too little in 0.1 s, but enough in 0.4 s.
- **A short wait after a head move.** Frames taken while the head moved don't count. After the move, any kept frame taken with the head still will do, if it is 0.15 s old.
- **A vote.** A frame shows movement if 6 to 480 cells changed. That is not enough: 2 of the last 3 frames must show it, with the centers at most 10 cells apart. Something that shows in one frame only does not pass. Two changes at far places do not pass.
- **The turn.** As before: the head turns so the center of the movement comes to the middle. Not when a face is in sight, when the room is too dark, when something is right in front of the camera, or when the head itself slipped.

`watch.c` is plain C. `tests/host/test_watch.c` runs it on a computer with made-up frames.

## What we measured

On the robot, 2026-12-11:

| | 18-aim | 19-watch |
| --- | --- | --- |
| Looks for movement with no face | 2 per second | 10.3 per second |
| Finds with no face | 2 per second | 2.0 to 2.2 per second |
| One look for movement | not measured | 6.2 to 6.7 ms |
| Internal RAM free at start | 27 KB | 30 KB |

- One look takes about 6.5 ms, not "under 2 ms" as 17's code guessed. At 10 looks per second that is 6 % of one core.
- With the camera view open, one look took 16 ms. We did not look for the reason. It does not matter much: with the view open the finder is busy with the face models anyway.
- With nobody moving, in 2 minutes: 1 frame with movement, the finder sure 0 times, 0 turns.
- With someone moving in front, in 51 s: 26 frames with movement, the finder sure 11 times, 6 turns.

## Build

```bash
WIFI_ENV=<env file with wifi.env and the REMOTE_* lines> scripts/build.sh stackchan/evo-19-watch
```

Output: `out/stackchan-evo-19-watch-esp32s3.bin` (merged image) and `stackchan/evo-19-watch/build/watch.bin` (app image for updates over Wi-Fi).

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/evo-19-watch/build/watch.bin http://stackchan.local/update
```

Walk past the robot without looking at it: the head turns toward you. Look at it: it follows your face. The rest is as in 18-aim.

| Endpoint | What |
| --- | --- |
| `GET /face` | As in 18-aim, plus a `watch:` line: looks per second and what one costs, the settings, the frames with movement and how many times the finder was sure |
| `POST /face?watch=100,400,2` | To compare until a restart: a look every so many ms (50 to 1000), against the frame from so many ms before (50 to 600), and how many of the last 3 frames must agree (1 to 3). `watch=400,400,1` is about what 17 and 18 did |
| The rest | As in 18-aim |

## Checked on the robot

On 2026-12-11:

- The update over Wi-Fi worked. The camera and the model started in 0.7 s. A find takes 91 to 95 ms with no face, as in 18.
- The head turns toward movement, and the numbers above.

Not checked yet:

- **New rule against old rule.** We did not compare `watch=100,400,2` with `watch=400,400,1` with the same person moving the same way. So we do not know yet if more turns end with a face. That was the reason for this evo.
- **Power.** The robot was on USB, so the battery reading says nothing. On 2026-11-02, 2 finds per second took 136 mA and 12 took 180 mA. The looks here are much cheaper than a find, but nobody measured them.
- **Dim light.** In the test the room was at 0.7 to 0.9 lux, close to the 0.5 lux below which the robot does not turn toward movement. Since its start that day it skipped 135 turns for that (dark, or something near) and made 24.
- The settings (0.4 s, 2 of 3, 10 cells) are the first ones we tried. None was tuned on the robot.
