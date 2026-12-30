# StackChan 21: follow a face, then talk with live video

Two robots in one, and they take turns. Out of a talk it is [20-sleep](../evo-20-sleep): the head follows one face and turns toward movement. In a talk it is the CoreS3 Lite's [06-video](../../cores3-lite/evo-06-video): GPT-Live (`gpt-live-1.2`) over our own WebRTC, with the camera as live video when you ask for it.

Tap the mouth on the screen to start a talk, and tap it again to end it. That tap is the only way to start one. In a talk, tap the camera icon under the mouth and the model sees what the robot sees. Stroke the head and the eyes turn happy.

Removed from 20-sleep: the recorder, the StickS3 remote and the old talk over a WebSocket. The camera view, the status screen and the page at `http://stackchan.local/app` stay.

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | Camera (GC0308), two head servos, both microphones (ES7210), speaker (AW88298), head touch (Si12T), light and proximity sensor (LTR553), 8 MB PSRAM, screen, touch |
| **Also needs** | The Worker in [workers/talk-key](../../workers/talk-key) (`POST /rtc`), and `TALK_URL` and `TALK_TOKEN` in the env file |

## What you learn

- How two heavy jobs share one small chip by never running together
- Why the voice was lost when the model sent many text events at once, and how we found it
- How to give one camera to two drivers, one after the other

## Tracking and talk take turns

A talk stops everything else first, and nothing moves or looks for faces while it runs.

| When | What happens |
| --- | --- |
| A tap on the mouth starts a talk | `track_quiet()`: the finder stops, the camera and the face model give their memory back (7 ms), and the servos lose their power. The head stays where it was: on you |
| In the talk | The camera is free. The icon under the mouth starts and stops the video (`cam.c`, `video.c`). It is off at the start of every talk, and off on standby: OpenAI bills video by the minute |
| The talk ends | The finder takes the camera again and loads the model (about 0.6 s), and the head follows again |

Two reasons. The servos make noise in the microphones. And the chip has no room for both: the face model and the echo canceller want the same internal RAM and the same cores.

