# 04-talk

The CoreS3 Lite as a talking companion. Talking is its main job: tap the knight on the menu and talk to it. Some ideas come from Meta's Muse Charm (a talking avatar, searches, personal context). We built them on our own board, with our own code. This project has no link to Meta.

It starts from [03-apps](../evo-03-apps) and keeps its board work (auto-brightness, pick up to wake, face down to sleep, the clock, low battery, the Off button, the echo canceller settings).

## The menu

| Part | What it does |
| --- | --- |
| **Talk** (the big tile, with the knight) | A spoken conversation with an avatar. See below |
| **Photos** | The five photos as a slideshow, a new one every 5 s. Tap or swipe for the next one. The photo booth of 03-apps is gone |
| **Settings** (the gear, top right) | Four pages; swipe to change. **Status:** battery, Wi-Fi, IP, uptime, the time, brightness, volume, low power and the Off button. **Voice:** the voice for the next talk. **Wi-Fi:** the networks around; it scans when the page opens, and you tap to scan again. **Sensors:** the bubble level, pitch, roll, pan, light, proximity and temperatures |

The bottom line shows the time, the Wi-Fi signal and the battery.

## Talk

GPT-Live (`gpt-live-1.1`) through our Worker ([talk-key](../../workers/talk-key)), which hands searches and questions about your notes (Second Brain) to `gpt-6-luna`. Tap the face to start and tap again to end. A talk also ends after 5 minutes. `talk.c` is 03-apps' copy of StackChan's 12-talk, with three additions for this evo (marked `04-talk`).

**Date and time.** The Worker adds today's date and the time in Spain to both models' instructions at the start of every talk (`new Date()`, Europe/Madrid). Tested on 2026-12-03: asked "¿Qué día es hoy y qué hora es?", it answered "Hoy es jueves, 3 de diciembre de 2026 y son las seis de la tarde."

**Voice.** Settings → Voice lists the 38 voices of `gpt-live-1.1` from OpenAI's docs, the Spanish ones first. Each shows its language and accent when the docs give them (10 have no details). The board sends the name as `?voice=` when a talk starts. The Worker takes only names from its own list, and with no name it uses `vesper`, as before. A voice is fixed for the whole session, so a change applies from the next talk. Checked on 2026-12-03: the session started with `destello`.

**The avatar** fills the screen. It is a skin: a picture of the whole face, 8 eye frames and 6 mouth frames. The app draws the face once. After that it draws only the eyes or the mouth, when they change. Drawing the whole face 15 times a second made the echo canceller fall behind in 03-apps.

| What the talk does | What the face does |
| --- | --- |
| No talk | Dim eyes that blink now and then |
| Connecting | The eyes wake up: half open and dim, in turns |
| Connected | A short smile, then open eyes that look left or right every few seconds |
| You speak (the cleaned microphones are loud) | The eyes stay on you |
| `gpt-6-luna` is working on a task | The eyes look up and around, as if thinking, until the answer starts |
| It speaks | The mouth follows the voice. It opens at once and closes in about 150 ms. Quiet words open it too, and it moves a little with each syllable. After a long answer it sometimes smiles |
| Always | Blinks every 2.5 to 6.5 s: half, closed, half |

On the board (2026-12-03): a talk is live about 2 s after the tap, and the audio keeps real time (312 of 312 frames per 10 s). The echo canceller falls behind while the app opens and the talk connects (about 40 to 50 frames, before any sound is sent), and not once in the 30 s after that. Internal RAM: 42 KB free in a talk, 32 KB at the lowest.

## Vision

Ask "¿qué ves?" or show it something, and it answers from a picture. `gpt-live-1.1` cannot take pictures, but `gpt-6-luna` can, so the picture goes through a tool of luna's (`look`) that the Worker runs, like `brain_ask`:

