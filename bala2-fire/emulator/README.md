# BALA2 Fire emulator

Run firmware for the classic ESP32 (the ESP32-D0WDQ6 in BALA2 Fire's M5Stack Fire) without the robot. It uses Espressif's QEMU, with our own `bala2-fire` machine: the chip plus the robot around it (buttons, IMU, motor base, power chip, and a model of how the robot moves). It runs natively, under Node, or in the browser as WebAssembly. On the site, the emulator page (https://robotics.diegoromero.es/emulator/) runs it in the browser: pick **BALA2 Fire · ESP32**.

Only the scripts live in git. Everything they create goes to `.work/`, which is ignored.

## Requirements

- macOS or Linux with Docker running
- About 6 GB of free disk (ESP-IDF image, Emscripten image, QEMU build)
- Node 22 or newer, only for `run-wasm-node.sh`

## Use

```bash
./build-fw.sh          # build ESP-IDF's hello_world for ESP32, configured like the Fire
./build-native.sh      # build native QEMU (Linux, in Docker), as a baseline
./run-native.sh        # run hello_world in native QEMU
./build-wasm.sh        # build QEMU as WebAssembly (about 10 minutes the first time)
./package-release.sh   # pack it into .work/release/qemu-esp32-wasm.tar.gz, as a release does
./run-wasm-node.sh     # run hello_world in the WebAssembly QEMU, under Node
```

Pass another ESP-IDF example to `build-fw.sh` and its name to the run scripts:

```bash
./build-fw.sh system/console/basic
./run-wasm-node.sh basic 120
```

With `PORT`, native QEMU gives the firmware a network. QEMU has no Wi-Fi radio for this chip, so the firmware must use QEMU's Ethernet card (`open_eth`, the ESP-IDF option `CONFIG_ETH_USE_OPENETH`). Its port 80 is then at `http://127.0.0.1:8099` on your computer:

```bash
PORT=8099 ./run-native.sh balance-net 600
```

Only TCP is passed on. The browser version has no network. The BALA2 firmware with this card is the `qemu` variant of [evo-06-balance](../evo-06-balance).

`MACHINE=bala2-fire` runs our robot machine instead of Espressif's plain `esp32` machine, as the site does:

```bash
MACHINE=bala2-fire ./run-native.sh balance 60
```

`build-fw.sh` adds `sdkconfig.fire` (16 MB flash, PSRAM on) and writes a full 16 MB flash image to `.work/fw/<name>/build/flash.bin`.

## The BALA2 Fire machine

The code is in our fork of QEMU, branch [`bala2-fire-devices`](https://github.com/dromerosm/eink-qemu/tree/bala2-fire-devices). Espressif's `esp32` machine stays as it was, so other firmware runs as before.

| Part | Where | What it models |
| --- | --- | --- |
| Buttons A, B, C | GPIO 39, 38, 37 | Pulled up, low while pressed. A GPIO model for the classic ESP32 (`hw/gpio/esp32_gpio.c`), on only in this machine |
| MPU-6886 IMU | I2C 0x68 | From its datasheet (DS-000193 1.1): register map and reset values, sample rate, full scales, the 1 KB FIFO, sleep, a small offset and noise (`hw/misc/mpu6886.c`) |
| BALA2 base (STM32) | I2C 0x3A | Motor speed, encoders, servo pulses, from M5Stack's drivers: no data sheet exists (`hw/misc/bala2_fire.c`) |
| IP5306 power chip | I2C 0x75 | From Injoinic's register file: battery level, charging (`hw/misc/ip5306.c`) |
| How the robot moves | | A two-wheeled pendulum in emulated time, with the numbers measured on our robot (`hw/misc/bala2_fire.c`) |
| Wi-Fi | | The driver starts, but there is no radio: it finds no network |

The model of how the robot moves comes from `sim_step()` in [evo-06-balance](../evo-06-balance) and the numbers in its README:

- Each motor reaches the speed it is told after a 20 ms delay, with an 80 ms lag: 0.44 m/s at PWM 500, with the robot's weight. A stopped wheel starts at PWM 55; a turning one keeps going above 31.
- The motors set the wheels' speed against the body, so the axle also rolls with the body. The pendulum length about the floor is 91 mm, from the fall tests (λ = 10.4 1/s). The motor pushes back on the body when it speeds up the wheels; that term is an estimate (center of mass 65 mm over the axle).
- It lies on the floor at 45° on its front and 42° on its back. The IMU sits 60 mm over the axle and feels gravity plus the body's own acceleration.
- A hand can hold it off the floor and turn it upright at up to 120°/s, so the gyro sees the move.

QEMU properties (with `qom-get` and `qom-set`, over QMP or the monitor): on `/machine`, `button-a`, `button-b` and `button-c`; on `/machine/bala2`, `held`, `hold-angle` (degrees), `push` (degrees per second), `status` (the state as JSON) and the model's numbers (`body-l`, `couple`, `motor-tau`, `motor-delay-ms`, `m-s-per-pwm`); on `/machine/power`, `battery` and `charging`.

**Time.** For firmware built with ESP-IDF 5 or newer, the site runs QEMU with `-icount shift=3,align=on`: emulated time comes from the instructions run, not from the computer's clock. On a slow computer the robot is slower, but its firmware never sees a late control loop. Without it, 06-balance often stopped with "loop late". Two changes in our QEMU make this work for an ESP32. With icount, both cores share one host thread. A core that waits for the other (ESP-IDF's DPORT access stall) could use up to 50 ms of emulated time each time; the time slice is now 50 µs. And when both cores are idle, emulated time never jumps past the next timer, even if the host thread wakes up late.

**The I2C controller.** M5Stack's `bala2.bin` uses an old Arduino I2C driver that starts a transfer with an empty FIFO and fills it from the interrupt. QEMU ran the whole command list at once and aborted. The controller now waits for the CPU to fill or drain the FIFO, as the chip does. This also fixes the stock `esp32` machine.

### Tests

`tests/run-bala2-test.sh <image> <scenario>` runs native QEMU in Docker and drives it over QMP. Put the images in `.work/test/`, padded to 16 MB.

- `ours` (`bala2-fire-06-balance-esp32.bin`, with `QEMU_EXTRA="-icount shift=3,align=on"`): the firmware finds the IMU and calibrates, runs on the real devices, lies on its front, starts balancing when picked up, balances 20 s after you let go, stops on button B and falls, and button C turns on auto stand-up. All pass (worst tilt 5.5°).
- `official` (M5Stack's `bala2.bin`, moved to 0x1000): it boots to `setup()`, reads the IMU and drives the motors through the base, and does not crash after the first boot. All pass.

`PHYS="body-l=0.07 couple=0.3"` tries other model numbers. `tests/sample_pcs.py` samples both cores' program counters, to find where a firmware waits.

## In the browser

`build-wasm.sh` writes the build to `.work/wasm/`. `package-release.sh` packs it into one file, `qemu-esp32-wasm.tar.gz`, with the ESP32 ROMs, QEMU's license (`COPYING`) and `SOURCE.txt` (the exact source commit and the build recipe).

Each release of this repo ships that file, listed in `SHA256SUMS`. CI builds it too, with a cache that only rebuilds when `versions.env` or `build-wasm.sh` changes. The website takes the file from a release and serves it at `/emulator/qemu/`, so it never builds QEMU itself.

The page needs cross-origin isolation, because QEMU uses threads. It sends `Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp`. It works in recent Chrome, Edge, Firefox and Safari.

We first used `COEP: credentialless`, but Safari does not support it. Safari ignored the header, the page was not isolated, and QEMU did not start. With `require-corp`, every external file on the page must send CORP or CORS headers. The M5Stack images do not, so the emulator page shows the Components menu without them.

## Versions

Pinned in `versions.env`. The QEMU source is our public fork [dromerosm/eink-qemu](https://github.com/dromerosm/eink-qemu) of [eink-qemu](https://github.com/serialx/eink-qemu), at a fixed commit of branch `bala2-fire-devices`. It is upstream QEMU 11.1.2 with Espressif's ESP32 models and Kohei Tokunaga's WebAssembly backend ([qemu-wasm](https://github.com/ktock/qemu-wasm)), plus our changes above. QEMU is GPLv2: the release file carries the license, the exact source link and a list of our changes (`SOURCE.txt`), and the site serves them in `/emulator/qemu/`. Push a new commit to the fork before a release builds it.

To work on the fork, change `.work/src/qemu` (a checkout of the fork) and build it as it is with `QEMU_LOCAL=1 ./build-native.sh` or `QEMU_LOCAL=1 ./build-wasm.sh`. Without `QEMU_LOCAL`, the scripts check out the pinned commit and overwrite that tree.

## Limits

- No screen, speaker, microSD or compass (BMM150). Wi-Fi starts but has no radio.
- M5Stack's `bala2.bin` does not balance in our model yet. Its control law asks for too little until the robot leans about 2°, so it falls. Our 06-balance does balance. The model's numbers are measured, except the motor's push on the body.
- Firmware made with ESP-IDF older than 5 runs without icount (`bala2.bin` is ESP-IDF 3). With icount its second core does not start. Without it, on a cold boot its second core crashes once and the chip restarts, then it runs. The stock `esp32` machine does the same, so it is a QEMU limit.
- PSRAM is 4 MB, not 8 MB. The ESP32 only maps 4 MB directly; the rest needs the himem API.
- The chip reports silicon revision v0.0.
- WebAssembly is slower than native. Boot to `app_main` takes about 1 second, but heavy flash work (like formatting a FAT partition) can be 10 times slower.
- The browser version shows no CPU cores, GPIO or speed. With icount the robot runs a little slower than real time: about 0.7 times real speed in Chrome on our Mac.

`PRIOR-ART.md` lists other ways to run ESP32 firmware in a browser, and what we can and cannot claim about this one.