The talk's files are copies of 06-video's. A check in `scripts/test-host.sh` fails if one of the unchanged copies no longer matches its original. Four files differ on purpose: `webrtc.c` (the receive loop below, and a record of voice waits in the debug build), `voice.c` (the buffer and the decoder's core), `video.c` and `h264cam.c` (the encoder's memory). How the WebRTC stack, the audio and the video work is in [06-video's README](../../cores3-lite/evo-06-video#how-it-works).

## The controls

| Touch | What it does |
| --- | --- |
| The mouth on the screen | Starts a talk. In a talk it ends it. While the talk connects it cancels it, after the first second |
| The camera icon, under the mouth | In a talk: starts and stops the video |
| An eye, left or right | Opens the camera view, out of a talk |
| Something right in front of the camera | Scared eyes, wide open with a small pupil. Held there for 3 s: opens the status screen, or closes it. X closes it too |
| The head | Happy eyes (^ ^) for 1.5 s, and it wakes the robot. Nothing else |

Only the tap on the mouth opens a connection to the Worker or to OpenAI. The robot opens nothing ahead, and no request over Wi-Fi can start a talk: `start=1` gets a 403, in the debug build too. For a day it opened the connection to the Worker when it saw a face, to save time. We took that out on purpose, although a talk now starts a little slower.

The proximity sensor is next to the camera, above the screen. In 20-sleep a hand held there for a second opened the status screen. Here a finger on its way to the mouth did the same, so the hand must now stay for 3 s.

The head is only for stroking. We tried a double tap on the head to start a talk, and took it out. The sensor (Si12T) gives a level from 0 to 3 for three zones, not clean taps: a light tap is one zone at level 1 for 0.1 to 0.2 s, a zone can stay at level 1 after the hand has gone, and a slow press looks like a stroke. The first rule saw 4 double taps in about 20 tries.

## The screen turns off when nobody is there

On battery the robot sleeps after 2 minutes with no face, no touch and no talk, as 20-sleep does. Movement alone does not keep it awake. The screen, the camera and the servos turn off, and a touch on the head wakes it.

On USB power it never sleeps, so the screen stayed on all day. Now the screen alone turns off after 2 minutes with none of those and no movement (`tr_sleep_idle()` in [tr_board](../../components/tr_board#sleep)). The rest keeps running: the camera still looks for faces and the head still turns.

The screen comes back when the robot finds a face or sees movement, or when you touch the screen or the head. Movement counts as it does for the head: not in a dark room (under 0.5 lux the picture is noise), and not with something right in front of the camera. The touch that turns it on does nothing else, so it cannot start a talk by mistake. `GET /face` shows `screen: off (nobody there)` while it is off.

Checked on the robot with the time set to 15 s (`POST /sleep?after=15`). The screen went off after 15 s. A request from the page turned it on, and it went off again 15 s later. With the screen off the finder still looked for a face 2.5 times a second.

## The backlight follows the room's light

The backlight was fixed at 20 %. Now it follows the light sensor next to the camera (`backlight.c`):

| Light at the sensor | Backlight |
| --- | --- |
| Under 0.5 lux: a dark room | 1 % |
| A lit room | 20 % |
| Over 15 lux | 50 % |
| Over 60 lux | 100 % |

The sensor sits behind the front cover and gets little light: 0.4 lux in a dark room, and 1.8 to 5.1 lux in the same room with the lamp on, with one reading of 8.7. So the levels are few and far apart. The reading is averaged over about 2 s, and the limit to go back is lower than the limit to go up (0.5 and 0.7 lux, 11 and 15, 45 and 60), so a reading at the edge does not make the screen flicker. A hand in front of the sensor shades it, so those readings do not count.

The power chip gives the backlight nine steps, from 2.5 to 3.3 V. 1 % is the lowest step and 20 % is the next one.

`POST /face?backlight=60` keeps one level until a restart, to compare by eye. `backlight=0` follows the light again. `GET /face` shows the level and the average.

## The camera gets more gain in a dim room

The finder's camera (GC0308) sets its own exposure and gain, up to limits that the driver writes when the camera starts. On our robot it was at those limits all the time. With the lamp on, the picture was still darker than the sensor wants (it saw 46 and aims for 72). In the same room at night the picture was almost black, and a face in front of the robot was found only now and then.

Now the finder raises the two limits of the automatic gain each time it starts the camera (`cam_gain()` in `track.c`: registers `0xEE` and `0xEF` go to `0xFF`). The sensor still picks the gain, so with more light it uses less. No memory and no frames are lost.

We tried the settings on the robot before the change, with `POST /cam`, in a room at night (0.2 to 1.7 lux at the light sensor), 2026-12-30:

| Setting | Frames a second | Brightness | Contrast | Noise |
| --- | --- | --- | --- | --- |
| The driver's limits | 19.9 | 22 to 34 | 6 to 12 | 0.2 to 0.5 |
| Exposure of 840 lines, not 480 | 11.9 | 36 to 39 | 11 to 17 | 0.4 to 0.5 |
| Exposure of 1440 lines | 6.9 | 45 to 58 | 15 to 21 | 0.5 to 0.6 |
| **The two gain limits at `0xFF`** | 19.9 | 74 to 98 | 39 to 48 | 0.9 to 1.4 |
| The gain limits and the fixed gain (`0x50`) at their highest | 19.9 | 124 to 125 | 52 to 53 | 1.9 |
| More gain and an exposure of 840 lines | 11.9 | 111 to 129 | 40 to 51 | 0.9 to 1.2 |
| For comparison: the lamp on, the driver's limits | 19.9 | 114 to 123 | 55 to 57 | not measured |

Brightness is the average of the picture, 0 to 255, and contrast is its standard deviation (`GET /cam`). Noise is the average change of a cell between two frames with nothing moving (`GET /face`). Someone was in the room, so the noise numbers are rough.

A longer exposure gives little and costs frames. More gain gives almost the picture of the lit room, at the same 20 frames a second, with 3 to 5 times the noise.

With a person 1 m in front of the robot in the dark, the finder found a face 1.2 and 3.6 times a second with the driver's limits, and 7.4 and 8.6 times a second with more gain (two runs of 22 s each). With nobody in front it found no face with either. These runs used the gain limits `0xFF` and `0x80` and a fixed gain of `0x28`. That setting gives the same brightness and contrast as the one in the firmware (86 to 99 and 38 to 49).

With the change on the robot (release build, 0.4 lux, a person in front): brightness 96 to 101, contrast 44 to 47, 19.9 frames a second, and a face found 7 times a second. `GET /cam` showed both gain limits at `0xFF` and the sensor using all of it.

With the lamp on (13.5 lux) the sensor lowers the gain by itself. The first gain went back to its lowest (`0x40`) and the second stayed at `0xAE`, far from the new limit. The picture is a little brighter than before the change and is not burnt out: brightness 125 to 127 and contrast 57 to 60, where it was 114 to 123 and 55 to 57. The noise was 0.4 to 0.6, so the movement limit stayed at 10.

### The movement limit follows the noise

A cell of the picture counts as movement if its brightness changed by more than 10 (`diff`). That limit was set for the picture the driver's limits give. More gain means more noise, and the gain now changes with the light.

So the limit follows the noise the finder measures (`noise.c`): a cell must change by 8 times the noise, never by less than `diff`, and never by more than twice `diff`. With the noise we measured in an empty dark room (0.6) the limit stays at 10. With someone moving a little in front of the robot (1.1 to 1.8) it goes up to 15. `GET /face` shows the limit in use: `diff 10 (11 now, with the noise)` on the robot in the dark, with a noise of 1.33.

We could not show that more gain makes the robot see movement that is not there. In one run it turned its head 11 times in 22 s with nobody in front, against 3 times with the driver's limits. In a second run, of 30 s for each setting, it saw less movement with more gain than without. A person was near the robot in both, so neither run proves it.

## What we changed in the talk

### The voice was lost at the start of each answer

With the camera on, the robot lost 11 to 131 voice packets a minute while it spoke. Each packet is 20 ms of sound. With the camera off it still lost a few.

Two causes, found with a record of every wait for voice (`GET /video` in the debug build):

1. **Core 0 had no time left.** The Wi-Fi, the network task, the echo canceller and the Opus decoder all ran there. With the encoder on core 1 they slowed down, and core 0 was idle 3 % of the time. The decoder now runs on core 1. The video has a lower priority, so it waits.
2. **The data channel filled the socket's queue.** When an answer starts, the model sends its text as many small events at once: we saw up to 51 datagrams waiting. Each costs the network task 5 to 10 ms (DTLS, SCTP, its answer). The socket holds 32 datagrams, so for a moment it was full, and the voice that arrived then had nowhere to go. Now the network task empties the socket first and passes the voice on at once. The data channel's datagrams wait in a queue of ours (96 places, in PSRAM), and one is handled each time the socket is empty.

| Build | Camera on: voice packets lost in a talk | Camera off |
| --- | --- | --- |
| Decoder on core 0 | 11 to 131 (6 talks) | 0 to 2 (4 talks) |
| Decoder on core 1 | 0 to 8 (9 talks), all in the first second of an answer | 0 to 13 (7 talks) |
| Decoder on core 1, the socket emptied first | 0 (6 talks) | 0 (4 talks), 4 (1 talk) |

Each talk: about a minute, with one request by text for a long story (in the last two, for something from the notes). The model spoke for 5 to 45 s, and in one talk with the camera on it did not speak.

The 4 packets of the last row were lost one at a time, 11 s into the talk. No datagram of the data channel was waiting and the network task was idle, so they were lost before the board. The decoder covered them (60 ms) and the speaker did not stop.

What did not help: a longer socket queue (64), more Wi-Fi receive buffers (10 fixed, 64 dynamic), a smaller block-ack window, the decoder's stack in internal RAM, and the speaker at volume 0 (so it is not the amplifier).

### The buffer before the speaker

160 ms before playing starts, against 100 ms in 06-video, and up to 260 ms. The voice still comes late sometimes: by 60 to 450 ms, and by more than 150 ms up to 6 times in a minute. The network task is idle in those waits and no packet is lost, so the delay is before the board. A buffer of 100 ms ran empty in the middle of a word each time.

### The encoder's memory

The H.264 encoder needs 97 KB for its state and 49 KB for the picture's luma in internal RAM, or a frame takes twice as long. When a talk starts, the free internal RAM is in pieces of 68 KB at most. So the encoder takes both at boot, before Wi-Fi, and keeps them. The chroma (25 KB) went to PSRAM: we could not measure a cost, and the face finder needs that RAM.

| Where | Time to encode a frame |
| --- | --- |
| State and luma in internal RAM | 76 to 86 ms, 7.9 frames a second |
| Only the state | 115 ms, 4 frames a second |
| Only the luma | 142 ms |
| All in PSRAM | 141 to 156 ms |

While the robot speaks, the decoder shares core 1 and goes first: the video then runs at 5 to 7.9 frames a second.

### Internal RAM

| | Free | Lowest since boot |
| --- | --- | --- |
| At the start | 311 KB | |
| After the encoder's memory | 165 KB | |
| With Wi-Fi and the server | 88 KB | |
| Following a face | 82 KB | 51 KB |
| In a talk | 78 KB | 45 KB |

How we got there: the app is built for size (`-Os`), and only our code, the camera and the face model are built for speed. The two Wi-Fi sleep options of 20-sleep are off (19 KB), and a few text buffers moved to PSRAM.

The face model is in PSRAM too. Its weights always were, but loading it also makes about 4,300 small C++ objects, and the ones that stay took 15 KB of internal RAM. Now they go to PSRAM (`face.cpp`). A find takes the same time as before: 85 ms. `linker.lf` moves 8 KB more: static memory of esp-dl, the camera driver and mDNS that only tasks use. Wi-Fi keeps 8 buffers for sending, not 16, which gives 11 to 14 KB more. The last two rows of the table are from the release build, on battery, 2026-12-30.

## What we measured

On our robot, on USB power, 2026-12-28, with the debug build.

- A talk connects 2.8 to 4.6 s after it starts. With the release build, on battery, it takes 3.2 to 3.5 s (5 talks, 2026-12-30).
- In a talk with the camera on, core 0 is idle 19 to 49 % of the time and core 1 26 to 60 %.
- The model described what the camera saw ("a light sofa with flowered cushions and a black bag on the right").
- After a talk the finder is back in 0.6 s. With no face in front it looks for a face 2.4 times a second (85 ms each) and for movement 9.9 times a second, as 20-sleep does.

## Build

```bash
WIFI_ENV=<env file with wifi.env, TALK_URL and TALK_TOKEN> scripts/build.sh stackchan/evo-21-live
```

Output: `out/stackchan-evo-21-live-esp32s3.bin` (merged image) and `stackchan/evo-21-live/build/live.bin` (app image for updates over Wi-Fi). With `VARIANT=debug` the build goes to `build-debug/` and has the bench tools below.

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/evo-21-live/build/live.bin http://stackchan.local/update
```

Stand in front of the robot: the head follows your face. Tap the mouth: the face turns yellow while the talk connects, then blue. Speak. Tap the camera icon and ask what it sees. Tap the mouth again to end the talk.

A talk ends by itself after 5 minutes, and after 2 minutes on standby (nobody speaks).

| Request | What it does |
| --- | --- |
| `GET /face` | The screen, the talk and the finder, in short. No token needed |
| `POST /face?follow=0\|1`, `?view=face\|status\|track`, `?blink=1` | Stop or start following, change the screen, blink |
| `POST /face?backlight=N` | Keep the backlight at N % (1 to 100). `0` follows the light again |
| `POST /face?half=..&fix=..&zoom=..&aim=..&motion=..&watch=..` | Follow settings, as in 20-sleep |
| `GET /video` | The talk: its state and steps, audio, video, WebRTC and data channel numbers, the talk so far, RAM, stacks, the last crash and the boot steps |
| `POST /video?stop=1` | Ends a talk. `POST /talk` is the same, for the page at `/app`. `start=1` gets a 403: only a tap on the mouth starts a talk |
| `POST /video?cam=0\|1&fps=N&qp=N&volume=N&aec=0\|1\|2&voice=NAME` | Settings. `cam` works in a talk only |
| `GET /track.csv` | The record of finds and head moves |
| `GET /cam`, `POST /cam?reg=0xEE&val=0xFF` | The camera test (frames a second, brightness, contrast) and the sensor's exposure and gain registers. The second writes one, until the camera starts again |
| `GET /sleep`, `POST /sleep?now=1`, `?wake=1`, `?after=120` | As in 20-sleep |
| `GET /`, `GET /log`, `POST /update` | Status, the log and updates over Wi-Fi (tr_ota) |

All but `GET /face` need the `X-Token` header.

Only in the debug build:

| Request | What it does |
| --- | --- |
| `GET /video` | Also the CPU per task, the last events, and every wait for voice over 60 ms: how long, the packets lost, the video sent around it, the data channel's datagrams handled, and how far the sender's clock moved |
| `POST /video?ask=1` / `ask=2` / `ask=3` | In a talk: asks the model by text what the camera shows, for a story of a minute, or for something from the owner's notes |
| `POST /video?droprx=N` | Drops every Nth incoming audio packet, to test the concealment |
| `GET /video/frame` | The last frame as the encoder rebuilt it: 256 x 192 I420, no header |
| The rest | As in [06-video](../../cores3-lite/evo-06-video#endpoints): `tls`, `crypto`, `gdma`, `reg` |

## Checked on the robot

On 2026-12-28, on USB power:

- A talk stopped the finder and the servos, and the finder came back after it.
- The camera icon started the video in a talk, and the model saw the picture.
- The voice numbers above, in talks started from the Mac (a request that is gone now).
- The talk still reaches the owner's notes (the Second Brain of the [talk-key](../../workers/talk-key#second-brain) Worker). Asked by text for a pending task, the model handed the question to `gpt-6-luna`, the Worker ran `brain_ask`, and the robot said a task that is in the notes.
- The emulator test (`scripts/smoke.sh`) and the host tests.

On 2026-12-30, on battery, with the release build:

- More camera gain in a room at night and with the lamp on, and the movement limit that follows the noise: the numbers in [The camera gets more gain in a dim room](#the-camera-gets-more-gain-in-a-dim-room).
- The host tests, with the new one for the movement limit (`tests/host/test_noise.c`).

Not checked yet:

- **A tap on the mouth to start a talk.** The code is 20-sleep's, but every talk here was started from the Mac.
- **Following a face**, compared with 20-sleep. The room was dark and empty during the tests.
- **Sleep on battery**, and the current asleep. Without the two Wi-Fi sleep options it should be near 28 mA, where 20-sleep has 15 mA.
- **The screen coming back with a touch, a face or movement.** Only requests from the page were tried.
- **The backlight at 1 %, 50 % and 100 %.** On the robot we only saw 20 % in a lit room. The two upper limits are a guess: we have no reading in daylight.
- **More camera gain in daylight.** With the lamp on the sensor lowers the gain by itself. We have no reading with more light than that.
- **More gain in an empty room for a long time**, to count the head turns with nobody there.
- **The talk's video in a dim room.** It starts the camera its own way (`cam.c`, 06-video's copy) and does not get more gain.
- **Numbers from the release build.** It runs on the robot, but every number here is from the debug build.
- **A long talk with a person**, not a story asked by text.

## Known problems

- **The voice can still pause.** When it comes more than 160 ms late the buffer runs empty: 1 to 3 times in a minute, 6 in the worst talk. A bigger buffer would hide it and make every answer later.
- **The video slows down while the robot speaks**, to 5 frames a second in some talks.
- **`GET /video` in a talk delays the voice** by 150 to 350 ms. Do not poll it while you listen.

## Try next

- The same receive loop in 06-video. It has the same socket queue and the same events.
- A reorder buffer for incoming audio, as in 06-video's list.