1. gpt-live-1.1 hands the question to gpt-6-luna, which calls `look`.
2. The Worker asks the board for a picture over the talk's WebSocket (`robot.capture`).
3. The board takes one 640 × 480 picture and sends it back as a JPEG of about 15 to 25 KB (`robot.image`, in base64).
4. The Worker gives it to luna as the tool's output (`input_image`). Luna answers in text, and gpt-live-1.1 says it.

gpt-live-1.1 often says something ("vale, miro…") while luna already asks for the picture, and the picture pauses the audio. So the board first waits until the knight's voice has been quiet for 600 ms (6 s at most), and only then looks. The Worker waits up to 15 s for the picture.

The board asks for the tool with `?camera=1`, so StackChan's talks have no `look`. The camera is on only for that one picture, never as video. While it works, the knight narrows its eyes and the screen says "Looking...". The picture goes to OpenAI and is not kept.

**The camera and the audio.** On this board the camera gives no frames while the audio (I2S) runs. In the Talk app with no talk, a frame came every 99 ms with the audio paused, and none in 4 s with it running. The camera must also *start* with the audio paused: started with the audio on, it gave no frames even after the audio stopped. So the board pauses the audio only from the camera's start to the frame it keeps, and the talk stays open. In three pictures in a live talk the audio was off for 1.1, 1.3 and 2.1 s (camera start about 350 ms, then 5 frames to let the exposure settle). The JPEG (about 800 ms) is made after the audio is back. Its copy task (esp32-camera's `cam_task`) also runs on core 1, away from Wi-Fi: on core 0, a picture in a live talk took more than 15 s even with the audio paused. **Brightness.** In a dim room the GC0308 reaches the driver's longest exposure (480 lines), so the picture stays dark whatever the exposure target. Two things help, both in `look.c`:

- **Always:** before the JPEG, the levels are stretched in software (0.5 % of the pixels black and 0.5 % white, by at most 4 times so noise does not grow too much), with a gamma of 0.8. It takes about 160 to 190 ms, with the audio already back.
- **Only in the dark** (the light sensor under 30 lux): the auto exposure may go up to 1440 lines, with a higher target. Frames are slower, so the audio is off longer: 3.1 s in the menu, and 4.8 s in one live talk where a frame was lost.

In a dim room (4 lux) on 2026-12-03 the mean brightness went from 75 to 110 (of 255). `GET /look.jpg?ae=&exp=&settle=` sets them by hand for tests, and `auto` sets them back.

tr_board's camera (`tr_cam_start`) is 320 × 240 and StackChan uses it as it is, so `look.c` starts the same camera with the same pins at the GC0308's full size, only for the picture.

Checked on 2026-12-03:
- The Worker with a test client acting as the board: it asked for a picture, got one with large text, and the answer was "Veo un cartel blanco que pone «HOLA» en rojo y «MUNDO 42» en azul".
- The board in a live talk (`POST /talk?test=look`): the picture was sent, the audio was back in real time right after (312 of 312 frames per 10 s), and internal RAM went down to 22 KB.
- Not checked yet: a spoken "¿qué ves?" to the board itself, end to end.

## The knight, and your own skin

The built-in skin is an armoured knight's helmet. It is our own picture: OpenAI's image model (`gpt-image-2.6-flare`) made it on 2026-12-03 from the prompt in [`skin/knight-prompt.txt`](skin/knight-prompt.txt), which names no game, character or brand. In [`skin/knight.jpg`](skin/knight.jpg) its lenses and its breathing grille are dark. [`skin/knight.py`](skin/knight.py) lights them: red lenses that blink, look left, right and up, dim and squint, and a grille that glows more as the voice gets louder. [`skin/make_skin.py`](skin/make_skin.py) packs the layers into `main/skin_helmet.bin`, which is built into the app. To change it, edit `knight.py` (or the picture) and run both scripts again (they need Pillow):

```bash
python3 skin/knight.py /tmp/knight && python3 skin/make_skin.py /tmp/knight main/skin_helmet.bin
```

