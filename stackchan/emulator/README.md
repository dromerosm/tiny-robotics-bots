# StackChan emulator

Run ESP32-S3 firmware (the chip in StackChan's CoreS3) on your computer, without the robot. It uses Espressif's [ESP Emulator](https://github.com/espressif/esp-emulator) (beta) and builds firmware with ESP-IDF inside Docker, so you don't need ESP-IDF installed.

Only the scripts live in git. Everything they create goes to `.work/`, which is ignored.

## Requirements

- macOS on Apple Silicon or Linux (x86_64 or arm64)
- Docker running
- About 4 GB of free disk for the ESP-IDF image

## Use

```bash
./setup.sh     # install esp-emu in .work/bin and pull the ESP-IDF image
./build.sh     # build ESP-IDF's hello_world for ESP32-S3
./run.sh       # run it in the emulator
```

Build another ESP-IDF example by passing its path under ESP-IDF's `examples/`:

```bash
./build.sh get-started/blink
./run.sh blink --timeout 10s
```

When you pass your own options to `run.sh`, they replace the default ones (`--timeout 20s --exit-on "Restarting now."`).

## CoreS3 profile

`run-cores3.sh` runs any merged ESP32-S3 image on a board that looks like a CoreS3 to the firmware: 8 MB PSRAM and fake I2C devices with the right chip IDs. Without them, most CoreS3 firmware stops at boot because the power chip (AXP2101) does not answer.

```bash
./run-cores3.sh path/to/merged-binary.bin --timeout 30s
```

The devices sit on I2C port 1, the CoreS3's internal bus. To use another port, set `I2C_PORT`, for example `I2C_PORT=0 ./run-cores3.sh ...`.

| Address | Chip | Preloaded |
|---|---|---|
| 0x34 | AXP2101 power chip | chip ID, on external power, battery 80% |
| 0x58 | AW9523 IO expander | chip ID |
| 0x38 | FT6336 touch | version info, no touch |
| 0x69 | BMI270 IMU | chip ID, init done |
| 0x23 | LTR-553 light and proximity | part and maker IDs |
| 0x21 | GC0308 camera | chip ID |
| 0x51 | BM8563 real-time clock | all zero |
| 0x40 | ES7210 microphone codec | none |
| 0x36 | AW88298 speaker amplifier | none |
| 0x6F | PY32 IO expander (StackChan base) | all zero |
| 0x68 | Si12T head touch (StackChan base) | all zero, no touch |

They are simple register files: they keep what the firmware writes and return it on read. They don't behave like the real chips, so there is no real battery, touch or motion data.

The official StackChan firmware (`StackChan-UserDemo` from M5Burner, tested with V1.5.1) passes all I2C checks with this profile. Then it stops when it sets up the screen, because esp-emu does not model the SPI display.

## Run it in the browser

There is also a browser version: **https://espressif.github.io/esp-emulator/**. It runs in your tab, and the firmware never leaves your computer. It shows the console, GPIO pins, registers and memory.

1. Run `./build.sh`. You only need Docker for this; `esp-emu` itself is not needed.
2. Open the page and pick **ESP32-S3**.
3. Drop `.work/hello_world/build/merged-binary.bin` on the page and press **Run**.

The browser version has no network. For Wi-Fi tests, use `./run.sh`.

## Versions

Pinned in `versions.env`: esp-emu and the ESP-IDF Docker image. To update, change the file and run `./setup.sh` again.

## Limits

- The emulator supports ESP32-S3, not the original ESP32. For BALA2 Fire, see [`bala2-fire/emulator`](../../bala2-fire/emulator/README.md) (Espressif's QEMU, native only; the site's browser emulator runs BALA2 Fire on esp-emu).
- It does not model StackChan's board: no screen, servos, camera or real sensors. `--i2c-dev PORT:ADDR[,fill=0xNN][,reg=REG=VAL]` adds a simple I2C device that stores what you write and can start with preset registers, which helps firmware get past init. `run-cores3.sh` sets them up for you.
