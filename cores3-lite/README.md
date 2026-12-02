# CoreS3 Lite

A spare ESP32-S3 controller, not on a robot. It has the same chips on the same pins as StackChan's head, so it runs StackChan's board code with no body. [M5Stack docs](https://docs.m5stack.com/en/core/CoreS3-Lite)

- Notes: [docs/](docs/README.md)

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh cores3-lite/<evo>`.

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-ota](evo-01-ota) | Joins the home Wi-Fi and takes updates over the air, with rollback. The base for the other evos | tested on robot | tr_ota |
| [evo-02-board-check](evo-02-board-check) | Checks every part of the board, from a web page of its own | tested on robot | tr_ota, tr_board |
| [evo-03-apps](evo-03-apps) | A menu of icons: status, Wi-Fi scan, Photocall and Talk | **on the robot now** | tr_ota, tr_board |

Status:
- **tested on robot:** checked on our board, as its README says.
- **on the robot now:** what the board runs today (checked on 2026-12-02).

The shared code is in [components/](../components). Talk in evo-03 uses [workers/talk-key](../workers/talk-key).
