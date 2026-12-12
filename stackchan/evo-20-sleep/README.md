# StackChan 20: sleep when nobody is there

[19-watch](../evo-19-watch), with one change: on battery, after 2 minutes with no face, the robot sleeps with the Wi-Fi still connected. A touch on the head wakes it. Asleep it uses about 15 mA, where 19-watch used 111 mA.

Everything else is as in 19: the face the head follows, the look for movement, the zoom, the light sensor, talk, record, the camera view, the StickS3 remote, and the page at `http://stackchan.local/app`.

| | |
| --- | --- |
| **Robot** | StackChan (CoreS3, ESP32-S3) |
| **Level** | Advanced |
| **Emulator** | ✅ Native `esp-emu`, without screen, camera, servos and audio: it checks that Wi-Fi and the server start |
| **Hardware used** | The same as 17-motion |
| **Also needs** | The same as 17-motion: the Workers in [workers/talk-key](../../workers/talk-key) and [workers/rec](../../workers/rec), their URLs and tokens, and the `REMOTE_*` lines for the stick, all in the env file |

## What you learn

- How to find what keeps a chip awake: the current, the CPU time of each task, and single readings between the router's beacons
- Why ESP-NOW with its own settings keeps the radio on all the time
- What the Wi-Fi sleep options of ESP-IDF cost in internal RAM, and how to pay for them
- How to put a touch chip to sleep when it is not the one that wakes the robot

## What was wrong in 19

- **The robot never slept by itself.** Since 12-talk, sleep was off (`tr_sleep_set_after(0)`), and a face no longer counted as activity.
- **Asleep was not asleep.** "Sleep now" on the page turned off the screen, the camera and the servos, but the robot still used 111 mA. In [11-face-track](../evo-11-face-track) it was 32 mA.

## What kept it awake

We measured 19-watch asleep (`POST /sleep?now=1`) on battery:

- The current was steady: 25 single readings between 111 and 115 mA. In light sleep, single readings fall to a few mA between two beacons of the router.
- The CPU was idle: in 61 s the Wi-Fi task ran for 0.6 s and the sleep task for 0.16 s. The finder, the face and the audio did not run.
- The camera, the backlight and the servos had no power, and Wi-Fi power saving was on.

No task was busy and no chip was left on, so it had to be the radio. The StickS3 remote starts ESP-NOW with `esp_now_init()` and nothing else, and then ESP-NOW listens all the time: its wake window is the largest one unless you set it. A radio that listens draws about 88 mA (ESP32-S3 datasheet), and it never lets the chip sleep.

## How it works

