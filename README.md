# Tiny Robotics examples

[![CI](https://github.com/dromerosm/tiny-robotics-bots/actions/workflows/ci.yml/badge.svg)](https://github.com/dromerosm/tiny-robotics-bots/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![ESP-IDF v6.1](https://img.shields.io/badge/ESP--IDF-v6.1-red.svg)](https://docs.espressif.com/projects/esp-idf/en/v6.1/)
[![Website](https://img.shields.io/badge/website-robotics.diegoromero.es-orange.svg)](https://robotics.diegoromero.es)

**Website:** [robotics.diegoromero.es](https://robotics.diegoromero.es) · **Try the examples in your browser:** [ESP32 Emulator](https://robotics.diegoromero.es/emulator/)

Small, focused ESP-IDF examples for two M5Stack robots, **StackChan** and **BALA2 Fire**, and for three spare M5Stack controllers. Each example teaches one idea and builds with one command. Most of them also run in your browser, without the robot.

They are part of [Tiny Robotics](https://robotics.diegoromero.es), a personal project to learn these robots inside out and push them to their limits.

## Contents

- [Robots](#robots)
- [Examples](#examples)
- [Quick start](#quick-start)
- [Run without the robot](#run-without-the-robot)
- [Flash a real robot](#flash-a-real-robot)
- [Repository layout](#repository-layout)
- [Contributing](#contributing)
- [License and trademarks](#license-and-trademarks)

## Robots

| Robot | Controller | Chip | Emulator |
| --- | --- | --- | --- |
| [StackChan](https://docs.m5stack.com/en/StackChan) | CoreS3 | ESP32-S3 | Yes, in the [browser](https://robotics.diegoromero.es/emulator/) and with native `esp-emu` |
| [BALA2 Fire](https://docs.m5stack.com/en/app/Bala2-Fire) | M5Stack Fire | ESP32 | Yes, in the [browser](https://robotics.diegoromero.es/emulator/) (QEMU) and with [Espressif QEMU](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/tools/qemu.html) |
| [CoreS3 Lite](https://docs.m5stack.com/en/core/CoreS3-Lite) (a spare controller, not a robot) | CoreS3 Lite | ESP32-S3 | Not yet |
| [StickS3](https://docs.m5stack.com/en/core/StickS3) (a spare controller: StackChan's remote) | StickS3 | ESP32-S3 | No |
| [AtomS3 Lite](https://docs.m5stack.com/en/core/AtomS3-Lite) (a spare controller: the HomeKit bridge) | AtomS3 Lite | ESP32-S3 | Yes, with native `esp-emu` |

## Examples

Examples are numbered per robot, from simplest to most advanced. Start with `01`.

### StackChan

| # | Example | What you learn | Emulator |
| --- | --- | --- | --- |
| 01 | [hello](examples/stackchan/01-hello) | Boot, print to the serial console, read commands from UART | ✅ |
| 02 | [console](examples/stackchan/02-console) | An interactive command line with ESP-IDF's `console` component | ✅ |
| 03 | [tasks](examples/stackchan/03-tasks) | FreeRTOS tasks, queues and event groups: read, filter, react | ✅ |
| 04 | [face](examples/stackchan/04-face) | Draw a face on the screen and move the head servos from the console | ✅ |
| 05 | [ota](examples/stackchan/05-ota) | Join the home Wi-Fi and update over the air, with rollback | ✅ (Wi-Fi in esp-emu, no updates) |
| 06 | [status](examples/stackchan/06-status) | Show the robot's status on the real screen, one section per page, and sleep when nobody uses it | ✅ (no screen in esp-emu) |
| 07 | [head](examples/stackchan/07-head) | Read and move the head servos over Wi-Fi, from a page the robot serves | ✅ (no servos in esp-emu) |
| 08 | [face](examples/stackchan/08-face) | The face on the real screen, a head that looks around, an audio analyzer and the camera, all from the page too | ✅ (no screen or servos in esp-emu) |
| 09 | [wifi](examples/stackchan/09-wifi) | 08 without microphones and camera, the screen at 20 %, and the Wi-Fi networks around in the right eye | ✅ (no screen or servos in esp-emu) |
| 10 | [track](examples/stackchan/10-track) | 09 plus face tracking: esp-dl finds faces on the second core about 12 times per second, the head follows the biggest face and searches when there is none, and the eyes look at the person | ✅ (no screen, camera or servos in esp-emu) |
| 11 | [track](examples/stackchan/11-track) | 10 on less battery: fewer finds and no servo power while it searches, the camera off while it sleeps (32 mA asleep, 136 mA searching) | ✅ (no screen, camera or servos in esp-emu) |
| 12 | [talk](examples/stackchan/12-talk) | Talk with the robot through OpenAI's GPT-Live, full duplex: speaker and both microphones at once, and esp-sr's echo canceller on both microphones (40 to 58 dB of echo removed). It hands searches to `gpt-6-luna`. The API key stays in a Cloudflare Worker | ✅ (no screen or audio in esp-emu) |
| 13 | [home](examples/stackchan/13-home) | 12's talk plus the plugs on the home network (Tuya 3.3 and 3.4, no cloud): a Home screen on the left eye, switch them by voice, and `/home` on the web | ✅ (no screen or audio; it reads the real plugs through the emulator's network) |
| 14 | [record](examples/stackchan/14-record) | 12's talk plus a recording mode: tap the right eye and the robot records the room (36 dB gain, 90 Hz high-pass) and uploads it to R2 in pieces of 10 s, through a Cloudflare Worker. The face turns orange if the uploads fall behind. The Mac app [Scribe](tools/scribe) turns it into text with speakers | ✅ (no screen or audio in esp-emu) |
| 15 | [follow](examples/stackchan/15-follow) | 14 plus 11's face tracking, by turns: the head follows your face while nobody talks, and for a talk or a recording the camera, the face model and the servos stop. The echo canceller works on one microphone, so it all fits in internal RAM. The speaker is louder, with less microphone gain | ✅ (no screen, camera, servos or audio in esp-emu) |
| 16 | [servos](examples/stackchan/16-servos) | The head servos from the console, with the real driver: serial bus packets on UART1 and power through the PY32 | ✅ (in the browser a virtual body answers, so the head moves) |
| 17 | [homekit](examples/stackchan/17-homekit) | The robot as a HomeKit bridge for the Tuya plugs at home: each outlet shows up in Apple's Home app, and the robot follows a plug when its IP changes. The bridge has since moved to the AtomS3 Lite ([01-homekit](examples/atoms3-lite/01-homekit)), to free the robot | ✅ (Wi-Fi and HomeKit start; pairing needs the real robot) |

### BALA2 Fire

| # | Example | What you learn | Emulator |
| --- | --- | --- | --- |
| 01 | [balance-sim](examples/bala2-fire/01-balance-sim) | A PID loop that balances a simulated two-wheeled robot | ✅ |
| 02 | [battery](examples/bala2-fire/02-battery) | Read the battery level and charging state from the IP5306 over I2C | ✅ (simulated values) |
| 03 | [imu-calibration](examples/bala2-fire/03-imu-calibration) | Calibrate the gyro at each boot and show the tilt on the screen | ✅ (simulated readings) |
| 04 | [wheels](examples/bala2-fire/04-wheels) | Turn each wheel on with the buttons and read the encoders | ✅ (demo) |
| 05 | [speed-sweep](examples/bala2-fire/05-speed-sweep) | Measure real wheel speed (rpm, m/s) for each speed value | ✅ (motor model) |
| 06 | [balance](examples/bala2-fire/06-balance) | Stay upright with a PID and a position loop; tune and update over Wi-Fi | ✅ (simulated robot, no Wi-Fi) |

### CoreS3 Lite

| # | Example | What you learn | Emulator |
| --- | --- | --- | --- |
| 01 | [ota](examples/cores3-lite/01-ota) | Join the home Wi-Fi and update over the air, with rollback | Not tried |
| 02 | [check](examples/cores3-lite/02-check) | Check every part of the board with the shared StackChan code, on a page of its own, with tests for the screen, microphones, speaker, clock, power key and light | Not tried |
| 03 | [apps](examples/cores3-lite/03-apps) | A menu of icons on the screen with four apps: status and settings, Wi-Fi scan, Photocall (a slideshow and a photo booth with the camera), and Talk (a spoken conversation, as StackChan's 12-talk). Photos in their own flash partition, sent over Wi-Fi | Not tried |

### StickS3

| # | Example | What you learn | Emulator |
| --- | --- | --- | --- |
| 01 | [ota](examples/sticks3/01-ota) | Join the home Wi-Fi and update over the air, with rollback, a status screen, a bubble level and a panel. The base for every StickS3 app | Not tried |
| 02 | [remote](examples/sticks3/02-remote) | Mini apps on the side button: a status screen and a remote for StackChan's head. Tilt the stick and the head follows, over ESP-NOW (StackChan listens in 15-follow) | No (no ESP-NOW and no power chip) |

### AtomS3 Lite

| # | Example | What you learn | Emulator |
| --- | --- | --- | --- |
| 01 | [homekit](examples/atoms3-lite/01-homekit) | A HomeKit bridge for the Tuya plugs at home, in a small box that is always on. Each outlet shows up in Apple's Home app. It keeps an energy history, and it can send it to a Cloudflare Worker | ✅ (Wi-Fi and HomeKit start; pairing needs the real board) |

### Shared components

| Component | What it is |
| --- | --- |
| [tr_pid](components/tr_pid) | Portable PID controller with anti-windup and derivative on measurement. Unit-tested on the host. |
| [tr_emu](components/tr_emu) | Virtual screen and head servos for StackChan. The browser emulator shows them next to the console. Emulator only for now. |
| [tr_ota](components/tr_ota) | Home Wi-Fi, updates over Wi-Fi and rollback for the ESP32-S3 boards: StackChan, CoreS3 Lite, StickS3 and AtomS3 Lite. Every example that runs on one of them calls `tr_ota_start()`. BALA2 Fire uses `bala2_link` instead. |
| [tr_board](components/tr_board) | StackChan board parts: screen, touch, head servos, side LEDs, microphones, camera, battery and the other sensors. Also sleep: after a minute with no touch, on battery, it turns off what nobody uses, and a touch wakes it. It also runs on the CoreS3 Lite, which has no body. Changed on 2026-11-29 for that work, not yet tested on StackChan: see [its README](components/tr_board/README.md#on-a-cores3-lite-2026-11-29). |
| [tr_web](components/tr_web) | The robot's web page (`http://stackchan.local/app`), the head and sleep endpoints, and the status screen on the robot. Every example that runs on the robot uses it. |
| [tr_bmm150](components/tr_bmm150) | The BMM150 compass behind the BMI270 (CoreS3), with Bosch's driver: setup, trim correction and self-tests. Not used yet: the CoreS3 Lite's magnets saturate its compass. |
| [tr_stick](components/tr_stick) | The StickS3 board: the M5PM1 power chip (battery, USB, charging, screen power) and the two buttons. |
| [tr_remote](components/tr_remote) | The message a remote (the StickS3) sends to a robot over ESP-NOW: the stick's tilt, which each robot maps to its own joints. |
| [tr_tuya](components/tr_tuya) | Switch Tuya plugs on the home network with no cloud (local protocol 3.3 and 3.4), and read what is on and the power. Unit-tested on the host. |
| [bala2_link](components/bala2_link) | Wi-Fi, updates over Wi-Fi and a small web server for BALA2 Fire (ESP32), all with one key. |
| [bala2_mon](components/bala2_mon) | Watch and tune a BALA2 Fire firmware from a computer or a phone while it runs, over `bala2_link`. |

### Virtual parts for the emulator

| Part | What it is |
| --- | --- |
| [stackchan-body](parts/stackchan-body) | StackChan's body for esp-emu, in Rust: the PY32 (servo power, side LEDs), the two head servos on the serial bus, the head touch and the battery monitor. The browser emulator runs it, so [16-servos](examples/stackchan/16-servos) moves the head with the real driver. Built by `scripts/build-parts.sh`, published with each release. |
| [cores3](parts/cores3) | Every chip on the CoreS3's internal bus: power, IO expander, touch, IMU and compass, clock, light sensor, and the control side of the amp, the microphones and the camera. Checked against tr_board, M5Unified/M5GFX and the official StackChan firmware, which boots on it. |
| [ili9342](parts/ili9342) | The CoreS3's 320×240 screen on SPI. It reads the traffic itself, so M5GFX, `esp_lcd` and tr_lcd all draw on it. |
| [ws2812](parts/ws2812) | WS2812 RGB LEDs on one data pin, read from the signal itself, so any driver works. The browser emulator uses it for the AtomS3 Lite's LED (GPIO 35). |

### Workers and Mac tools

| Folder | What it is |
| --- | --- |
| [workers/talk-key](workers/talk-key) | The robot's bridge to GPT-Live, for 12-talk to 15-follow. The OpenAI key stays in the Worker. It can also ask a notes Worker (a "second brain"), read-only. |
| [workers/rec](workers/rec) | The robot's recordings (14-record) in R2, in the EU, deleted after 30 days. |
| [tools/transcribe](tools/transcribe) | Speech to text and who spoke when on a Mac, in Python (mlx-whisper, pyannote), with benchmarks on public Spanish data. |
| [tools/scribe](tools/scribe) | A native Mac app for the same job, in Swift (WhisperKit, FluidAudio). It lists the robot's recordings in R2. |

## Quick start

You need [Docker](https://docs.docker.com/get-docker/) and Git. ESP-IDF runs inside Docker, so you don't need to install it.

```bash
git clone https://github.com/dromerosm/tiny-robotics-bots.git
cd tiny-robotics-bots
scripts/build.sh examples/stackchan/01-hello
```

The build writes one merged firmware image:

```
out/stackchan-01-hello-esp32s3.bin
```

Already have ESP-IDF v6.1 installed? Run `. $IDF_PATH/export.sh` first and `scripts/build.sh` uses it instead of Docker.

To build everything: `scripts/build-all.sh`.

## Run without the robot

### In the browser

1. Open **https://robotics.diegoromero.es/emulator/**.
2. Pick the chip (**ESP32-S3** for StackChan and the other S3 boards, **ESP32** for BALA2 Fire) and drop the `.bin` from `out/`.
3. It starts on its own. Type commands in the input under the console.

The firmware runs in your browser and is never uploaded. More details, including the limits, are in [docs/emulator.md](docs/emulator.md).

### On your computer

```bash
scripts/install-esp-emu.sh                  # installs the pinned esp-emu in .tools/
scripts/smoke.sh examples/stackchan/01-hello  # runs it and checks the output
.tools/bin/esp-emu --chip esp32s3 --firmware out/stackchan-01-hello-esp32s3.bin
```

## Flash a real robot

Connect the robot over USB-C and flash the merged image at offset 0:

```bash
pip install esptool
esptool --chip esp32s3 write-flash 0x0 out/stackchan-01-hello-esp32s3.bin
```

Use `--chip esp32` for BALA2 Fire. Then open a serial monitor at 115200 baud, for example `python -m serial.tools.miniterm /dev/ttyACM0 115200`.

> **Servo safety (StackChan):** keep the tilt servo between 5° and 85°, as M5Stack recommends. Don't turn the head by hand while the servos are powered.

## Repository layout

```
examples/
  stackchan/NN-name/     ESP-IDF project for StackChan (ESP32-S3)
  bala2-fire/NN-name/    ESP-IDF project for BALA2 Fire (ESP32)
  cores3-lite/NN-name/   ESP-IDF project for the CoreS3 Lite (ESP32-S3)
  sticks3/NN-name/       ESP-IDF project for the StickS3 (ESP32-S3)
  atoms3-lite/NN-name/   ESP-IDF project for the AtomS3 Lite (ESP32-S3)
components/              Shared components used by the examples
parts/                   Virtual parts for esp-emu, in Rust (built to .wasm)
workers/                 Cloudflare Workers the robots talk to
tools/                   Mac tools (speech to text for the recordings)
tests/host/              Unit tests that run on your computer (no ESP-IDF)
scripts/                 build, build-all, build-parts, smoke, test-host, format, install-esp-emu
docs/                    Emulator guide and example guidelines
tools.env                Pinned ESP-IDF image, esp-emu and Rust versions
```

Every example folder has:

| File | Purpose |
| --- | --- |
| `README.md` | What it does, what you learn, how to run it, expected output |
| `CMakeLists.txt`, `main/` | The ESP-IDF project |
| `sdkconfig.defaults` | Target chip and the settings the example needs |
| `smoke.env` | What CI expects to see when it runs the example in the emulator |

## Continuous integration

On every push and pull request, CI:

1. checks C formatting (`clang-format` 18.1.8),
2. runs the host unit tests,
3. tests the virtual parts and builds them to WebAssembly,
4. builds every example with the pinned ESP-IDF image,
5. runs each example that has a `smoke.env` in `esp-emu` and checks its output (it skips the chips esp-emu does not support).

Tagged releases (`v*`) publish every firmware image (`.bin`), the virtual parts (`.wasm`), [LICENSE](LICENSE), [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and SHA-256 checksums on the [Releases](https://github.com/dromerosm/tiny-robotics-bots/releases) page.

## Contributing

Ideas, fixes and new examples are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) and the [example guidelines](docs/writing-examples.md) first. This project follows a [code of conduct](CODE_OF_CONDUCT.md). To report a security problem, see [SECURITY.md](SECURITY.md).

## License and trademarks

The code in this repository is released under the [MIT License](LICENSE). The firmware images also contain code from other projects, under their own licenses. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This is a personal learning project. It is not affiliated with, sponsored by or endorsed by any of the companies named here. Their names are used only to identify the products, tools and services the examples work with.

- M5Stack, StackChan, BALA2, CoreS3, StickS3, AtomS3 and related product names belong to M5Stack Technology Co., Ltd.
- Espressif, ESP32 and ESP-IDF are trademarks of Espressif Systems (Shanghai) Co., Ltd.
- Apple, HomeKit, iPhone, Siri, Apple TV and Mac are trademarks of Apple Inc. The HomeKit examples use Espressif's open HomeKit SDK. They are not MFi certified and are for personal use only.
- Tuya and Smart Life belong to Tuya Inc.
- OpenAI and GPT belong to OpenAI.
- Bosch Sensortec, BMI270 and BMM150 belong to Bosch Sensortec GmbH.
- STMicroelectronics and VL53L1X belong to STMicroelectronics.
- Cloudflare and Workers belong to Cloudflare, Inc.
