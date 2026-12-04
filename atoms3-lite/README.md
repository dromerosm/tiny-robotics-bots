# AtomS3 Lite

A tiny spare ESP32-S3 controller with no screen and no battery. We have two. [M5Stack docs](https://docs.m5stack.com/en/core/AtomS3-Lite)

- Notes: [docs/](docs/README.md)

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh atoms3-lite/<evo>`. The evos run on the second Atom (`atom2`).

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-ota](evo-01-ota) | Home Wi-Fi and updates over the air. The base for the other evos | **on the robot now** | tr_ota |

Status:
- **on the robot now:** what the second Atom runs today (checked on 2026-12-04).

The [ws2812](../parts/ws2812) virtual part plays the board's LED in the emulator.