| What | How |
| --- | --- |
| Sleep after 2 minutes with no face | `tr_sleep_set_after(120)`, and the finder calls `tr_sleep_activity()` for each find with a face. A touch counts too, and a talk or a recording keeps the robot awake for as long as it runs. Movement with no face does not |
| Only on battery | As before ([tr_board](../../components/tr_board#sleep)): with USB power the robot never sleeps |
| The radio sleeps between beacons | A sleep hook calls `esp_now_set_wake_window(0)` before the robot sleeps, and sets it back to the largest window when it wakes (`remote_sleep()` in `remote.c`). Asleep, the robot does not hear the stick. The stick is for a robot that is awake |
| Only the head wakes the robot | `tr_sleep_head_only(true)`: the screen's touch chip (FT6336) hibernates while the robot sleeps, and a reset starts it again on wake. The screen answers touches again about 0.3 s later |
| Fewer wakes of the CPU | Asleep, the sleep task looks at the head touch every 300 ms, not every 100 ms |
| Shorter wakes for each beacon | `CONFIG_ESP_WIFI_SLP_IRAM_OPT` and `CONFIG_ESP_PHY_MAC_BB_PD`: the code that runs at each beacon stays in internal RAM, and the radio's digital part goes off in between |
| The RAM for that | `CONFIG_ESP_WIFI_IRAM_OPT=n` and `CONFIG_ESP_WIFI_RX_IRAM_OPT=n`: the Wi-Fi code that was kept in internal RAM for speed goes back to the flash |

The head touch has no interrupt line to the ESP32-S3: on the body's schematic the Si12T's IRQ ends at a pin with nothing on it. So the robot has to ask the chip over I2C, and the CPU wakes for that.

## What we measured

On our robot, on battery, no USB. Each value is the robot's own 20 s average (`GET /sleep`), read several times, 40 s apart, after 2 minutes asleep.

| Build | Asleep | Internal RAM free awake, lowest since boot |
| --- | --- | --- |
| 19-watch | 111 mA at 3.76 V | 28 KB, 14 KB |
| ESP-NOW quiet, screen touch asleep, head touch every 300 ms | about 28 mA at 3.76 V (22 to 35, 6 reads) | 29 KB, 13 KB |
| + `PM_SLP_IRAM_OPT`, `PM_RTOS_IDLE_OPT` | about 29 mA at 3.76 V | 20 KB, 4 KB (read 40 s after the start) |
| + those two, `ESP_WIFI_SLP_IRAM_OPT`, `ESP_PHY_MAC_BB_PD` | about 21 mA at 3.76 V (15 to 26) | 15 KB, 0 KB |
| **This evo:** the two Wi-Fi sleep options, without the two Wi-Fi speed options | **about 15 mA at 4.12 V** (11 to 19, 8 reads) | 24 KB, 8 KB |

- The last row was measured the next day with a full battery. For the same power, 28 mA at 3.76 V is about 26 mA at 4.12 V. So the last step saves about 10 mA.
- 15 mA is about 35 hours on the 550 mAh battery. 19-watch asleep lasted 5.
- The average moves by about 6 mA from one read to the next, because the current comes in short bursts. A step of 4 mA does not show: the screen's touch chip should save that much (FT6336U datasheet: 4.3 mA active, 55 µA in hibernate), and we could not see it.
- With the two speed options off, the code kept in internal RAM is 0.8 KB smaller than with no option at all. But the free RAM is 5 KB lower. To turn the radio's digital part off, the chip saves its state in the heap.
- An update over Wi-Fi took 18.6 s, against 19.4 s before. So the slower Wi-Fi code does not show there.

A 16 s talk with this evo, started while the robot was asleep: the session opened in 4.6 s (4.3 s on 2026-11-30), 312 of 312 audio frames every 10 s, no frame lost by the echo canceller, no skip and no gap in the voice. Internal RAM in the talk: 44 KB free. The head followed a face again after it.

## Build

```bash
WIFI_ENV=<env file with wifi.env and the REMOTE_* lines> scripts/build.sh stackchan/evo-20-sleep
```

Output: `out/stackchan-evo-20-sleep-esp32s3.bin` (merged image) and `stackchan/evo-20-sleep/build/sleep.bin` (app image for updates over Wi-Fi).

## Run it

```bash
curl -H "X-Token: <token>" --data-binary @stackchan/evo-20-sleep/build/sleep.bin http://stackchan.local/update
```

Take the robot off USB and leave it alone: after 2 minutes the screen goes dark. Touch the top of its head: it wakes. `GET /sleep` says when it will sleep, or for how long it has slept, and the battery current.

| Endpoint | What |
| --- | --- |
| `GET /sleep` | Awake or asleep, the battery current now, and its 20 s average |
| `POST /sleep?now=1`, `?wake=1`, `?after=120` | Sleep now, wake, or the seconds with no face before it sleeps (0: never), until a restart |
| The rest | As in 19-watch |

## Checked on the robot

On 2026-12-11 and 2026-12-12:

- With nobody in front, the robot slept by itself 122 s after its start.
- With a face in front, the time left stayed at 120 s.
- The numbers above, and the talk.

Not checked yet:

- **The head touch.** Nobody touched the head of the sleeping robot with this evo. The same code woke it in the evos before.
- **The screen and the stick after a wake.** The screen's touch chip starts again from a reset, and the robot listens for the stick again. Neither was tried.
- **A recording.** It sends more over Wi-Fi, and for longer, than a talk.

## Known problems

- **An update over Wi-Fi fails while the robot sleeps.** The upload was too slow and stopped after 60 s (`update: failed, the upload stopped`). Wake the robot first: `POST /sleep?wake=1`.
- **Little internal RAM.** The lowest value since boot is 8 KB, against 13 to 14 KB before. A build that went down to 0 KB still ran, but we tested nothing on it. If something fails for lack of RAM, fewer fixed Wi-Fi receive buffers (`CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM`, 10 now) would give some back.
- **One failed read of the body's PY32** when a talk woke the robot (`tr_servo: py32_read`), once. We do not know if it is new.

## Try next

- DTIM 3 on the router: the radio would wake for one beacon in three. Espressif measured 1.33 mA against 2.45 mA for the chip alone.
- Put the body's PY32 to sleep between reads (its register `0x23`), if its firmware allows it.
- The INA226 in triggered mode, one reading per second: about 0.3 mA.

What the firmware can't turn off: the Si12T and its I2C (0.7 mA), the IR receiver (up to 2 mA) and the servo boost, which always runs (about 0.3 mA). `VM_EN` only cuts its output.
