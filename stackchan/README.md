# StackChan

A small desktop robot with a face on a screen and a head on two servos. Its controller is the StackChan Core (ESP32-S3, the same chips as a CoreS3). [M5Stack docs](https://docs.m5stack.com/en/StackChan)

- Notes on the controller: [docs/stackchan-core.md](docs/stackchan-core.md)
- Run firmware without the robot: [emulator/](emulator/README.md) (esp-emu, ESP32-S3)

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh stackchan/<evo>`. The number goes up as the robot learns more. Gaps are numbers we no longer use.

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-hello](evo-01-hello) | Boots, prints chip details and a heartbeat, answers commands on the serial port | emulator-only | none |
| [evo-02-console](evo-02-console) | A command line on the serial port, with ESP-IDF's `console` | emulator-only | none |
| [evo-03-tasks](evo-03-tasks) | Three FreeRTOS tasks: read a sensor (simulated), filter, react | emulator-only | none |
| [evo-04-face-emu](evo-04-face-emu) | A face and head moves on the emulator's virtual screen and servos | emulator-only | tr_emu |
| [evo-05-ota](evo-05-ota) | Joins the home Wi-Fi and takes updates over the air, with rollback | tested on robot | tr_ota, tr_board, tr_web |
| [evo-06-status](evo-06-status) | The robot's status on the real screen, and sleep when nobody uses it | tested on robot | tr_ota, tr_board, tr_web |
| [evo-07-head-web](evo-07-head-web) | Moves the head from a web page the robot serves, or with `curl` | tested on robot | tr_ota, tr_board, tr_web |
| [evo-08-face](evo-08-face) | The face on the real screen, a head that looks around, audio and camera views | tested on robot | tr_ota, tr_board, tr_web |
| [evo-09-wifi-scan](evo-09-wifi-scan) | evo-08 without microphones and camera, plus a list of Wi-Fi networks | tested on robot | tr_ota, tr_board, tr_web |
| 10 | Merged into evo-11 | retired | |
| [evo-11-face-track](evo-11-face-track) | The head follows the biggest face, and searches the room when there is none | tested on robot | tr_ota, tr_board, tr_web |
| [evo-12-talk](evo-12-talk) | A spoken talk with GPT-Live, full duplex, with echo cancelling | tested on robot | tr_ota, tr_board, tr_web |
| 13 | Removed (home project) | retired | |
| [evo-14-record](evo-14-record) | evo-12 plus a mode that records the room to R2 | tested on robot | tr_ota, tr_board, tr_web |
| [evo-15-follow-talk](evo-15-follow-talk) | Follows your face, then stops to talk or record. Takes head moves from the StickS3 | tested on robot | tr_ota, tr_board, tr_web, tr_remote |
| [evo-16-servo-console](evo-16-servo-console) | The head servos from the serial console, with the real driver | tested on robot | tr_ota, tr_board |
| [evo-17-motion](evo-17-motion) | 15-follow, but with no face the head turns toward movement, with help from the light and proximity sensor. A 2x zoom finds faces farther away. No radar | tested on robot | tr_ota, tr_board, tr_web, tr_remote |
| [evo-18-aim](evo-18-aim) | 17-motion, but the head keeps to one face, smooths its place and aims at where it is now | tested on robot | tr_ota, tr_board, tr_web, tr_remote |
| [evo-19-watch](evo-19-watch) | 18-aim, but with no face it looks for movement 10 times per second, not 2, and turns only when 2 of the last 3 frames agree | tested on robot | tr_ota, tr_board, tr_web, tr_remote |
| [evo-20-sleep](evo-20-sleep) | 19-watch, but on battery it sleeps after 2 minutes with no face, with Wi-Fi connected, and a touch on the head wakes it. About 15 mA asleep, not 111 | **on the robot now** | tr_ota, tr_board, tr_web, tr_remote |
| 17 | Removed (home project) | retired | |

Status:
- **emulator-only:** runs in the emulator. Not tried on the robot.
- **tested on robot:** checked on our robot, as its README says.
- **on the robot now:** what the robot runs today (checked on 2026-12-11).
- **retired:** no longer here. The code is in the git history.

## Benches

A bench compares two ways of doing the same thing on the same robot. It builds like an evo: `scripts/build.sh stackchan/<bench>`.

| Bench | What it compares | Status |
| --- | --- | --- |
| [bench-01-official](bench-01-official) | Our face following and our look for people against M5Stack's own: the UiFlow2 face tracking example and the factory firmware's idle moves | simulation only. Not tried on the robot |

The shared code is in [components/](../components). [workers/talk-key](../workers/talk-key) serves evo-12 to evo-15 and evo-17, and [workers/rec](../workers/rec) serves evo-14, evo-15 and evo-17.
