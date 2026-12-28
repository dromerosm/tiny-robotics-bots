# Tiny Robotics bots

[![CI](https://github.com/dromerosm/tiny-robotics-bots/actions/workflows/ci.yml/badge.svg)](https://github.com/dromerosm/tiny-robotics-bots/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![ESP-IDF v6.1.1](https://img.shields.io/badge/ESP--IDF-v6.1.1-red.svg)](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/)
[![Website](https://img.shields.io/badge/website-robotics.diegoromero.es-orange.svg)](https://robotics.diegoromero.es)

**Website:** [robotics.diegoromero.es](https://robotics.diegoromero.es) · **Try them in your browser:** [ESP32 Emulator](https://robotics.diegoromero.es/emulator/)

ESP-IDF firmware for two M5Stack robots, **StackChan** and **BALA2 Fire**, and for three spare M5Stack controllers. Each device has its own folder. In it, each step of the work is an **evo**: one small project that builds with one command. The number goes up as the device learns more. Most evos also run in your browser, without the robot.

This is part of [Tiny Robotics](https://robotics.diegoromero.es), a personal project to learn these robots inside out and push them to their limits.

## Contents

- [Devices](#devices)
- [Shared code](#shared-code)
- [Quick start](#quick-start)
- [Run without the robot](#run-without-the-robot)
- [Flash a real robot](#flash-a-real-robot)
- [Repository layout](#repository-layout)
- [Contributing](#contributing)
- [License and trademarks](#license-and-trademarks)

## Devices

Each device folder has a README with a status table: every evo, what it does, whether it ran only in the emulator or on the real device, and which shared code it uses.

| Device | Controller | Chip | Evos | Runs now | Emulator |
| --- | --- | --- | --- | --- | --- |
| [StackChan](stackchan) | StackChan Core (CoreS3) | ESP32-S3 | 18 | evo-20-sleep | Yes, in the [browser](https://robotics.diegoromero.es/emulator/) and with native `esp-emu` |
| [BALA2 Fire](bala2-fire) | M5Stack Fire | ESP32 | 6 | not checked | Yes, in the [browser](https://robotics.diegoromero.es/emulator/) (ESP Emulator) and with [Espressif QEMU](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/tools/qemu.html) |
| [CoreS3 Lite](cores3-lite) (spare controller) | CoreS3 Lite | ESP32-S3 | 5 | evo-05-ap | Not yet |
| [StickS3](sticks3) (spare controller: StackChan's remote, lab Wi-Fi client) | StickS3 | ESP32-S3 | 4 | evo-04-lab-probe | No |
| [AtomS3 Lite](atoms3-lite) (spare controller) | AtomS3 Lite | ESP32-S3 | 0 | nothing yet | Yes, with native `esp-emu` |

"Runs now" was checked on 2026-12-02.

Accessories that are not a device: [Unit ToF4M](accessories/tof4m) (laser distance sensor) and [Servo Kit 360°](accessories/servo-kit-360).

## Shared code

Code that more than one evo needs lives in one place, outside the device folders. Each evo pulls in only what it needs. One copy is left: `talk.c` in CoreS3 Lite evo-03 and evo-04 is a copy of StackChan evo-12's. A shared `tr_talk` is for later.

### Components

| Component | What it is | Used by |
| --- | --- | --- |
| [tr_ota](components/tr_ota) | Home Wi-Fi, updates over Wi-Fi and rollback for the ESP32-S3 boards. Every evo that runs on one of them calls `tr_ota_start()` | StackChan 05–16, CoreS3 Lite 01–07, StickS3 01–04 |
| [tr_board](components/tr_board) | StackChan's board: screen, touch, head servos, side LEDs, microphones, camera, battery, other sensors, and sleep. It also runs on the CoreS3 Lite, which has no body. Changed on 2026-11-29 for that work, not yet tested on StackChan: see [its README](components/tr_board/README.md#on-a-cores3-lite-2026-11-29) | StackChan 05–16, CoreS3 Lite 02–07, StickS3 01–04 (headers only) |
| [tr_web](components/tr_web) | The robot's web page (`http://stackchan.local/app`), the head and sleep endpoints, and the status screen | StackChan 05–15 |
| [tr_remote](components/tr_remote) | The message a remote sends to a robot over ESP-NOW: the stick's tilt | StackChan 15, StickS3 02 |
| [tr_lab_client](components/tr_lab_client) | Lab Wi-Fi joins, profile and TLS checks, display and diagnostic evidence | StickS3 03–04 |
| [tr_stick](components/tr_stick) | The StickS3 board: the M5PM1 power chip and the two buttons | StickS3 01–04 |
| [tr_emu](components/tr_emu) | A virtual screen and head servos for StackChan, shown by the browser emulator | StackChan 04 |
| [tr_pid](components/tr_pid) | A portable PID controller with anti-windup. Unit-tested on the host | BALA2 Fire 01 |
| [bala2_link](components/bala2_link) | Wi-Fi, updates over Wi-Fi and a small web server for BALA2 Fire (ESP32) | BALA2 Fire 06 |
| [bala2_mon](components/bala2_mon) | Watch and tune a BALA2 Fire firmware while it runs, over `bala2_link` | BALA2 Fire 06 |
| [tr_bmm150](components/tr_bmm150) | The BMM150 compass (CoreS3), with Bosch's driver | Not used yet: the CoreS3 Lite's magnets saturate its compass |

### Virtual parts for the emulator

| Part | What it is | Used by |
| --- | --- | --- |
| [stackchan-body](parts/stackchan-body) | StackChan's body for esp-emu, in Rust: servo power, side LEDs, the two head servos, head touch, battery monitor | StackChan (for example [evo-16](stackchan/evo-16-servo-console), which moves the head with the real driver) |
| [cores3](parts/cores3) | Every chip on the CoreS3's internal bus | StackChan, CoreS3 Lite |
| [ili9342](parts/ili9342) | The CoreS3's 320×240 screen on SPI | StackChan, CoreS3 Lite |
| [ws2812](parts/ws2812) | WS2812 RGB LEDs on one data pin | AtomS3 Lite's LED |

`scripts/build-parts.sh` builds them. Each release publishes them.

### Workers and Mac tools

| Folder | What it is | Used by |
| --- | --- | --- |
| [workers/talk-key](workers/talk-key) | The bridge to GPT-Live. The OpenAI key stays in the Worker | StackChan 12–15, CoreS3 Lite 03 (Talk) |
| [workers/rec](workers/rec) | Recordings in R2, in the EU, deleted after 30 days | StackChan 14–15 |
| [workers/kitchen](workers/kitchen) | AEMET's weather and warnings, tram and bus times and photos from a private R2 bucket, as plain text for a small board. It also keeps the board's recordings in a second bucket | CoreS3 Lite 07 |
| [tools/kitchen-photos](tools/kitchen-photos) | Gets photos ready for the board's screen (320 x 240, 16-bit colors) and uploads them, in Python | CoreS3 Lite 07 |
| [tools/door-nn](tools/door-nn) | Trains the small neural network that knows when the fridge door moves, in Python | CoreS3 Lite 07 |
| [tools/transcribe](tools/transcribe) | Speech to text and who spoke when on a Mac, in Python | Recordings from StackChan 14–15 |
| [tools/scribe](tools/scribe) | A native Mac app for the same job, in Swift. It lists the recordings in R2 | Recordings from StackChan 14–15 |

## Quick start

You need [Docker](https://docs.docker.com/get-docker/) and Git. ESP-IDF runs inside Docker, so you don't need to install it.

```bash
git clone https://github.com/dromerosm/tiny-robotics-bots.git
cd tiny-robotics-bots
scripts/build.sh stackchan/evo-01-hello
```

The build writes one merged firmware image:

```
out/stackchan-evo-01-hello-esp32s3.bin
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
scripts/smoke.sh stackchan/evo-01-hello  # runs it and checks the output
.tools/bin/esp-emu --chip esp32s3 --firmware out/stackchan-evo-01-hello-esp32s3.bin
```

## Flash a real robot

Connect the robot over USB-C and flash the merged image at offset 0:

```bash
pip install esptool
esptool --chip esp32s3 write-flash 0x0 out/stackchan-evo-01-hello-esp32s3.bin
```

Use `--chip esp32` for BALA2 Fire. Then open a serial monitor at 115200 baud, for example `python -m serial.tools.miniterm /dev/ttyACM0 115200`.

> **Servo safety (StackChan):** keep the tilt servo between 5° and 85°, as M5Stack recommends. Don't turn the head by hand while the servos are powered.

## Repository layout

```
stackchan/               StackChan (ESP32-S3)
  evo-NN-<function>/     one ESP-IDF project per evo
  docs/                  notes on the controller
  emulator/              scripts to run firmware in esp-emu
  README.md              status table
bala2-fire/              BALA2 Fire (ESP32), same shape, emulator/ is QEMU
cores3-lite/             CoreS3 Lite (ESP32-S3): evos, docs/
sticks3/                 StickS3 (ESP32-S3): evos, docs/
atoms3-lite/             AtomS3 Lite (ESP32-S3): docs/ only for now
accessories/             Notes on units that are not a device (ToF4M, Servo Kit 360)
components/              Shared ESP-IDF components
parts/                   Virtual parts for esp-emu, in Rust (built to .wasm)
workers/                 Cloudflare Workers the devices talk to
tools/                   Computer tools (speech to text, photos for a screen, a door model)
tests/host/              Unit tests that run on your computer (no ESP-IDF)
scripts/                 build, build-all, list-examples, changed-evos, build-parts, smoke, test-host, format, install-esp-emu
docs/                    Emulator guide and how to write an evo
tools.env                Pinned ESP-IDF image, esp-emu and Rust versions
```

Every evo folder has:

| File | Purpose |
| --- | --- |
| `README.md` | What it does, what you learn, how to run it, expected output |
| `CMakeLists.txt`, `main/` | The ESP-IDF project |
| `sdkconfig.defaults` | Target chip and the settings the evo needs |
| `smoke.env` | What CI expects to see when it runs the evo in the emulator |

## Continuous integration

On every push and pull request, CI:

1. checks C formatting (`clang-format` 18.1.8),
2. runs the host unit tests,
3. tests the virtual parts and builds them to WebAssembly when `parts/` changes,
4. builds the evos the change touches, with the pinned ESP-IDF image,
5. runs each of those evos that has a `smoke.env` in `esp-emu` and checks its output (it skips the chips esp-emu does not support).

So CI stays fast for small changes. [`scripts/changed-evos.sh`](scripts/changed-evos.sh) picks the evos. A change inside one evo builds only that evo. A change to the docs builds nothing. A change to something shared (`components/`, `scripts/`, `tools.env`, the workflows) builds them all. Two scripts are left out, `format.sh` and `test-host.sh`: they check the source on every change, and no firmware comes from them. A run started by hand from the Actions tab also builds them all, and so does every release.

Tagged releases (`v*`) publish every firmware image (`<device>-evo-NN-<function>-<chip>.bin`), the virtual parts (`.wasm`), [LICENSE](LICENSE), [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and SHA-256 checksums on the [Releases](https://github.com/dromerosm/tiny-robotics-bots/releases) page.

## Contributing

Ideas, fixes and new evos are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) and [how to write an evo](docs/writing-evos.md) first. This project follows a [code of conduct](CODE_OF_CONDUCT.md). To report a security problem, see [SECURITY.md](SECURITY.md).

## License and trademarks

The code in this repository is released under the [MIT License](LICENSE). The firmware images also contain code from other projects, under their own licenses. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This is a personal learning project. It is not affiliated with, sponsored by or endorsed by any of the companies named here. Their names are used only to identify the products, tools and services this code works with.

- M5Stack, StackChan, BALA2, CoreS3, StickS3, AtomS3 and related product names belong to M5Stack Technology Co., Ltd.
- Espressif, ESP32 and ESP-IDF are trademarks of Espressif Systems (Shanghai) Co., Ltd.
- Apple, iPhone and Mac are trademarks of Apple Inc.
- OpenAI and GPT belong to OpenAI.
- Bosch Sensortec, BMI270 and BMM150 belong to Bosch Sensortec GmbH.
- STMicroelectronics and VL53L1X belong to STMicroelectronics.
- Cloudflare and Workers belong to Cloudflare, Inc.
