# Unit ToF4M ×2

Two laser distance sensors (VL53L1X). They are add-ons, not part of either robot.

- Docs: https://docs.m5stack.com/en/unit/Unit_ToF4M
- Store: https://shop.m5stack.com/products/time-of-flight-distance-unit-vl53l1x

## Specs

From the official M5Stack docs.

| Part | Value |
| --- | --- |
| Sensor | VL53L1X |
| Range | 4 to 400 cm, millimeter resolution |
| Field of view | 15 to 27°, adjustable |
| Bus | I2C at 0x29, Grove Port A |

## On StackChan

One unit works on StackChan (2026-11-12). The code is in [`components/tr_board/tr_tof.c`](../../components/tr_board/tr_tof.c).

Plug it into **Port A**, the red connector on the left side of the screen, under the USB-C port. The two connectors on top of the body are Port B and Port C.

| Port | SDA | SCL |
| --- | --- | --- |
| A | G2 | G1 |
| B | G9 | G8 |
| C | G17 | G18 |

- The Grove ports get their 5 V from the same line as the side LEDs. The firmware used to turn that line on only while an LED was lit, so the unit had no power. `tr_port_power(true)` now keeps it on. The `15-follow` example calls it at start and turns it off while the robot sleeps.
- A unit with no power holds the I2C lines low. `GET /i2c` scans the three ports and says so when it sees this.
- `tr_tof_read()` gives the last distance in mm. It uses the sensor's defaults: long distance mode, one measure every 100 ms. The setup follows ST's VL53L1X Ultra Lite Driver.
- The distance shows up as a `distance` line in `GET /sensors`, in the Room card of the robot's page, and on the Room page of the status screen.
- After a sleep the sensor has lost its setup. The driver sets it up again, at most 5 seconds after the robot wakes.

Not tested yet: how exact the distance is, and the sleep and wake cycle. Nothing in `15-follow` uses the distance yet. It is only shown.

## Bench tests

A plan to measure the sensor on its own, for the stand-in robot's model: [bench-tests.md](bench-tests.md). Not run yet.

## Notes

- Both units have the same I2C address (0x29), so both on one bus do not work as they are. Two options to test: set a new address on one at start-up, or use an I2C hub.
- Uses: obstacle avoidance and finding people.
