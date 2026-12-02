# BALA2 Fire

Notes on our BALA2 Fire self-balancing robot. The M5Stack Fire on top is the main controller ([notes](fire.md)). The firmware is in the [evos](../README.md), and the emulator scripts are in [`emulator/`](../emulator/README.md).

## Our unit

Read from the board with `esptool` on 2026-10-30.

| Item | Value |
| --- | --- |
| Chip | ESP32-D0WDQ6-V3, revision v3.1, dual core, 240 MHz |
| Crystal | 40 MHz |
| Flash | 16 MB (manufacturer `0x46`, device `0x4018`), 3.3 V |
| USB to serial | WCH CH9102 (USB `1a86:55d4`) |
| Serial port on macOS | `/dev/cu.usbserial-<serial number>` |

The ESP32 has no chip ID, so the MAC is the unit's ID. The port name comes from the CH9102 serial number, so it stays the same on one Mac.

## Connect it to the Mac

1. Plug a USB-C **data** cable into the Fire. Some cables only charge.
2. Turn it on with one click on the red button (left side). While it is off, the Mac sees nothing.
3. Check that macOS sees it:

   ```bash
   ls /dev/cu.usbserial-*
   ```

macOS has a built-in driver for the CH9102, so you install nothing. It also works through a USB hub or dock.

## Tools

We build firmware with ESP-IDF in Docker (`espressif/idf:v6.1`, pinned in `emulator/versions.env`). On macOS, Docker cannot open USB serial ports, so flashing and reading the board runs on the Mac with `esptool`:

```bash
uv tool install esptool    # esptool 5.6.0 on 2026-10-30
esptool version
```

Check the board:

```bash
P=/dev/cu.usbserial-XXXX    # yours, from ls /dev/cu.usbserial-*
esptool --port $P chip-id     # chip, revision, MAC
esptool --port $P flash-id    # flash size and maker
```

### Baud rate

Through the dock, 921600 and 460800 baud failed with serial noise ("Invalid head of packet"). 230400 works. Use `--baud 230400` for long reads and writes, or plug the robot straight into the Mac and try a higher speed.

## Factory firmware backup

