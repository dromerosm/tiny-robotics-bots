# 06-video

The CoreS3 Lite talks with GPT-Live (`gpt-live-1.2`) and shows it the camera as live video. The board runs its own WebRTC stack: audio both ways, H.264 video and the `oai-events` data channel. Our Worker only passes the offer and the answer, so the OpenAI API key never reaches the board.

## How it works

```
board  -- POST /rtc (SDP offer, X-Robot-Token) -->  Worker  -- offer + API key -->  OpenAI
board  <-- SDP answer ---------------------------  Worker  <-- SDP answer --------
board  <== WebRTC: PCMU up, Opus down, H.264 video up, "oai-events" data channel ==>  OpenAI
```

| Part | Files | What it does |
| --- | --- | --- |
| WebRTC | `webrtc.c`, `srtp.c`, `sctp.c`, `sdp.c`, `stun.c` | Our own stack over one UDP socket (BUNDLE, rtcp-mux). The board makes the offer. ICE with host candidates only (no STUN or TURN), the board controlling, a consent check every 2 s (RFC 7675). DTLS 1.2 client in mbedTLS, with a self-signed certificate made at boot; the peer's certificate must match the fingerprint in the answer. SRTP with AES_CM_128_HMAC_SHA1_80. SCTP and DCEP for one data channel, `oai-events`. The answer must arrive whole (up to 8 KB). The receive task empties the socket first and passes the voice on at once. The data channel's datagrams wait in a queue of ours (96 places, in PSRAM), and one is handled each time the socket is empty. A datagram the Wi-Fi queue refuses counts as lost, and DTLS or SCTP sends it again. A close from the peer (DTLS close_notify or a fatal alert, SCTP ABORT or SHUTDOWN) ends the talk at once, without waiting 30 s for consent to expire |
| Talk | `live.c` | The session: the offer through the Worker, the events on the data channel, the talk log, standby, the time limits, and `GET`/`POST /video` |
| Audio | `audio.c`, `codec.c`, `voice.c` | The ES7210 microphones and the AW88298 speaker on one I2S port, full duplex, only during a talk. Our own echo canceller (NLMS, with residual suppression) and an automatic gain on the uplink. See [Audio](#audio) |
| Video | `video.c`, `cam.c`, `h264cam.c` | The GC0308 at 256 x 192, H.264 in software (minih264). See [Video](#video) |
| Screen | `ui.c`, `gfx.c`, `font_inter.h`, `icons.h` | A canvas in PSRAM; only the part that changed goes to the screen. Text in Inter (`fonts/make_fonts.py`, SIL Open Font License in `fonts/OFL.txt`). Screens and flows: [UX.md](UX.md) |
| Crashes | `crash.c` | Keeps the reason and backtrace of the last panic across the restart; `GET /video` shows them |

The Worker's side is `POST /rtc` in [talk-key](../../workers/talk-key). It adds the API key and the session settings (voice `senda` by default, standby). There, `gpt-6-luna` can search the web and ask the owner's Second Brain; the firmware does not change for it.

### Signalling and the CA bundle

The board sends one HTTPS POST with the offer to `https://<host of TALK_URL>/rtc?voice=<name>`, with the robot token in `X-Robot-Token`. `TALK_URL` uses the custom domain `stackchan-talk.diegoromero.es`. The board checks the Worker's certificate against ESP-IDF's CA bundle plus one root of our own, `certs/globalsign_root_ca.pem`. Cloudflare's chain ends at GTS Root R4, cross-signed by GlobalSign Root CA, and ESP-IDF's bundle no longer has that root (`sdkconfig.defaults` explains it). **This root expires on 2028-01-28.** Replace it before then, or every talk fails at the TLS step.

The TLS handshake costs the board about 1.6 s, since the ESP32-S3 does its elliptic-curve maths in software. The board saves that time with a warm connection. When the screen wakes on Home, it opens the connection to the Worker in the background with a POST to `/rtc`, the token, and a body that is not an SDP offer. The Worker answers 400 at once and calls no one. The talk's real POST then reuses that connection, and the POST takes about 0.1 s instead of 1.6 s. Cloudflare closes the connection after any answer it gives itself (anything but a POST to `/rtc`), so the warm-up has to be that request. The warm connection holds about 4 KB of internal RAM. It is closed after 50 s if no one taps Talk, and a talk always takes it and frees it. Before it sends the offer, the board checks that the server has not closed the connection meanwhile. If it has, or if the offer cannot be written whole, the board makes a new connection. Once the offer has gone, it never sends it again, so OpenAI never makes two sessions for one tap. The rest of the HTTPS step, 0.8 to 1.5 s, is the Worker asking OpenAI for the session.

On 2026-12-21 the Worker's certificate check failed again and again ("PSA signature verification failed", -149), although the chain is valid: openssl checks every signature in it. It kept failing until the board restarted. The cause is a bug in ESP-IDF v6.1 ([esp-idf#18640](https://github.com/espressif/esp-idf/issues/18640)). The SHA and AES units take a DMA channel the first time they hash a long input, and keep it. When Check had run before any talk since boot, the I2S port had used that channel and left data in its TX FIFO. ESP-IDF v6.1 never resets that FIFO, so SHA read the old bytes ahead of its own input, from PSRAM and from internal RAM alike. Short inputs (no DMA) stayed right, so the error showed only on certificates. Seen on the board: a fresh boot, Check, then 0 handshakes out of 4. The camera alone does not cause it; the I2S port does.

Two fixes, both on:

- **ESP-IDF v6.1.1** (pinned in `tools.env`) resets the crypto TX channel before each transfer ([esp-idf#19125](https://github.com/espressif/esp-idf/pull/19125)). Without our own fix below: three Checks and a sleep, all hashes right and 16 handshakes out of 16. It costs about 2 KB of internal RAM (63 KB free at rest, 38 KB at the lowest, against 65 and 38 KB on v6.1).
- `crypto_claim_dma()` hashes 1,500 bytes at boot, before the camera and the I2S port start, so the crypto holds a channel nobody else has used. It alone fixed v6.1, and it stays as a second guard. With both: 16 handshakes out of 16 again.

The SHA hardware stays on.

In case it comes back:

- When the certificate check fails, `crypto_check.c` tests SHA-256 and SHA-384 (short, and 1,500 bytes from PSRAM and from internal RAM), ECDSA P-384 and RSA-2048 against fixed answers, in under a second. The result goes into the error and the log.
- After two failures in a row the board restarts on its own, once the talk is over. GET `/video` and the boot log then say why (`last restart (asked): ...`).

ESP-IDF's bundle code also ignores the result of the hash (`psa_hash_compute`), which is why a wrong hash showed up as a bad signature.

### Audio

- **Up:** the left microphone and the echo reference (the amplifier's output, read by the ES7210 in the same frames) go through the echo canceller and the gain, then out as PCMU (G.711 u-law, 8 kHz), 160 bytes every 20 ms.
- **Down:** the offer lists Opus (111) and PCMU (0). OpenAI answers `111 0` and sends Opus. An `opus` task (core 0, priority 6, 16 KB stack in PSRAM) decodes it to 16 kHz mono with `espressif/esp_audio_codec`. PCMU also works. Both go into a 16 kHz ring. Playback starts once 100 ms are buffered. Wi-Fi delivers in bursts, so each underrun raises that target by 20 ms, up to 200 ms, and 10 s without one lowers it by 10 ms. A buffer 100 ms over the target drops quiet blocks only, so the delay shrinks without cutting the voice. A gap in the sequence numbers is concealed by the decoder (PLC), up to 60 ms. The socket queues 32 datagrams, not lwIP's default 6: with 6, a burst after a Wi-Fi stall lost 5 % of the incoming voice. The speaker sounds much better with Opus than with 8 kHz PCMU.
- We send PCMU, not Opus: encoding Opus took 72 % of a core in the first evo-06.
- **The voice first, the data channel after** (2026-12-28). The receive task used to handle each datagram as it came from the socket. A datagram of the data channel takes it 5 to 10 ms (DTLS, SCTP, its answer), and the model sends many of them at once when an answer starts. The socket holds 32, so for a moment it was full, and the voice that arrived then was lost. Now the task empties the socket first and passes the voice on at once. The data channel's datagrams wait in a queue of ours, and one is handled each time the socket is empty. The change comes from the StackChan's [21-live](../../stackchan/evo-21-live), which has the same receive code. Before the change that robot lost 0 to 13 voice packets in a talk of a minute. After it, 10 talks lost none and one lost 4, before they reached the board. **Not measured on this board yet.** The debug build is ready: `GET /video` lists every wait for voice over 60 ms with the packets lost, and `ask=2` asks for a long answer.

### Video

`cam.c` gets 256 x 192 YUYV straight from the GC0308's own ISP, by DMA into two PSRAM buffers, with no copy. `video.c` (core 1) asks for 12 frames a second (1 to 15), turns each into I420 and encodes it with `h264cam.c` (minih264, CC0): QP 30, a key frame every 2 seconds. A PLI or FIR from OpenAI asks for a key frame. The encoder takes its memory in internal RAM at boot, before Wi-Fi: with its frame in PSRAM a P frame took 58 ms instead of 40.

## Measured on the board (2026-12-21)

| What | Value |
| --- | --- |
| Image | About 1.38 MB, in a 5 MB OTA slot |
| Internal RAM, idle | About 65 KB free, lowest 38 to 40 KB |
| Internal RAM, talk with camera | About 46 KB free, lowest 38 to 39 KB |
| Boot steps (KB free after each) | start 328, camera 160, ota 85, audio 85, cert 85, live 85, ui 62, sleep 58 |
| Connect | Connected 1.8 s after the tap, live at 2.0 s, when the screen woke shortly before (the connection to the Worker is then open already). From cold: connected 3.0 to 3.6 s, live 3.3 to 3.9 s. Before the fixed-point tables: 4.5 to 4.9 s |
| Audio | 51 packets a second each way |
| Video | About 7.9 frames a second sent (one sample 4.4); encode 67 to 98 ms a frame |
| Opus decode | 6 to 11 ms a packet on average with the camera on (up to about 110 ms at worst; 3 to 4 ms in standby); about 5 ms with the camera off |
| Decoder stack | About 8.5 KB used of 16 KB |
| Playback | 1 underrun in a 72 s talk with the camera on, after raising the decoder to priority 6 and the start buffer to 100 ms |

## What a talk costs

OpenAI bills GPT-Live by time, not by frames ([pricing](https://developers.openai.com/api/docs/pricing), read on 2026-12-20). For `gpt-live-1.2`: $0.05 a minute with audio, $0.07 a minute while video is shared, and $0.02 a minute on standby. `gpt-6-luna`'s work is billed apart, by tokens, and each web search adds about $0.01. More frames or a bigger picture cost nothing more. The board saves by sharing video for less time and by going on standby:

- **The camera is off at start.** Turn it on with **Camera** when the model should see. In a talk, Camera off stops the camera and the encoder. On again, the video starts with a key frame.
- **Standby.** The Worker asks for it (`wake_policy` speech, `idle_timeout_s` 20). After 20 s with no words, the session goes on standby (`session.paused`) and the board stops the video. The next words wake it (`session.resumed`), and the video comes back if the camera is on.
- **Time limits.** A talk ends after 2 minutes on standby, and after 5 minutes in any case.

For example, a 5-minute talk with 2 minutes of speech and no camera costs about $0.16: 2 minutes at $0.05 and 3 at $0.02. With the camera on the whole time it was about $0.35.

The cost of standby: the first words after it can be lost. In a test on 2026-12-20, "Oye, ¿sigues ahí? Dime qué hora es" reached the model as "Dime qué hora es". Not checked: whether stopping the frames ends the video price. The board keeps the video track (it cannot renegotiate), and OpenAI's docs only say "while the caller shares video".

## Low power

After 1 minute with no touch and no talk, the board goes into low power through tr_board's `tr_sleep`. It does this on USB power too (`tr_sleep_on_usb(true)`), because this board lives on its cable. The screen, the camera and the sensors turn off; the audio is already off outside a talk. The CPU drops to 80 MHz with light sleep between ticks. Wi-Fi stays connected in modem sleep, so updates and `/video` keep working. A touch or the power key wakes it, and that touch does not press a button. A talk, or the Check screen, keeps it awake. In a talk, Wi-Fi power saving is off for less delay.

The CPU keeps its power in light sleep: powering it down needs about 18 KB of internal RAM that the camera talk needs.

## The screen

[UX.md](UX.md) describes the screens, the buttons and the flows. In short:

- **Settings** sets the brightness and the volume. Both are kept in NVS. The Volume button on Home is saved too, a few seconds after the last tap.
- **Check** (from Settings) shows the camera preview (mirrored, as a selfie; OpenAI gets it as it is) and the microphone and speaker meters, and **Tone** plays a two-note chime. Nothing goes to OpenAI.
- The **Power** page in Info shows the battery time left. The board has no current sensor, so the estimate comes from how fast the fuel gauge drops, on battery only.

## Security

Anyone on the home network can reach the board, so:

- **Every read needs the `X-Token` header**, like the writes: `GET /video`, and `GET /` and `GET /log` (tr_ota's `TR_OTA_PRIVATE_READS`, on here). Only the icons are open.
- **The API key never reaches the board.** The board has only the robot token for the Worker, sent over HTTPS with the certificate checked.
- **The words of a talk never go to the log.** They stay in a talk log in PSRAM, cleared when the talk ends. The raw events (debug build) are cleared at the start and end of each talk.
- **The bench tools are in the debug build only.** They need the token too.
- `voice=` takes lowercase letters only, because it goes into the Worker's URL.
- **The parsers that read the network have host tests.** `tests/host/test_srtp.c`, `test_sctp.c`, `test_stun.c` and `test_sdp.c` run on the computer and in CI, built with AddressSanitizer and UndefinedBehaviorSanitizer. They check known answers from the RFCs (RFC 3711 key derivation and keystream, libsrtp's reference packet, RFC 5769's STUN message). They also check tampering, sequence rollover, a fake SCTP peer, and about 700,000 random or mutated packets, each in a buffer of exactly its size. The first run found one bug: `srtp_protect` read the header extension's length before checking that the packet held it.
- **Fuzzed, and checked against libSRTP.** `scripts/fuzz.sh` runs the same four parsers under libFuzzer (coverage-guided), with the sanitizers, and first checks our SRTP against libSRTP: 120,000 SRTP and 12,000 SRTCP packets from random keys and streams come out identical byte for byte. CI runs it for 30 s per parser on every change. A 5-minute run per parser (2026-12-22, clang 18) tried about 233 million inputs with no crash and no sanitizer report.

Still open: updates are not signed, the flash is not encrypted, and the update token travels in plain HTTP on the home network.

## Endpoints

All of them need the `X-Token` header.

| Request | What it does |
| --- | --- |
| `GET /video` | State, the steps of the last talk (ms after the tap), audio, video, WebRTC and data channel numbers, sleep state, light sensor, the talk so far, RAM, stacks, the last crash and the boot steps |
| `POST /video?start=1` / `stop=1` | Start or end a talk |
| `POST /video?cam=0\|1&fps=N&qp=N&volume=N&aec=0\|1\|2&voice=NAME` | Settings. `cam` works in a talk too. `qp` applies at the next video start, `aec` at the next talk (0 off, 1 linear, 2 with residual suppression, the default) |
| `POST /video?sleep=1` / `wake=1` | Low power now (not in a talk), or wake now |
| `GET /`, `GET /log`, `POST /update` | Status, the log and updates over Wi-Fi (tr_ota) |

Only in the debug build (`CONFIG_EVO06_DEBUG`, set by `sdkconfig.debug`):

| Request | What it does |
| --- | --- |
| `GET /video` | Also the last events, the CPU per task since the talk went live, and every wait for voice over 60 ms: how long, the packets lost, the video sent around it, the data channel's datagrams handled, and how far the sender's clock moved |
| `POST /video?test=cam\|encode\|off` | With no talk: the camera alone, or the camera and the encoder, with nothing sent |
| `POST /video?ask=1` / `ask=2` / `ask=3` | In a talk: asks the model by text what the camera shows, for a story of a minute, or for something from the owner's notes |
| `POST /video?droprx=N` | Drops every Nth incoming audio packet, as if the network lost it, to test the concealment (0: none) |
| `POST /video?tls=10` | 10 HTTPS POSTs to the Worker's `/`, with no token, as a talk's POST (over the warm connection if there is one): the certificate check alone, nothing reaches OpenAI. `GET /video` counts them and shows the last one's time, its size and whether it arrived whole |
| `POST /video?warm=1\|2` | Opens the Worker's connection ahead, as when the screen wakes; 2 opens one Cloudflare has already closed, to test the fallback |
| `POST /video?crypto=1\|2` | Runs the crypto self-test now and returns its result (2: from a task with its stack in PSRAM, as a talk's) |
| `POST /video?check=1\|0` | Opens Check (as Settings, then Check) or closes it |
| `POST /video?audio=1\|0` | With no talk: the speaker and the microphones on (sent nowhere), or off |
| `POST /video?noclaim=1` | Restarts once without `crypto_claim_dma()`, to see the failure again (on v6.1) |
| `POST /video?gdma=1\|2` | The GDMA channels' registers: a summary, or every word |
| `POST /video?txrst=1` | Resets the crypto TX channel (`out_rst`) |
| `POST /video?release=1` | Gives back the crypto DMA channel; the next long hash takes one again |
| `POST /video?reg=d3[&val=80][&page=1]` | Read or write a camera register (hex) |
| `POST /video?page=-1\|0..4` | Show the talk screen (-1) or an info page |
| `GET /video/frame` | The last frame as the encoder rebuilt it: 256 x 192 I420, no header |
| `GET /screen` | What the screen shows, 320 x 240 RGB565 (high byte first) |

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-06-video
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-06-video/build/video.bin http://cores3-lite.local/update
```

The debug build goes to `build-debug/` and `out/<name>-debug.bin`:

```bash
WIFI_ENV=path/to/wifi.env VARIANT=debug scripts/build.sh cores3-lite/evo-06-video
```

The `WIFI_ENV` file needs `TALK_URL` and `TALK_TOKEN`, as in 04-talk. Over the air, send `build/video.bin` (the app alone), not the merged image in `out/`: tr_ota refuses that one with `bad image`.

## Not done

- Signed updates (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`), anti-rollback, and flash and NVS encryption. Encryption, secure boot and anti-rollback burn eFuses, which cannot be undone.
- Send the update token over HTTPS, not plain HTTP.
- Measure the current asleep and awake on battery, with a meter on the battery.
- Not yet checked on the board: the battery estimate on battery, the Check screen, the press highlight on buttons, and waking with the power key.
- Opus FEC: the offer asks for `useinbandfec=1`, but Espressif's decoder (`esp_audio_codec`) has no call to decode it. A lost packet is concealed instead (PLC), up to 60 ms in a row.
- Compare our echo canceller with esp-sr's (04-talk) in a real talk.
- Cancel cannot cut the HTTPS call to the Worker once it is sent (`esp_http_client`). The screen goes back to Home at once, but the next talk waits for the answer or the call's 15 s timeout.
- Replace `certs/globalsign_root_ca.pem` before 2028-01-28.
- Fuzz the RTP and RTCP receive paths in `webrtc.c` too. They are still tied to lwIP and the session state, so only `srtp.c` below them is fuzzed.
- A reorder buffer for incoming audio. A late packet is dropped today, as a lost one is.
- Measure the new receive order on this board: voice packets lost in talks of a minute, camera on and off, old order against new.
