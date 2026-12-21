# 06-video

The CoreS3 Lite talks with GPT-Live (`gpt-live-1.2`) and shows it the camera as live video. The board does all the work: WebRTC, Opus audio both ways, H.264 video and the events channel to OpenAI. Our Worker only passes the offer and the answer, so the API key never reaches the board.

We kept this evo small on purpose, to find out first whether it all fits on an ESP32-S3. It has updates over Wi-Fi, a screen with the numbers and four buttons, and `GET`/`POST /video`. No avatar, no menu and no tools yet: those come once the basics hold.

## How it works

```
board  -- POST /rtc (SDP offer, X-Robot-Token) -->  Worker  -- POST /v1/live/sessions (API key) -->  OpenAI
board  <-- SDP answer ---------------------------  Worker  <-- SDP answer ------------------------
board  <== WebRTC: Opus audio both ways, H.264 video to OpenAI, "oai-events" data channel ==>  OpenAI
```

| Part | File | What it does |
| --- | --- | --- |
| Audio | `audio.c` | The speaker, one microphone and esp-sr's echo canceller (from 04-talk), always on, 16 kHz |
| Video | `video.c` | The GC0308 through Espressif's V4L2 driver (`esp_video`), 320 x 240 YUYV. Only the frames we send are taken (2 a second by default), cut to 160 x 120 and encoded to H.264 in software (`esp_h264`, openh264) |
| Talk | `live.c` | `esp_peer` (Espressif's WebRTC): the offer, the Worker, the answer, Opus at 24 kbit/s, the video track, and the session's events on `oai-events` |
| Low power | `main.c` (tr_sleep) | After 1 minute with no touch and no talk, it turns off what nobody uses. See [Low power](#low-power) |
| Crashes | `crash.c` | Keeps the reason, the task and the backtrace of the last panic across the restart; `GET /video` shows them |
| Screen | `ui.c`, `gfx.c`, `font_inter.h` | Drawn on a canvas in PSRAM and sent in one go. The text is Inter 17 px with antialiasing, with the Spanish letters (made by `fonts/make_fonts.py`, which is adapted from 04-talk; Inter is under the SIL Open Font License, `fonts/OFL.txt`). Lines wrap at their width in pixels. **Talk**: the state, then the whole talk turn by turn (kept in PSRAM, up to 32 KB, and cleared when the talk ends). It follows the newest words; drag up to read the start, and back down to follow again. With **CAM** on in a live talk, the last frame sent shows at the top right in a 112 x 84 window (picture in picture), and the words wrap to its left. `video.c` copies each frame it sends for the screen, under a lock, so the screen never reads half a frame; it costs 29 KB of PSRAM and no internal RAM. **Info**: five pages (network, power, camera with the light sensor, audio, system). Swipe sideways or tap the title to change page, and drag up or down when a page is longer than the screen. The System page starts with the firmware's version (the git commit it was built from, see `scripts/build.sh`), the sleep state and the time up, and its lines end above a **Turn off** button: it asks first, and **Off** ends the talk, turns the backlight off and has the AXP2101 cut the power, as in 03-apps and 04-talk. **Cancel**, a tap anywhere else or 5 s with no answer keeps it on. The power button turns it on again. Four buttons: **START/STOP**, **CAM** (the camera on or off, also in a talk; off at start, see [What a talk costs](#what-a-talk-costs)), **FPS** (1, 2, 4, 6, 8, 10) and **INFO/TALK** |

The Worker's side is `POST /rtc` in [talk-key](../../workers/talk-key). There, `gpt-6-luna` searches the web and can ask the owner's Second Brain (`brain_ask`, through the Worker's sideband). The firmware does not change for it. The voice is `senda`, one of the new Spanish (Spain) voices of `gpt-live-1.2`.

## What we had to change for it to fit

- **The camera works while the audio runs.** With `esp32-camera` (04-talk), the camera gave no frames while I2S ran, so each picture paused the audio. With `esp_video`, set up before the audio (as xiaozhi-esp32 does on this board), the sensor gives 19 frames per second with the audio in real time.
- **Video in a talk.** With the video at 320 x 240 and the sensor's 20 frames a second copied into PSRAM all the time, Opus took 37 ms per 20 ms frame and the data channel never opened. Now:
  - `video.c` keeps its one buffer until just before the next frame is due, so the driver copies only the frames we send.
  - The sensor runs in its YUYV mode, and `video.c` cuts each frame to 160 x 120 I420 for the encoder (about 200 ms a frame instead of 600 to 900).
  - The video starts once the session has started, not when WebRTC connects.
  - Opus runs at complexity 0, on core 1.
- **One lock around `esp_peer`.** It is not safe to call from two tasks. With audio and video sent from different tasks, the board crashed in `srtp_protect_rtcp()`. Every call now takes one mutex.
- **RTP timestamps for the microphone.** OpenAI heard only bits of what we said ("¿me repites eso?") until two fixes. The audio track is declared at 48000 Hz (Opus's RTP clock), not 16000: `esp_peer` makes the timestamps from it. And each frame's `pts` is the time of the sound (20 ms per frame), not the time it is sent: frames go out in bursts.
- **A brighter picture.** The GC0308's table stops the auto exposure at 480 lines, and in a dim room it sat at that ceiling: mean brightness 29 to 44 of 255. `video.c` sets four exposure levels up to 1920 lines each time the camera starts. In the same room (the light sensor read 1) the mean went to 105 to 130, and the model went from "it is all very dark" to "a person with glasses and a dark sweater, in front of a light wall". In the dark the sensor then gives 2 to 3 frames a second; with more light the auto exposure uses the short levels. Up to 2880 lines was brighter still, but a moving hand was a blur.
- **A larger playback buffer.** With the camera on, the voice comes in bursts. Playback now waits for 160 ms of voice (it was 60) after the buffer runs empty. Gaps went from 20 to 50 per talk to none.
- **One microphone in the echo canceller.** With two (04-talk) it took 136 KB of internal RAM. We had noted about 90 KB, so we measured on the board. With one it takes 92 KB and 4.5 ms of each 32 ms frame. The echo cancelling may be worse than in 04-talk; we have not compared them yet. `MICS` in `audio.c` sets it back to two.
- **Internal RAM.** Four changes:
  - The data cache is 32 KB, not 64, which gives 31 KB back.
  - The stacks of the video, `peer` and `opus` tasks are in PSRAM. None of them writes the flash.
  - The camera's DMA buffer is 16 KB, not 32.
  - Every large buffer is in PSRAM: frames, the encoder, `esp_peer`'s queues and Opus.

## Measured on the board (2026-12-19)

With the audio, the camera and the encoder on at once, before a talk:

| What | Value |
| --- | --- |
| Camera | 19 frames per second alone, 14 to 15 while encoding |
| Frames encoded and sent | 3.8 per second (target 4), 146 ms a frame (up to 198 ms) |
| Audio | Real time: 312 of 312 frames per 10 s, no gaps, no overruns |
| Echo canceller | 4.5 to 6.7 ms of each 32 ms frame |
| CPU | Core 1 (echo canceller and video) about 25 % busy |
| Internal RAM | 37 KB free, 35 KB at the lowest |
| Image | 1.8 MB, in a 4.9 MB slot |

In a talk with the camera on (2 frames a second at 160 x 120):

| What | Value |
| --- | --- |
| Steps after the tap | Offer 50 ms, answer 3.0 to 3.6 s, WebRTC connected 4.5 to 5.2 s, session started 5.0 to 6.2 s |
| Audio | 42 to 47 packets a second sent, 50 received; no gaps with the 160 ms buffer |
| Opus | Encode 7 to 19 ms, decode 3 to 7 ms per 20 ms frame |
| Video | 1 to 2 frames a second sent, 160 to 320 ms a frame |
| CPU | `peer` 71 % and `opus` 72 % of a core; core 1 has 18 % left |
| Internal RAM | 26 KB free, 23 KB at the lowest |

Asked by voice "¿Qué ves ahora mismo por la cámara?", it answered "Veo a una persona con gafas, en una habitación con poca luz" ("I see a person with glasses in a dimly lit room"). Before the exposure change, it answered "it is all very dark, I can barely see a blurry shape", and `GET /video/frame` (now in the debug build only) showed a face in a dark image (mean brightness 29 of 255).

`GET /video` shows the free internal RAM after each boot step. In KB: start 297, Wi-Fi and updates 218, camera 217, I2S 206, echo canceller 113, the rest of the audio 103, talk 102, screen 76, encoder open 57, camera streaming 38.

## What a talk costs

OpenAI bills GPT-Live by time, not by frames ([pricing](https://developers.openai.com/api/docs/pricing), read on 2026-12-20). For `gpt-live-1.2`: $0.05 a minute with audio, $0.07 a minute while video is shared, and $0.02 a minute on standby. `gpt-6-luna`'s work is billed apart, by tokens, and each web search adds about $0.01. More frames a second or a bigger picture costs nothing more, so the board does not save by sending less. It saves by sharing video for less time and by being on standby when nobody talks:

- **CAM is off at start.** Turn it on when the model should see. In a talk, **CAM** off stops the camera and the encoder, not just the sending. On again, the video starts with a key frame (IDR), so the model sees a whole picture at once.
- **Standby.** The Worker asks for it (`wake_policy` speech, `idle_timeout_s` 20). After 20 s with no words either way, the session goes on standby (`session.paused`), and the board stops the video until it wakes. The next words wake it (`session.resumed`), and the video comes back if CAM is on. The screen and `GET /video` say "standby".
- **A forgotten talk ends** after 2 minutes on standby. Every talk still ends after 5 minutes.

For example, a 5-minute talk with 2 minutes of speech used to cost about $0.35 (camera on the whole time). Now it costs about $0.16 without the camera: 2 minutes at $0.05 and 3 at $0.02.

Checked on 2026-12-20 in a live talk:
- CAM was off at start, and there was no video.
- CAM on started the video. 20 s after the last answer, `session.paused` came, and the video stopped although CAM was still on (0 frames a second).
- Speaking woke the session. The video started again, and the model answered.

The cost of standby: the first words after it can be lost. In that test, "Oye, ¿sigues ahí? Dime qué hora es" reached the model as "Dime qué hora es". Not checked: whether stopping the frames, without removing the track (the board cannot renegotiate), ends the $0.02 for video. OpenAI's docs say only "while the caller shares video".

## Low power

After 1 minute with no touch on the screen and no talk, on any screen, the CoreS3 goes into low power. A touch on the screen wakes it, and only wakes it: the touch does not press a button, and the screen comes back as it was. It uses tr_board's sleep (`tr_sleep`, as StackChan's 20-sleep), with these choices:

- **Also on USB power.** On StackChan, USB keeps the robot awake. This board lives on its cable, so `tr_sleep_on_usb(true)` (new in tr_board, off by default) lets it sleep there too.
- **Off while it sleeps:** the panel and its backlight, the speaker and the microphones (the audio task stops I2S with `tr_audio_pause`), the camera's power and the light sensor that shares it, and the motion sensor. The CPU drops to 80 MHz and goes into light sleep between ticks (`CONFIG_PM_ENABLE`, tickless idle). Awake, tr_sleep holds the CPU at 240 MHz with light sleep off, so a talk runs as before.
- **On while it sleeps:** Wi-Fi, in modem sleep, so updates, `GET /video` and `POST /video` keep working. `POST /video?start=1` wakes it and starts the talk.
- **Kept awake by:** a touch, a talk (from connecting to its end), and the camera test (`test=cam|encode`, debug build). The Opus task checks the last two every 10 ms, so this works even with no screen.
- **The camera after sleep.** Cutting its power wipes the GC0308's registers, and `esp_video` writes them only at start or on a format change. So the next time the video starts, `video.c` frees the capture buffer, sets the same sensor format again (`VIDIOC_S_SENSOR_FMT`, which `esp_video` refuses while buffers exist), and asks for the buffer again. Without this, the stream started but no frame came.

Measured on 2026-12-20, on USB power, in a dark room:

| Check | Result |
| --- | --- |
| Going to sleep / waking | 24 ms to sleep; `GET /video` still answers while asleep |
| Power locks while asleep | Only Wi-Fi's, while the radio is up. tr_sleep's two locks and the two I2S locks are released |
| Camera after two sleep and wake rounds | Frames at 2.6 a second, exposure register `0xEC` set again |
| Talk started while asleep | It woke, the talk went live, the audio ran in real time (312 of 312 frames), and it stayed awake for the 70 s of the talk |
| Internal RAM | The sleep task and the power locks cost 3 KB. Lowest in a camera talk: 15 KB |

Not measured: the current. The AXP2101 on this board reads the battery voltage but not its current, and on USB the battery gives none. 20-sleep went from 111 mA to about 15 mA with the same steps and the two Wi-Fi sleep options. Those two cost about 12 KB of internal RAM, which a camera talk needs, so they stay off here.

In a talk on 2026-12-20, with the camera on, a dark room and two questions
by voice. "Before" is main at b42d62b; "after" is this version. CPU is the
share of one core since the talk went live (debug build).

| What | Before | After |
| --- | --- | --- |
| Voice packets sent a second | 31 to 36 of 50 | 50 of 50 (also with the camera off) |
| Microphone lost (the sender fell behind) | not counted; OpenAI lost words | 0 ms |
| What OpenAI heard of "Hola, ¿qué ves delante de ti? ..." | "Hola, ¿qué ves delante de" or nothing | the whole question |
| `peer` task (core 0) | 52 to 55 % | 33 to 37 %, and the decode task 32 to 34 % |
| `ui` task (core 0) | 12.9 % | 1 to 4 % |
| Internal RAM free in a talk | 17 KB (biggest block 9 KB) | 22 KB (biggest block 14 KB) |
| Voice gaps in a talk (the voice we play ran empty) | 1 or 2, while a third of our packets were lost | about 10 with the camera, 4 without |

What changed:

- **Their voice is decoded in its own task.** The peer task only copies each packet into a ring. Decoding takes 8 to 15 ms a packet, and inside the peer lock it held up our own sends.
- **Our packets are sent by the peer task.** The Opus task puts each packet in a ring and goes on encoding. Before, it waited for the peer lock while its core sat idle.
- **The talk screen is drawn only when something on it changes** (or every 5 s), not every 0.5 s.
- **The peer loop runs every 10 ms**, not 5, and the decode task runs one priority above it.
- Tried and dropped: asking OpenAI for mono 16 kHz Opus (`a=fmtp:111 stereo=0;maxplaybackrate=16000`). Its answer ignores it, and decoding costs the same.

Both cores are now nearly full in a talk with the camera (core 0 has 0 to 2 % left). See "Not done".

## Security

Anyone on the home network can reach the board, so:

- **Every read needs the `X-Token` header**, like the writes: `GET /video` (the talk), and `GET /` and `GET /log` (tr_ota's `TR_OTA_PRIVATE_READS`, on here). Only the icons are open.
- **The words of a talk never go to the log.** They stay in the talk log in PSRAM, which is cleared when the talk ends. The raw events (debug build) are cleared at the start and end of each talk.
- **The bench tools are in the debug build only** (below): the microphone, the camera picture, the screen, camera registers and the other tests. They need the token too.
- `voice=` takes lowercase letters only, because it goes into the Worker's URL.

Still open: updates are not signed, the flash is not encrypted, and the update token travels in plain HTTP on the home network. See "Not done".

## Endpoints

| Request | What it does |
| --- | --- |
All of them need the header `X-Token`.

| Request | What it does |
| --- | --- |
| `GET /video` | State, the steps of the last talk (ms after the tap), audio and video numbers, the talk, RAM and the boot steps |
| `POST /video?start=1` / `stop=1` | Start or end a talk |
| `POST /video?cam=0\|1&fps=N&kbps=N&volume=N&voice=NAME` | Settings. `cam` works in a talk too: off stops the camera |
| `POST /video?sleep=1` / `wake=1` | Low power now (not in a talk), or wake now. `GET /video` shows the state on its `sleep:` line, and so does the System page |
| `GET /`, `GET /log`, `POST /update` | Status, the log and updates over Wi-Fi (tr_ota) |

Only in the debug build:

| Request | What it does |
| --- | --- |
| `GET /video` | Also the raw events, the SDP media lines and the CPU per task since the talk went live |
| `POST /video?test=cam\|encode\|off` | With no talk: the camera alone, or the camera and the encoder, with nothing sent |
| `POST /video?ask=1` | In a talk: asks the model by text what the camera shows |
| `POST /video?vsink=cam\|encode\|send` | In a talk with the camera on: frames only taken from the camera, also encoded but not sent, or sent (the normal way) |
| `GET /video/frame` | The last frame encoded: 160 x 120 I420, no header. Dropped when the video stops |
| `GET /video/mic` | The last 2 s of the cleaned microphone sound, as a 16 kHz WAV |
| `POST /video?loopback=1\|0` | The voice we play goes up instead of the microphone |
| `POST /video?reg=d3[&val=80][&page=1]` | Read or write a camera register (hex) |
| `POST /video?page=-1\|0..4` | Show the talk screen (-1) or an info page |
| `GET /screen` | What the screen shows, 320 x 240 RGB565 (high byte first). A read during a redraw can catch a half-drawn picture |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-06-video
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-06-video/build/video.bin http://cores3-lite.local/update
```

The debug build (the bench tools above, and the CPU per task) goes to `build-debug/` and `out/<name>-debug.bin`:

```bash
WIFI_ENV=path/to/wifi.env VARIANT=debug scripts/build.sh cores3-lite/evo-06-video
```

It needs `TALK_URL` and `TALK_TOKEN` in the `WIFI_ENV` file, as 04-talk. The board posts to `/rtc` on the same host as `TALK_URL`. Over the air, send `build/video.bin` (the app alone), not the merged image in `out/`: tr_ota refuses that one with `bad image`.

## Not done

- Compare the echo cancelling with one and two microphones in a real talk.
- Encoding a bright frame takes longer (up to 0.9 s at 160 x 120), so in a talk fewer frames go out.
- More frames a second: core 1 has little time left in a talk.
- Fewer voice gaps with the camera on. See "Voice gaps and the camera" below: the software H.264 encoder is the cause, and the next step is a lighter encoder.
- With the camera off, the model once described a scene it could not see ("una pared clara y un póster azul", in a dark room). The instructions could tell it to say when it has no picture.
- Signed updates (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`), anti-rollback, and flash and NVS encryption. Encryption, secure boot and anti-rollback burn eFuses, which cannot be undone.
- Measure the current asleep and awake on battery, with a meter on the battery.
- Restart the encoder only on a real PLI. The software encoder cannot force a key frame, so it opens again.

## Voice gaps and the camera (work in progress, 2026-12-21)

`GET /video` now gives how long each voice gap stayed silent. A reply that ends also empties the buffer, so the old count included the end of every reply. The gaps under 1 s are the cuts heard in the middle of a sentence. Each one lasts about 150 ms: the time playback waits for 160 ms of voice again.

Talks with two spoken questions, measured with the debug build:

| Setup | Cuts per talk (under 1 s) | Silent in them |
| --- | --- | --- |
| Camera off | 0 to 2 | 0 to 0.3 s |
| Camera on (16 kHz Opus, 6 talks) | 12 to 17 (mean 14.2) | 2.06 s on average |
| Camera on, Opus at 8 kHz both ways (6 talks) | 6 to 14 (mean 10.8) | 1.58 s on average |
| Camera taken, nothing encoded (`vsink=cam`, 3 talks) | 3, 5, 13 | 0.2 to 1.9 s |
| Camera taken and encoded, nothing sent (`vsink=encode`, 3 talks) | 18, 9, 18 | 1.1 to 2.7 s |
| No encoding while the robot speaks (4 talks) | 20, 5, 1, 15 | 0.2 to 2.9 s |
| The same, and the video task above the Opus task | the board hung after the first OTA, with no crash in the log | |
| The same, with 320 ms of voice before playing (3 talks) | 4, 3, 6 | 0.6 to 1.8 s, as each cut is longer |

What this shows:

- The H.264 encoder causes the gaps, not sending the video. A 160 x 120 frame costs about 140 ms of CPU. At priority 3 on core 1 (Opus at 53 %, AEC at 28 %) one frame takes 1.4 to 3.6 s, so only 0.4 to 0.8 frames a second go out of the 4 asked for.
- While it encodes, core 0 slows down too: its idle time falls from 5 to 15 % to about 1.5 %, and fewer of OpenAI's packets arrive each second (40 to 48 instead of 50). Both cores share the PSRAM cache, and the stacks of the decode, peer and Opus tasks are in PSRAM.
- Opus at 8 kHz takes the Opus task from 53 % to 43 % of core 1. Decoding at 8 kHz saves nothing: OpenAI sends full-band Opus, which costs the same to decode at any output rate, and the voice then sounds like a phone. If kept, only our voice should be 8 kHz (`CONFIG_EVO06_OPUS_8K` does both ways now).
- No change of priority or buffer removes the gaps. They only move.

What is in the code for this: the gap timings, `vsink=` (debug build), `CONFIG_EVO06_OPUS_8K` (off; `sdkconfig.opus8k` is the debug build with it on), and no encoding while the robot's voice plays (`audio_voice_active()`, by the level of the voice, as OpenAI also sends silence). The playback buffer is back to 160 ms.

Next: a much lighter encoder, or a JPEG still sent through the data channel (`input_image`) while the user speaks, with only the latest one kept in the conversation. With the camera off, the model again described scenes it could not see (a table, a cup, a person).

