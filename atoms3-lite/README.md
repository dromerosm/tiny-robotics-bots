# AtomS3 Lite

A tiny spare ESP32-S3 controller with no screen and no battery. We have two. [M5Stack docs](https://docs.m5stack.com/en/core/AtomS3-Lite)

- Notes: [docs/](docs/README.md)

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh atoms3-lite/<evo>`. The evos run on the second Atom (`atom2`).

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-ota](evo-01-ota) | Home Wi-Fi and updates over the air. The base for the other evos | tested on robot | tr_ota |
| [evo-02-csi](evo-02-csi) | Wi-Fi as a motion sensor: the CSI of the router's answers, a motion score, and a UDP stream for a computer | **on the robot now** | tr_ota |

Status:
- **tested on robot:** checked on our Atom, as its README says.
- **on the robot now:** what the second Atom runs today (checked on 2026-12-04).

The [ws2812](../parts/ws2812) virtual part plays the board's LED in the emulator.
