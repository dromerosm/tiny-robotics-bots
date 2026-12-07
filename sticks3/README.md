# StickS3

A spare ESP32-S3 controller, not on a robot. It works as StackChan's remote, and as a Wi-Fi client for the CoreS3 Lite's lab network. [M5Stack docs](https://docs.m5stack.com/en/core/StickS3)

- Notes: [docs/](docs/README.md)

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh sticks3/<evo>`.

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-ota](evo-01-ota) | Home Wi-Fi, updates over the air, a status screen, a bubble level and a panel. The base for the other evos | tested on robot | tr_ota, tr_stick, tr_board (headers only) |
| [evo-02-remote](evo-02-remote) | Mini apps on the side button. One is a remote: tilt the stick and StackChan's head follows, over ESP-NOW | tested on robot | tr_ota, tr_stick, tr_remote, tr_board (headers only) |
| [evo-03-lab-client](evo-03-lab-client) | A Wi-Fi client for the CoreS3 Lite's lab network: joins each security profile, checks its HTTPS servers, and shows the results on the screen and on a page | tested on robot | tr_lab_client, tr_ota, tr_stick, tr_board (headers only) |
| [evo-04-lab-probe](evo-04-lab-probe) | Checks the CoreS3 lab and reports the evidence for each verdict | **on the robot now** | tr_lab_client, tr_ota, tr_stick, tr_board (headers only) |

Status:
- **tested on robot:** checked on our stick, as its README says.
- **on the robot now:** what the stick runs today (checked on 2026-12-07).

The shared code is in [components/](../components). StackChan's side of the remote is in [evo-15-follow-talk](../stackchan/evo-15-follow-talk). The lab network comes from [CoreS3 Lite evo-05-ap](../cores3-lite/evo-05-ap).
