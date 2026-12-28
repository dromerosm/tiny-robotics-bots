# StackChan 21: follow a face, then talk with live video

Two robots in one, and they take turns. Out of a talk it is [20-sleep](../evo-20-sleep): the head follows one face and turns toward movement. In a talk it is the CoreS3 Lite's [06-video](../../cores3-lite/evo-06-video): GPT-Live (`gpt-live-1.2`) over our own WebRTC, with the camera as live video when you ask for it.

Tap the head twice to start a talk, and twice again to end it. In a talk, tap the camera icon under the mouth and the model sees what the robot sees.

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
- How to read a double tap from a touch chip that only gives levels

## Tracking and talk take turns

A talk stops everything else first, and nothing moves or looks for faces while it runs.

| When | What happens |
| --- | --- |
| A talk starts | `track_quiet()`: the finder stops, the camera and the face model give their memory back (7 ms), and the servos lose their power. The head stays where it was: on you |
| In the talk | The camera is free. The icon under the mouth starts and stops the video (`cam.c`, `video.c`). It is off at the start of every talk, and off on standby: OpenAI bills video by the minute |
| The talk ends | The finder takes the camera again and loads the model (about 0.6 s), and the head follows again |

Two reasons. The servos make noise in the microphones. And the chip has no room for both: the face model and the echo canceller want the same internal RAM and the same cores.

The talk's files are copies of 06-video's. A check in `scripts/test-host.sh` fails if one of the unchanged copies no longer matches its original. Four files differ on purpose: `webrtc.c` (the receive loop below, and a record of voice waits in the debug build), `voice.c` (the buffer and the decoder's core), `video.c` and `h264cam.c` (the encoder's memory). How the WebRTC stack, the audio and the video work is in [06-video's README](../../cores3-lite/evo-06-video#how-it-works).

## The double tap

The head sensor (Si12T) has three zones and gives a level from 0 to 3 for each. It has no interrupt line, so a small task reads it every 20 ms.

- A **tap** is a short touch: a zone that was at 0 gets stronger, and within 0.6 s all the zones are back where they were.
- A **double tap** is two taps with less than 0.45 s between them, and then nothing.
- A hand that stays, a stroke, three taps, or taps with a hand already on the head do nothing but make the eyes happy.

The rule is in `tap.c`, with no hardware in it, and `tests/host/test_tap.c` runs it on gestures recorded on the robot. `POST /face?tap=600,450` changes the two times until a restart. In the debug build the log shows what the zones did in each gesture, for example `2 touches: a double tap (from 00 0:01 200:00 440:01 620:00)`: the time in ms and the three levels in hex.

The first rule counted rises of the sensor at the face's 15 frames a second. It saw 4 double taps in about 20 tries.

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
| Decoder on core 1, the socket emptied first | 0 (6 talks) | 0 (3 talks) |

Each talk: about a minute, with one request by text for a long story. The model spoke for 5 to 45 s, and in one talk with the camera on it did not speak.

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
| Following a face | 44 KB | 28 KB |
| In a talk | 52 KB | 28 KB |

How we got there: the app is built for size (`-Os`), and only our code, the camera and the face model are built for speed. The two Wi-Fi sleep options of 20-sleep are off (19 KB), and a few text buffers moved to PSRAM.

## What we measured

On our robot, on USB power, 2026-12-28, with the debug build.

- A talk connects 2.8 to 3.8 s after the double tap.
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

Stand in front of the robot: the head follows your face. Tap its head twice: the face turns yellow while the talk connects, then blue. Speak. Tap the camera icon and ask what it sees. Tap the head twice, or the mouth on the screen, to end the talk.

A talk ends by itself after 5 minutes, and after 2 minutes on standby (nobody speaks).

| Request | What it does |
| --- | --- |
| `GET /face` | The screen, the talk, the double taps seen and the finder, in short. No token needed |
| `POST /face?follow=0\|1`, `?view=face\|status\|track`, `?blink=1` | Stop or start following, change the screen, blink |
| `POST /face?tap=600,450` | The double tap's two times in ms |
| `POST /face?half=..&fix=..&zoom=..&aim=..&motion=..&watch=..` | Follow settings, as in 20-sleep |
| `GET /video` | The talk: its state and steps, audio, video, WebRTC and data channel numbers, the talk so far, RAM, stacks, the last crash and the boot steps |
| `POST /video?start=1` / `stop=1` | Start or end a talk. `POST /talk` is the same, for the page at `/app` |
| `POST /video?cam=0\|1&fps=N&qp=N&volume=N&aec=0\|1\|2&voice=NAME` | Settings. `cam` works in a talk only |
| `GET /track.csv` | The record of finds and head moves |
| `GET /sleep`, `POST /sleep?now=1`, `?wake=1`, `?after=120` | As in 20-sleep |
| `GET /`, `GET /log`, `POST /update` | Status, the log and updates over Wi-Fi (tr_ota) |

All but `GET /face` need the `X-Token` header.

Only in the debug build:

| Request | What it does |
| --- | --- |
| `GET /video` | Also the CPU per task, the last events, and every wait for voice over 60 ms: how long, the packets lost, the video sent around it, the data channel's datagrams handled, and how far the sender's clock moved |
| `POST /video?ask=1` / `ask=2` | In a talk: asks the model by text what the camera shows, or for a story of a minute |
| `POST /video?droprx=N` | Drops every Nth incoming audio packet, to test the concealment |
| `GET /video/frame` | The last frame as the encoder rebuilt it: 256 x 192 I420, no header |
| The rest | As in [06-video](../../cores3-lite/evo-06-video#endpoints): `tls`, `warm`, `crypto`, `gdma`, `reg` |

## Checked on the robot

On 2026-12-28, on USB power:

- A double tap started a talk and another one ended it.
- A talk stopped the finder and the servos, and the finder came back after it.
- The camera icon started the video in a talk, and the model saw the picture.
- The voice numbers above, in talks started from the Mac (`POST /video?start=1`).
- The emulator test (`scripts/smoke.sh`) and the host tests.

Not checked yet:

- **The double tap with the new rule.** The 0.6 s and 0.45 s come from the log of real tries, and the host test replays those tries. Nobody has tried it on the robot yet.
- **Following a face**, compared with 20-sleep. The room was dark and empty during the tests.
- **Sleep on battery**, and the current asleep. Without the two Wi-Fi sleep options it should be near 28 mA, where 20-sleep has 15 mA.
- **The release build.** Every number here is from the debug build.
- **A long talk with a person**, not a story asked by text.

## Known problems

- **The voice can still pause.** When it comes more than 160 ms late the buffer runs empty: 1 to 3 times in a minute, 6 in the worst talk. A bigger buffer would hide it and make every answer later.
- **The double tap needs short taps.** Two slow presses of about a second each do nothing.
- **The video slows down while the robot speaks**, to 5 frames a second in some talks.
- **`GET /video` in a talk delays the voice** by 150 to 350 ms. Do not poll it while you listen.

## Try next

- Open the connection to the Worker at the first tap on the head: the TLS handshake is about 1.6 s of the 3 s a talk takes to connect.
- The same receive loop in 06-video. It has the same socket queue and the same events.
- A reorder buffer for incoming audio, as in 06-video's list.
