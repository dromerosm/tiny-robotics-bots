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
| `GET /talk`, `POST /talk` | The talk's state and tests, as in 03-apps |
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
| `talk.c` | The talk (from 12-talk through 03-apps), plus `talk_hearing`, `talk_thinking` and `talk_set_voice` |
| `skin/` | `knight.jpg`, `knight-prompt.txt`, `knight.py`, `make_skin.py`, `skin.sh` |

The rest (`gfx.c`, `sensors.c`, `status.c`, `photos.c`, `power.c`, `sound.c`, `settings.c`) comes from 03-apps. `settings.c` now also keeps the voice.

## Not done

- **Vision.** `gpt-6-luna` can read images (JPEG, PNG or WebP in base64), and GPT-Live's delegation can give it one as a tool's output. `gpt-live-1.1` cannot take images itself. A `look` tool in the Worker that asks the board for a camera picture is the way to do it later.
- **Seeing another board nearby** (ESP-NOW, as the StickS3 and StackChan do): for later.
- Not planned: music and video, notifications, acting for you (mail, purchases), a fingerprint sensor.
