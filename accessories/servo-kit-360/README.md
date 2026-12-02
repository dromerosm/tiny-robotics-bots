# Servo Kit 360°

Two SG90 continuous rotation servos with wheels and LEGO-compatible parts. They are add-ons, not part of either robot.

- Docs: https://docs.m5stack.com/en/accessory/servo_kit_360
- Store: https://shop.m5stack.com/products/servo-kit-360

## Specs

From the official M5Stack docs.

| Part | Value |
| --- | --- |
| Servo | SG90 360°, 9 g, two in the kit |
| Voltage | 4.8 to 6.0 V |
| Torque | 1.6 kg·cm at 4.8 V, 1.8 kg·cm at 6.0 V |
| Current | 60 mA with no load, 750 mA stalled |
| Signal | 50 Hz PWM, pulse from 0.5 to 2.5 ms |
| In the box | 2 servos, 2 wheels of 24 mm, 2 Grove-to-servo adapters, mounting parts |
| Size / weight | 40.0 × 12.0 × 36.0 mm / 41.8 g |

## Control

| Pulse | Effect |
| --- | --- |
| 500 µs | Full speed clockwise |
| 1500 µs | Stop |
| 2500 µs | Full speed counterclockwise |

Between those values the speed changes with the pulse: slower near 1500 µs.

## Notes

- **It is a speed servo.** It cannot report or hold an angle. Good for wheels or a spinning part, weak for pointing a sensor.
- **Send 1500 µs first.** A servo that starts at 500 µs runs at full speed.
- **Each servo stops at a slightly different pulse.** Find it once per servo, around 1500 µs, and save it.
- **Power:** two stalled servos can pull 1.5 A. That is too much for a small 5 V supply.
- **From our firmware:** an ESP32 pin with the LEDC peripheral at 50 Hz, or one of the 8 servo channels of the BALA2 base.
- **Grove adapter:** the docs do not say which Grove pin carries the signal. Check with a multimeter before plugging a servo into a robot.