Before we flash anything, we keep a copy of the full 16 MB flash as it came from the factory. It goes to `.work/backup/`, which is not in git (it is a vendor binary, and it holds the unit's calibration and settings).

```bash
mkdir -p .work/backup
esptool --port $P --baud 230400 read-flash 0 ALL .work/backup/factory-<mac>.bin
```

It takes about 12 minutes at 230400 baud. Our copy was made on 2026-10-30:

- File: `factory-<mac>.bin`, 16,777,216 bytes
- SHA-256: `8054693cc08122a195f217a8b7699620740d984bf824521f2ea4d0858db3b856`

To put the factory firmware back (app, settings and IMU calibration):

```bash
esptool --port $P --baud 230400 write-flash 0 .work/backup/factory-<mac>.bin
```

Keep a second copy of the file outside the repo folder.

### What the factory firmware is

Partition table at `0x8000`:

| Name | Type | Offset | Size |
| --- | --- | --- | --- |
| nvs | data | `0x9000` | 20 KB |
| otadata | data | `0xe000` | 8 KB |
| app0 | app (ota_0) | `0x10000` | 1280 KB |
| app1 | app (ota_1) | `0x150000` | 1280 KB |
| spiffs | data | `0x290000` | 1472 KB |

The app is M5Stack's Arduino balancing app. It has the same text as the [M5Bala2](https://github.com/m5stack/M5Bala2) example ("Please keep BALA2 still for 2 seconds", the `Bala2Cal` calibration key). It does not have the "Charge mode" that M5Stack added to the example in 2022. It is also not the same file as the `bala2.bin` in that repo: the bytes differ.

Flashing one of our images at `0x0` erases the `nvs` partition, and with it the IMU calibration. Restore the backup to get it back.

## IMU calibration

The IMU is an MPU6886 (I2C `0x68`). M5Stack's app calibrates it only when you start it with button B held down. It averages 2000 gyro readings, saves the offsets in NVS, and also saves a balance angle. Our unit had these values from the factory (raw units at ±2000 deg/s, 16.4 per deg/s):

| Key | Value |
| --- | --- |
| `gryo_x` (sic) | -167 |
| `gryo_y` | 0 |
| `gryo_z` | 74 |
| `angle` | -1.5 degrees (the app's default, so it was never tuned) |

The evo [`evo-03-imu-calibration`](../evo-03-imu-calibration) measures the offsets again at every boot and saves nothing. First run, 2026-10-30, robot in its rest position, IMU at 39.9 °C:

| Axis | Offset (raw) | Noise (raw) |
| --- | --- | --- |
| x | -151.9 | 12.3 |
| y | 12.5 | 12.2 |
| z | 67.8 | 12.0 |

At rest the robot lies down, about 7 degrees short of flat, and the tilt reads 82.6 degrees. 0 degrees is upright, as in M5Stack's app. Lying on the other side gives about -83 degrees.

We checked the filter by turning the robot by hand around the wheel axle. The gyro and the accelerometer agreed on the direction (63 of 66 moving samples), and the tilt did not drift. Details are in the example's README.

## Motors and encoders

The base's STM32 (I2C `0x3A`) takes both motor speeds in register `0x00` and gives both encoder counts in register `0x10`. The evo [`evo-04-wheels`](../evo-04-wheels) drives each wheel with a button. What we found on our unit, on 2026-10-30:

- Motor 1 is the left wheel, motor 2 the right wheel.
- A positive speed turns the left wheel forward (toward the screen side), and its encoder counts down. The right encoder also counts down with a positive speed. We did not look at that wheel to confirm its direction.
- At speed 400 (out of 1023), with no load, a wheel turns about 1300 counts per second: about 3 turns per second.

### Wheel size and speed

Measured by hand: wheel diameter 45 mm, tire width 17 mm, 77 mm between the wheel centers. One wheel turn is 141.4 mm, so one encoder count is 0.34 mm.

The evo [`evo-05-speed-sweep`](../evo-05-speed-sweep) measured the real speed for each value, with no load:

- A still wheel starts at 90 to 100. Once turning, it keeps going down to 50 to 60.
- From 100 up the curve is a straight line: rpm ≈ 0.50 × speed − 15.
- Top speed at 1023: 490 to 498 rpm, 1.15 to 1.17 m/s. M5Stack's spec says 530 rpm.
- Below about 800, the left wheel is 3 to 5% faster than the right one for the same value.
- Spinning in place, the robot turns 1 degree for every 2 encoder counts on each wheel.

The example's README has the full table and the turning formulas.

## Balancing

The evo [`evo-06-balance`](../evo-06-balance) keeps the robot upright. Its README has the full story of the nine tests. In short, on 2026-10-30:

- M5Stack's own law does not work well on our unit. The motors follow a speed command, so a robot that leans just rolls on at a fixed speed.
- A PID on the tilt, plus a position loop and a smooth dead band jump, keeps it up. With `kd` 0.07 (test 9) it stood for 35, 45 and 54 seconds while we pushed it, and moved less than 15 cm. Left alone, it stood fully still (tilt ±0.03 degrees).
- A little shaking is left when it corrects, about 2 changes of direction per second.

With the wheels held, the robot falls like an inverted pendulum. Three fall tests on 2026-10-31 (two forward, one back) gave λ = 10.4 1/s, so a pendulum length of L = g/λ² = 91 mm, measured from the floor. A tilt doubles every 67 ms. The motors need about 100 ms to follow a command, so the control has very little time to spare.

On 2026-10-31 we looked at the shake with 200 Hz recordings (tests 13 to 18 in the example's README):

- The factory law could not stand on our unit. It leaned forward and rolled away until our 0.3 m stop ended it, twice.
- The 6 to 8 Hz shake comes from the control loop, not from gear play: its frequency moves with the gains.
- Less filtering on the gyro rate (`rf` 0.45) and a softer dead band jump (`ramp` 0.3) shook less and stopped sooner after a push. They are now the start values. No small gain change removes the shake.

On 2026-11-12 we tried parquet (test 33). All the tests before were on a smooth carpet. On parquet the robot shakes more, at 8 Hz, and a lower `kp` cuts that. On the carpet a lower `kp` only adds sway. So the two floors want different values.

On 2026-11-13 we tried four new parts of the law, on a hard floor and on the carpet (tests 34 and 35):

- **Looking ahead made it worse.** A tilt prediction of 20 ms and a model of the motor lag both add gain at 6 to 10 Hz, where the loop already shakes. The shake went from 20 deg/s up to 45 with the prediction and up to 65 with the motor model. Both stay in the code, turned off. So cutting the loop's delay this way does not work.
- **`kp` now follows the floor.** A shake meter reads the part of the tilt rate between 5 and 10 Hz. With `kp` 3.0 it reads 8 to 9 deg/s on the carpet and 13 to 16 on the hard floor. Over 11, `kp` goes down slowly. It stays at 3.0 on the carpet and goes to about 2.5 on the hard floor.
- **A push does not lower `kp`.** At first it did: pushes took `kp` down to its least value for 30 s. Now `kp` holds while the robot moves faster than 0.15 m/s, and for 2 s after.
- **Two steps for the dead band.** A still wheel gets at least PWM 90 and a turning one at least 55. A small gain, and only with both.
- **A stronger position loop** (`kvel` 16, was 8) halves the travel on both floors.

With the new start values, in takes of 20 s:

| | Hard floor, before | Hard floor, now | Carpet, before | Carpet, now |
| --- | --- | --- | --- | --- |
| Shake (deg/s) | 19 to 22 | 16 to 17 | 14 to 16 | 14 to 16 |
| Share of it at 5 to 10 Hz | 68 to 73% | 41% | 32 to 35% | 21 to 24% |
| Travel (cm) | 10 to 12 | 5 to 6 | 2.4 to 3.5 | 1.7 |

Pushed by hand on the hard floor, the robot stood at 0.31 and 0.32 m/s and moved 15 cm. It fell twice, at 0.41 and 0.45 m/s. The firmware stops the motors over 0.4 m/s, but we did not read the stop reason. The 6 to 9 Hz shake is still there, only smaller. The full story is in the example's README.

At boot it joins the strongest of the home networks set at build time (`WIFI_ENV`). If none is in range, it runs its own network (`BALA2-` and the end of the MAC). Either way it is `bala2.local`. Over Wi-Fi you can watch the telemetry, change the gains while it runs, and send new firmware (OTA, with the key on its screen as the token). The first flash over USB also writes a new partition table with two 3 MB app slots.

## Battery

The battery (1200 mAh) is in the BALA2 base. It charges from the Fire's USB-C port: we saw it charge while the robot was on. We have not checked if it also charges while the robot is off. The robot restarts each time the charging cable comes out (not when it goes in): the supply drops for a moment while the power chip starts its boost from the battery. It is the same with a computer and with a wall charger, and firmware cannot fix it (test 32 in the 06-balance README, 2026-11-12). The Fire's IP5306 power chip (I2C `0x75`) reports if it is charging, if it is full, and the level in 25% steps. It does not give the voltage.

The evo [`evo-02-battery`](../evo-02-battery) prints this once every 2 seconds. On our unit, on 2026-10-30, with USB connected:

```
I (291) battery: IP5306 found at 0x75
battery:  50%  charging
```