You can also put **your own skin** on the board. Use it, for example, for a character that must not go into this public repo. It goes to a flash partition of its own (`skin`, 512 KB after the photos) over Wi-Fi, never into git:

```bash
skin/skin.sh path/to/my-skin      # make it and send it; the board uses it at once
skin/skin.sh --delete             # back to the knight
```

The folder holds `skin.json` and PNG files: `base.png` (320 × 240, with the eyes and mouth unlit), the 8 eye frames in this order: open, half, closed, left, right, up, dim, squint, then 2 to 8 mouth frames (from shut to wide open), and `icon.png` for the menu (at most 140 × 110, with transparency). `make_skin.py` explains the format and checks it. Keep the top left corner (the back arrow) and the bottom 26 rows (the status line) clear.

## Endpoints

| Endpoint | |
| --- | --- |
| `GET /skin` | The skin in use |
| `POST /skin` | Token needed. A skin from `make_skin.py` as the body. The header is written last, so a cut upload leaves no broken skin |
| `POST /skin?delete=1` | Token needed. Back to the knight |
| `GET /photos`, `POST /photos?n=0` | The slideshow photos, as in 03-apps (`photos.sh`) |
| `GET /talk`, `POST /talk` | The talk's state and tests, as in 03-apps. `GET /talk` also shows the pictures sent and the time of each step of the last one |
| `POST /talk?test=look` | Token needed. A picture now, as `look` takes it. It answers at once; `GET /talk` shows the result (`&hold=0` keeps the audio running, to see the problem above) |
| `GET /look.jpg` | Token needed. A test picture at 640 × 480, from the menu (not with the Talk app open: the audio is running). `?ae=-2..2`, `?exp=<lines>`, `?settle=<frames>` for tests; `auto` for the normal choice |
| `POST /ui?tap=x,y` or `?swipe=left\|right` | Token needed. A touch, for tests |
| `GET /screen.jpg` | Token needed. What the apps last drew |
| `GET /power`, `POST /power?off=1` | The AXP2101, and turning the board off |

`GET /photo.jpg` is gone with the photo booth.

## Build and flash

```bash
WIFI_ENV=path/to/wifi.env scripts/build.sh cores3-lite/evo-04-talk
curl -m 300 -H "X-Token: <token>" --data-binary @cores3-lite/evo-04-talk/build/talk.bin http://cores3-lite.local/update
```

It needs `TALK_URL` and `TALK_TOKEN` in the `WIFI_ENV` file, as 03-apps. A board on tr_ota's partition table gets the `photos` and `skin` partitions at run time, at the same places as in `partitions.csv`, so no USB flash is needed and the photos stay.

## Files

| File | |
| --- | --- |
| `ui.c` | The menu (Talk, Photos, the gear) and the touch loop |
| `app_talk.c` | The Talk app and the avatar's gestures |
| `skin.c` | The skins: the built-in one and the `skin` partition |
| `voices.c` | The voice list for Settings |
| `app_settings.c` | Settings: Status, Voice, Wi-Fi and Sensors |
| `app_photo.c` | The slideshow |
| `talk.c` | The talk (from 12-talk through 03-apps), plus `talk_hearing`, `talk_thinking`, `talk_looking`, `talk_set_voice`, and the task that sends pictures |
| `look.c` | One 640 × 480 picture as a JPEG |
| `skin/` | `knight.jpg`, `knight-prompt.txt`, `knight.py`, `make_skin.py`, `skin.sh` |

The rest (`gfx.c`, `sensors.c`, `status.c`, `photos.c`, `power.c`, `sound.c`, `settings.c`) comes from 03-apps. `settings.c` now also keeps the voice.

## Not done

- **Seeing another board nearby** (ESP-NOW, as the StickS3 and StackChan do): for later.
- Not planned: music and video, notifications, acting for you (mail, purchases), a fingerprint sensor.
