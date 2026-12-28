# CoreS3 Lite

A spare ESP32-S3 controller, not on a robot. It has the same chips on the same pins as StackChan's head, so it runs StackChan's board code with no body. [M5Stack docs](https://docs.m5stack.com/en/core/CoreS3-Lite)

- Notes: [docs/](docs/README.md)

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh cores3-lite/<evo>`.

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-ota](evo-01-ota) | Joins the home Wi-Fi and takes updates over the air, with rollback. The base for the other evos | tested on robot | tr_ota |
| [evo-02-board-check](evo-02-board-check) | Checks every part of the board, from a web page of its own | tested on robot | tr_ota, tr_board |
| [evo-03-apps](evo-03-apps) | A menu of icons: status, Wi-Fi scan, Photocall and Talk | tested on robot | tr_ota, tr_board |
| [evo-04-talk](evo-04-talk) | A talking companion: Talk with an animated knight, a choice of voice, photos, and settings behind a gear | tested on robot | tr_ota, tr_board |
| [evo-05-ap](evo-05-ap) | A Wi-Fi access point for a lab, with every security mode the chip can offer (open, OWE, WPA, WPA2, WPA2/WPA3, WPA3-SAE), a QR code and the clients on the screen | tested on robot | tr_ota, tr_board |
| [evo-06-video](evo-06-video) | A spoken talk with GPT-Live (`gpt-live-1.2`) that sees the camera as live video, over WebRTC straight from the board. Updates over Wi-Fi, on-screen buttons, the whole talk on screen, a camera window, info pages, and low power after 1 minute idle (a touch wakes it) | tested on robot; talk with the camera on tested (2 frames a second, 160 x 120) | tr_ota, tr_board |
| [evo-07-kitchen](evo-07-kitchen) | A kitchen magnet for the fridge: a large clock, up to three timers with one tap, an alarm, and sleep after 5 minutes with no touch. A touch, a hand, the light or a move wakes it | **on the robot now**; tested over the network (timers, alarm, sleep). The sound and the wake by hand, light and move are still to check | tr_ota, tr_board |

Status:
- **tested on robot:** checked on our board, as its README says.
- **on the robot now:** what the board runs today (checked on 2026-12-06).

The shared code is in [components/](../components). Talk in evo-03, evo-04 and evo-06 uses [workers/talk-key](../workers/talk-key).
