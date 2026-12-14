# StackChan bench 01: our way against M5Stack's

A bench is not an evo: it adds nothing new to the robot. It puts two ways of doing the same thing on the same robot and measures them.

This one compares two things:

- **Following a face.** Ours ([18-aim](../evo-18-aim) and the follow moves of [17-motion](../evo-17-motion)) against the face tracking example that M5Stack ships with UiFlow2.
- **Looking for people when there is no face.** Ours (turn toward movement, [19-watch](../evo-19-watch)) against what M5Stack's code does with no face: go back to the middle (the UiFlow2 example), or look at a random spot every 4 to 8 s (the factory firmware).

The firmware is [20-sleep](../evo-20-sleep) with two switches. You change them while it runs, with one request, and the robot's record says which was on. So both ways use the same robot, camera, face model, servos and record.

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | The same as 17-motion |
| **Also needs** | The same as 17-motion: the Workers, their URLs and tokens, and the `REMOTE_*` lines, all in the env file |

## What M5Stack's code does

We read it on 2026-12-14. Both sources are under the MIT license.

**The UiFlow2 example** ([stackchan_face_tracking_example.py](https://github.com/m5stack/uiflow-micropython/blob/master/examples/controllers/stackchan/stackchan_face_tracking_example.py)) is the only face tracking M5Stack gives for StackChan. It is MicroPython, and it uses the same face model as we do (Espressif's `human_face_detect`). For each frame:

- It takes the first face the model gives, and where its center is in the frame: -1 to 1 on each axis.
- An error under 0.06 counts as 0.
- The goal is 135 degrees of yaw times the error. For pitch it is 45 degrees, minus 45 times the error.
- The head goes 10 % of the way from its last goal to the new one, in a move of 100 ms.
- After 20 frames with no face, the head goes back to the middle (yaw 0, pitch 45), once.

The goal comes from the error alone, not from where the head is. So the head rests at the place where 135 degrees times the error is its own angle, and a face to the side never comes to the center of the frame. For a face 30 degrees to the side, that is 0.19 from the center.

**The factory firmware** ([m5stack/StackChan](https://github.com/m5stack/StackChan)) does not look for faces on the robot. The camera's frames go to the phone app. Its motion detector reads the accelerometer, to feel a shake. With nothing to do, the head looks at a random spot every 4 to 8 s ([idle_motion.h](https://github.com/m5stack/StackChan/blob/main/firmware/main/stackchan/modifiers/idle_motion.h)).

So M5Stack has no camera movement detection to compare ours with. What we can compare is what the robot does with no face, and how soon it finds a person then.

## The two switches

`POST /face?bench=<follow>,<search>` (token needed). One name alone changes only that one. A restart brings back `ours,watch`.

| Follow | What |
| --- | --- |
| `ours` | As 20-sleep: the head keeps to one face, smooths its place, aims at where it is now, and moves 65 % of the way. The zoom is on, and the first face model needs a score of 0.35 |
| `official` | The example's rule, as above. Also its way of finding: the first face the model gives, in the whole frame, with the model's own scores (0.5 and 0.5), and a find on every frame |

| Search | What |
| --- | --- |
| `watch` | As 20-sleep: with no face, 2 finds and 10 looks for movement per second, and the head turns toward what moved |
| `home` | The example's: after 20 finds with no face, back to the middle. A find on every frame |
| `idle` | The factory firmware's: a random look every 4 to 8 s, and none while a face is followed. A find on every frame. The looks are the same in every run |

`official,home` is the whole UiFlow2 example. `ours,watch` is 20-sleep. To compare only the search, keep the follow rule the same: `ours,watch`, `ours,home`, `ours,idle`.

## What is not the same as M5Stack's

- **The speed.** M5Stack's rule runs here at the speed of our finder: about 12 finds per second with a face. The example is MicroPython, and it draws each frame on the screen. We did not measure how fast it runs on the robot. Its 10 % step is for each find, so at fewer finds per second the head is slower and steadier.
- **The range.** The example lets yaw go to 135 degrees and pitch from 0 to 90. Here the moves stay in our safe range: 80 degrees of yaw, pitch 5 to 85.
- **The yaw sign.** The example turns the head to a smaller angle for a face on the right. On our frames that is away from the face, so we use the other sign. We think its frames are mirrored. Not checked.
- **The idle moves.** The factory firmware moves the head with a spring, 50 times per second. We send one move that takes about as long (0.5 to 1.4 s). The place and the time of each look are as in the firmware.
- **The torque.** With `official` or `home` the head holds, as in the example. In the other modes it goes off 2 s after a move, as in 20-sleep.
- **The look for movement** still runs on each frame in every mode (6.5 ms), also when nothing uses it.

## What the bench has

| Part | What it is for |
| --- | --- |
| `main/official.c` | M5Stack's follow rule and idle moves, in plain C, with their numbers |
| `main/follow.c` | Our follow rule, moved out of `track.c` so a computer can run it too |
| `tests/host/test_bench.c` | Checks both against numbers worked out by hand. `scripts/test-host.sh` runs it |
| `sim/sim.c`, `sim/run.sh` | Both follow rules on a computer, with a made-up face, camera and servo |
| `run.sh` | Runs a test on the robot: sets each mode in turn and saves the record |
| `analyze.py` | The numbers of each run, from the record |

## On a computer: the simulation

```bash
stackchan/bench-01-official/sim/run.sh
```

One axis (yaw), 60 s for each scene. The two rules are the robot's own code. The rest is a simple model: a face that is a point, a camera that sees 23.5 degrees to each side and whose finds come 180 ms late with 1 degree of noise, and a servo that moves in a straight line. So these numbers say how the two rules differ. They do not say what the robot will do.

The face error is how far the face is from the center of the frame, from 0 (center) to 1 (edge).

| Scene | | Face error (median / 90 %) | Moves that turn back | The head moves, degrees a minute |
| --- | --- | --- | --- | --- |
| Still, in front | Ours | **0.00** / 0.00 | 0 % | **0** |
| | Official | 0.03 / 0.13 | 19 % | 494 |
| Still, 30 degrees to the side | Ours | **0.02** / 0.05 | 0 % | **2** |
| | Official | 0.19 / 0.35 | 21 % | 1025 |
| Still, 60 degrees to the side | Ours | **0.02** / 0.03 | 0 % | **1** |
| | Official | 0.38 / 0.49 | 23 % | 771 |
| Side to side at 10 degrees per second | Ours | 0.23 / 0.25 | 1 % | 582 |
| | Official | **0.14** / 0.31 | 19 % | 1008 |
| Side to side at 20 degrees per second | Ours | 0.47 / 0.49 | 2 % | 1097 |
| | Official | **0.20** / 0.43 | 18 % | 1826 |
| Side to side at 40 degrees per second | Ours | 0.92 / 1.96, out of the frame 40 % of the time | 8 % | 759 |
| | Official | **0.28** / 0.55 | 18 % | 2459 |
| A sway of 15 degrees every 3 s | Ours | 0.48 / 0.67 | 6 % | 1081 |
| | Official | **0.13** / 0.28 | 13 % | 1346 |

"Official" here runs at our speed, 12 finds per second. The script also prints a guess at a slower loop (6 finds per second).

What the simulation says:

- **A face that stays still: ours is better.** Ours brings the face to the center and then the head does not move. M5Stack's rule leaves the face off the center, more the farther to the side it is, and the head never rests: each find moves it, and one move in five turns back.
- **A face that moves: M5Stack's rule is closer.** Ours runs about half a second behind the face, and at 40 degrees per second it loses it. M5Stack's rule runs a quarter to a third of a second behind. The price is a head that moves about one and a half times as much as the face.
- **Why ours is behind.** Each of our moves goes 65 % of the way, takes 250 ms or more, and a new one replaces it after 83 ms. And the goal is counted from where the head was when the camera took the frame. We set both for a calm head (17-motion). If the robot shows the same, this is the first thing to change.

## On the robot

The simulation is only a model, so the test on the robot decides. Keep the robot on USB power, so it does not sleep. One person is enough.

```bash
ROBOT=http://stackchan.local TOKEN=<token> stackchan/bench-01-official/run.sh follow
python3 stackchan/bench-01-official/analyze.py bench-follow-<time>.csv
```

`run.sh` says the name of each run when it starts (on a Mac), waits a minute, and at the end saves `/track.csv`. `SECONDS_EACH=90` makes each run longer.

**`run.sh follow`** (4 minutes): ours, official, official, ours. Stand about 1 m from the robot. In each minute do the same three things, 20 s each: stay still in front, stay still well to one side, and walk slowly from side to side. Read from the result: the face error, the yaw moves that turn back, and how many degrees the head moves a minute.

**`run.sh search`** (6 minutes): watch, home, idle, idle, home, watch, all with our follow rule. In each minute walk past the robot the same way, the same number of times: in from one side, across its view at about 2 m without looking at it, out at the other side, then wait out of its view. A metronome or a timer helps. Read from the result: the time with a face, how many times a face was found, and how many turns ended with a face.

`POST /face?mark=1` adds a `mark` line to the record, for a moment you want to find again.

The camera view on the robot's screen changes the speed of the finder. Keep the face on the screen in every run.

## Build

```bash
WIFI_ENV=<env file with wifi.env and the REMOTE_* lines> scripts/build.sh stackchan/bench-01-official
```

Output: `out/stackchan-bench-01-official-esp32s3.bin` (merged image) and `stackchan/bench-01-official/build/bench.bin` (app image for updates over Wi-Fi).

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/bench-01-official/build/bench.bin http://stackchan.local/update
```

| Endpoint | What |
| --- | --- |
| `GET /face` | As in 20-sleep, plus a `bench:` line: the follow rule and the search in use, the idle looks made and the moves home |
| `POST /face?bench=official,home` | The follow rule (`ours`, `official`) and the search (`watch`, `home`, `idle`), until a restart |
| `POST /face?mark=1` | A `mark` line in the record |
| `GET /track.csv` | As in 20-sleep, plus `bench` lines (follow in the `faces` column: 0 ours, 1 official; search in `cx`: 0 watch, 1 home, 2 idle), `mark` lines and `idle` lines. `home` is also the example's move back to the middle |
| The rest | As in 20-sleep |

With `official`, the record's `find` lines still give the biggest face. The rule follows the first one the model gives. With one person they are the same face.

## Checked

On 2026-12-14, on a computer only:

- The host tests pass: M5Stack's rule gives the numbers we worked out by hand from the example, and `follow.c` does what 20-sleep's `track.c` did.
- The simulation, with the numbers above.
- The firmware builds.

Not checked yet:

- **Anything on the robot.** The firmware was not on the robot. No number above comes from it.
- **How fast the UiFlow2 example runs** on the robot, in finds per second. Its rule depends on it.
- **The yaw sign** of `official`: the head must turn toward the face.
- **Pitch.** The simulation has yaw only. The example's pitch goal is 45 degrees for a face at the center, and ours rests where the face is.
- **Two people.** The two ways pick the face in different ways. The tests here use one person.
