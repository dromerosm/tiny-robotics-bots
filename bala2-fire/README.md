# BALA2 Fire

A two-wheeled robot that balances on its own. Its controller is the M5Stack Fire (classic ESP32). [M5Stack docs](https://docs.m5stack.com/en/app/Bala2-Fire)

- Notes on our robot: [docs/robot.md](docs/robot.md)
- Notes on the controller: [docs/fire.md](docs/fire.md)
- Run firmware without the robot: [emulator/](emulator/README.md) (QEMU, natively). The site's browser emulator runs BALA2 Fire on esp-emu.

## Evos

Each evo is one ESP-IDF project. It builds with `scripts/build.sh bala2-fire/<evo>`.

| Evo | What it does | Status | Shared code |
| --- | --- | --- | --- |
| [evo-01-balance-sim](evo-01-balance-sim) | A PID loop that balances a simulated robot | emulator-only | tr_pid |
| [evo-02-battery](evo-02-battery) | Reads the battery level and charging state (IP5306) | tested on robot | none |
| [evo-03-imu-calibration](evo-03-imu-calibration) | Calibrates the gyro at each boot and shows the tilt | tested on robot | none |
| [evo-04-wheels](evo-04-wheels) | Turns each wheel from the buttons and reads the encoders | tested on robot | none |
| [evo-05-speed-sweep](evo-05-speed-sweep) | Measures the real wheel speed for each speed value | tested on robot | none |
| [evo-06-balance](evo-06-balance) | Stays upright, with tuning and updates over Wi-Fi | tested on robot | bala2_link, bala2_mon |

Status:
- **emulator-only:** runs in the emulator. Not tried on the robot.
- **tested on robot:** checked on our robot, as its README says. On 2026-12-02 the robot did not answer on the network, so we could not check what it runs now.

The shared code is in [components/](../components).
