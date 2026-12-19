# 06-video

The CoreS3 Lite talks with GPT-Live (`gpt-live-1.2`) and shows it the camera as live video. The board does all the work: WebRTC, Opus audio both ways, H.264 video and the events channel to OpenAI. Our Worker only passes the offer and the answer, so the API key never reaches the board.

We kept this evo small on purpose, to find out first whether it all fits on an ESP32-S3. It has updates over Wi-Fi, a screen with the numbers and three buttons, and `GET`/`POST /video`. No avatar, no menu and no tools yet: those come once the basics hold.

## How it works

```
board  -- POST /rtc (SDP offer, X-Robot-Token) -->  Worker  -- POST /v1/live/sessions (API key) -->  OpenAI
board  <-- SDP answer ---------------------------  Worker  <-- SDP answer ------------------------
board  <== WebRTC: Opus audio both ways, H.264 video to OpenAI, "oai-events" data channel ==>  OpenAI
```

| Part | File | What it does |
| --- | --- | --- |
| Audio | `audio.c` | The speaker, one microphone and esp-sr's echo canceller (from 04-talk), always on, 16 kHz |
| Video | `video.c` | The GC0308 through Espressif's V4L2 driver (`esp_video`), 320 x 240, 20 frames per second from the sensor. A few of them a second go to H.264 in software (`esp_h264`, openh264) |
| Talk | `live.c` | `esp_peer` (Espressif's WebRTC): the offer, the Worker, the answer, Opus at 24 kbit/s, the video track, and the session's events on `oai-events` |
| Screen | `ui.c` | State, numbers and the last words of each side, with three buttons: **START/STOP**, **CAM** (send the camera or not) and **FPS** (1, 2, 4, 6, 8, 10) |

The Worker's side is `POST /rtc` in [talk-key](../../workers/talk-key). The voice is `senda`, one of the new Spanish (Spain) voices of `gpt-live-1.2`.

## What we had to change for it to fit

- **The camera works while the audio runs.** With `esp32-camera` (04-talk), the camera gave no frames while I2S ran, so each picture paused the audio. With `esp_video`, set up before the audio (as xiaozhi-esp32 does on this board), the sensor gives 19 frames per second with the audio in real time.
- **UYVY to YUYV.** The sensor gives UYVY and the software encoder takes only YUYV or I420. `video.c` swaps each pair of bytes in place before encoding.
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

`GET /video` shows the free internal RAM after each boot step. In KB: start 297, Wi-Fi and updates 218, camera 217, I2S 206, echo canceller 113, the rest of the audio 103, talk 102, screen 76, encoder open 57, camera streaming 38.

## Endpoints

| Request | What it does |
| --- | --- |
| `GET /video` | State, the steps of the last talk (ms after the tap), audio and video numbers, RAM, the boot steps and CPU per task |
| `POST /video?start=1` / `stop=1` | Start or end a talk (header `X-Token`) |
| `POST /video?cam=0\|1&fps=N&kbps=N&volume=N&voice=NAME` | Settings (header `X-Token`) |
| `POST /video?test=cam\|encode\|off` | With no talk: the camera alone, or the camera and the encoder, with nothing sent |
| `GET /`, `POST /update` | Status and updates over Wi-Fi (tr_ota) |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-06-video
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-06-video/build/video.bin http://cores3-lite.local/update
```

It needs `TALK_URL` and `TALK_TOKEN` in the `WIFI_ENV` file, as 04-talk. The board posts to `/rtc` on the same host as `TALK_URL`. Over the air, send `build/video.bin` (the app alone), not the merged image in `out/`: tr_ota refuses that one with `bad image`.

## Not done

- Tools: `brain_ask` and `look` need the sideband WebSocket (`/v1/live/sessions/{id}/attach`) on the Worker.
- Compare the echo cancelling with one and two microphones in a real talk.
- Show the camera on the screen.
- Restart the encoder only on a real PLI. The software encoder cannot force a key frame, so it opens again.
