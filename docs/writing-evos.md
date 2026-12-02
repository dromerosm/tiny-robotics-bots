# Writing an evo

An evo is one step in a device's work: one small ESP-IDF project. Good evos are small, focused and easy to run. Please follow these guidelines.

## Principles

1. **One idea per evo.** If you need to explain two unrelated things, make two evos.
2. **Runs out of the box.** It builds with `scripts/build.sh` and needs no extra setup.
3. **Emulator first.** Make the evo run in the browser emulator: esp-emu for StackChan (ESP32-S3), QEMU for BALA2 Fire (ESP32). Simulate missing hardware, and keep the simulation behind a small function that is easy to swap for the real driver.
4. **Safe on the robot.** Never drive servos or motors beyond safe limits. StackChan's tilt servo must stay between 5° and 85°.
5. **Readable over clever.** Short functions, clear names, comments that explain *why*.

## Layout

```
<device>/evo-NN-<function>/
  README.md            required
  CMakeLists.txt       project(<name>)
  sdkconfig.defaults   must set CONFIG_IDF_TARGET
  smoke.env            required (EMU_CHIP may be empty)
  main/
    CMakeLists.txt     list PRIV_REQUIRES explicitly
    main.c
```

- `<device>` is `stackchan`, `bala2-fire`, `cores3-lite`, `sticks3` or `atoms3-lite`.
- `NN` is the next free two-digit number for that device. Never reuse a number, even a free one: old notes and commits still name it.
- `<function>` says in one or two words what the evo does: `talk`, `face-track`, `board-check`.
- Code that more than one evo needs goes in `components/<tr_name>/`, never in a copy,, written in portable C with host tests in `tests/host/` when possible.
- An ESP32-S3 evo that runs on the device calls `tr_ota_start()` at boot. Without it, an update over Wi-Fi rolls back on the next restart, and the robot can't take the next update. See [`tr_ota`](../components/tr_ota).

## README

Use the same sections as the other evos:

1. Title and one-paragraph summary
2. Table: robot, level, emulator support, hardware used
3. What you learn
4. Build
5. Run it (browser, native emulator, robot)
6. Expected output, copied from a real run
7. How it works
8. Try next

## smoke.env

```sh
EMU_CHIP=esp32s3        # empty if esp-emu cannot run it
INJECT_ON="stackchan>"  # optional: wait for this text...
INJECT="help\n"         # ...then type this
EXPECT="text that proves it works"
TIMEOUT=20s             # optional
```

Pick an `EXPECT` that only appears when the evo really works, and wait for a prompt that shows the firmware is ready before you inject input.

## Before you open a pull request

```bash
scripts/format.sh                     # needs: pip install clang-format==18.1.8
scripts/test-host.sh
scripts/build.sh <device>/evo-NN-<function>
scripts/install-esp-emu.sh
scripts/smoke.sh <device>/evo-NN-<function>
```

Then add a row to the status table in the device's README: the evo, what it does, its status (emulator-only, tested on robot, on the robot now, retired) and the shared code it uses. If it uses a component, add the device to that component's "Used by" cell in the main README.
