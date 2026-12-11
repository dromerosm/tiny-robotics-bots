# StackChan 18: keep to one face

[17-motion](../evo-17-motion), with one change: how the head picks the face it follows, and where it aims. In 17 the head went to the biggest box of each find, as it came. Here a small filter (`aim.c`) keeps to one face, smooths its place, and aims at where the face is now, not where it was when the camera took the frame.

Everything else is as in 17: the turn toward movement, the zoom, the light sensor, talk, record, the camera view, the StickS3 remote, sleep, and the page at `http://stackchan.local/app`. The controls are the same too.

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | The same as 17-motion |
| **Also needs** | The same as 17-motion: the Workers in [workers/talk-key](../../workers/talk-key) and [workers/rec](../../workers/rec), their URLs and tokens, and the `REMOTE_*` lines for the stick, all in the env file |

## What you learn

- Why a face must be tracked as an angle in the room, not as a place in the frame, when the camera sits on a moving head
- How an alpha-beta filter gives a smooth place and a speed from noisy finds
- How to keep to one face when the finder gives several
- How to test a filter on a computer, with no robot

## What was wrong in 17

- **Two people.** The head followed the biggest box of each find. Two faces of about the same size could take turns, and the head went from one to the other.
- **Noise.** The box moves about 2 degrees from find to find, with the face still. 17 hid that with a move of only 65 % of the way and two dead zones.
- **Old frames.** A frame is about 0.2 s old when its find ends. The head aimed at where a moving face was.

## How it works

```
finder task:  camera -> face model -> all the faces of the frame (up to 4)
face task:    each face -> its angle in the room
              aim_update(): which one is ours? -> alpha-beta filter
              aim_at(now):  where is it now?   -> follow_axis(), as in 17
```

- **Angles in the room.** A face's angle is where the head was when the camera took the frame, plus where the face was in that frame. The head's own moves change the second part and not the sum, so a still face stays still for the filter. `track.c` already knew where the head was at each frame (17's delay fix).
- **Which face.** The first face is the biggest one. After that, each find's faces are compared with where the filter expects ours. The nearest one within 8 degrees (plus 40 degrees for each second since the last find) is ours.
- **Another face takes over** in two cases. It is 1.5 times as wide as ours for 6 finds in a row, about half a second: someone came clearly closer and stayed. Or ours was in none of the last 3 finds, while other faces were.
- **The filter.** For yaw and for pitch it keeps an angle and a speed. Each find moves the angle half of the way to the new value (alpha 0.5) and corrects the speed a little (beta 0.1). The speed stays under 60 degrees per second.
- **Where it is now.** The head aims at the angle plus the speed times the frame's age, but never more than 0.3 s ahead. A wrong speed must not send the head far.
- **The rest is 17's.** The move still goes 65 % of the way, and the two dead zones are the same. They now work on the filter's answer.
- **The record.** `GET /track.csv` has a new `aim` line for each find with our face: its place among the find's faces (0 is the biggest), its box, where the head aims, and its angle in the room before the filter. With two lines for each find, the record now holds about 10 minutes, not 20.

The filter is plain C with no ESP-IDF in it. `tests/host/test_aim.c` runs it on a computer: a still face with noise, a face that moves at 20 degrees per second, two faces, a bigger face that comes and stays, and finds that miss our face.

## What we measured

On 2026-12-11, one person about 1 m from the robot, moving the head from side to side, with the camera view open (7.5 finds per second). One minute for each setting, twice: first with the aim and then without it, then the other way round. `POST /face?aim=0` gives 17's way.

| | Aim, run 1 | 17's way, run 1 | 17's way, run 2 | Aim, run 2 |
| --- | --- | --- | --- | --- |
| Finds with a face | 407 | 415 | 415 | 408 |
| Face error, yaw (median / 90 %) | **0.11** / 0.31 | 0.15 / 0.43 | 0.14 / 0.42 | **0.07** / 0.41 |
| Face error, pitch (median / 90 %) | 0.04 / 0.11 | 0.06 / 0.15 | 0.04 / 0.21 | 0.06 / 0.15 |
| Yaw stops between moves, a minute | 16 | 26 | 21 | 18 |
| Yaw moves that turn back | 5.6 % | 8.1 % | 9.0 % | 7.3 % |
| Pitch moves that turn back | 17 % | 31 % | 22 % | 13 % |

The face error is how far the face's box is from the center of the frame, from 0 (center) to 1 (edge). With the aim, the face stays nearer to the center from side to side, and fewer moves turn back. Up and down there is no clear change. The person did not move the same way in each minute, so read the numbers as a first look.

## Build

```bash
WIFI_ENV=<env file with wifi.env and the REMOTE_* lines> scripts/build.sh stackchan/evo-18-aim
```

Output: `out/stackchan-evo-18-aim-esp32s3.bin` (merged image) and `stackchan/evo-18-aim/build/aim.bin` (app image for updates over Wi-Fi).

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/evo-18-aim/build/aim.bin http://stackchan.local/update
```

Stand in front of the robot and move from side to side: the head follows. The rest is as in 17-motion.

| Endpoint | What |
| --- | --- |
| `GET /face` | As in 17-motion, plus an `aim:` line: on or off, alpha, beta, and how far ahead it looks at most |
| `POST /face?aim=1,0.5,0.1,300` | To compare until a restart: the aim on (1) or off (0, 17's way), the filter's alpha and beta, and the longest look ahead in ms. `aim=0` alone turns it off |
| `GET /track.csv` | As in 17-motion, plus the `aim` lines |
| The rest | As in 17-motion |

## Checked on the robot

On 2026-12-11:

- The update over Wi-Fi worked. The camera and the model started in 0.65 s, with 27 KB of internal RAM free (biggest block 7 KB), as in 17. A find takes 94 ms with no face.
- The head follows a face with the aim on, and the numbers above.

Not checked yet:

- **Two people.** The rules for which face to follow are tested on a computer only. In the test on the robot there was one face.
- The settings (alpha, beta, the gate, the look ahead) are the first ones we tried. None was tuned on the robot.
- A person who walks past fast, and a face far away in the zoom.
- The zoom's crop still goes to the biggest face, not to the one the head follows. With two faces far away, they may not be the same.
