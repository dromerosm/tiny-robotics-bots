# BALA2 Fire 06: balance

Keep BALA2 upright and move as little as possible. It starts from M5Stack's balancing app, and changes what our measurements and nine tests on the robot showed. It talks over Wi-Fi: you can watch it, change the gains while it runs, and send new firmware without a cable.

| | |
| --- | --- |
| **Robot** | BALA2 Fire (M5Stack Fire, ESP32) |
| **Level** | Advanced |
| **Emulator** | Yes, with a rough simulated robot, in the [browser](https://robotics.diegoromero.es/emulator/) (pick **ESP32**) or with Espressif QEMU. It checks the start and the safety stops, not the gains. No Wi-Fi there, but a build for QEMU has a network over Ethernet (see [The explorer against the firmware in QEMU](#the-explorer-against-the-firmware-in-qemu)). |
| **Hardware used** | MPU6886 IMU, BALA2 base (motors, encoders), IP5306 power chip, buttons, screen, Wi-Fi. Optional: a Unit ToF4M distance sensor on port A |

> **Safety:** the robot can move fast. Test it on the floor with at least 1 m free in front and behind, away from table edges. It is built to fall over rather than drive away (see [Safety](#safety)).

## What you learn

- Why a balancing law must fit the motors: a speed command is not a force command
- A PID on the tilt, plus an outer position loop
- How to make a motor dead band smooth, so the robot does not shake around zero
- Safety for a robot that moves: limits, a start check, stop rules, a watchdog, and a link check
- Wi-Fi with ESP-IDF: join the strongest home network or make its own, mDNS (`bala2.local`), a UDP link, a page to control the robot from a phone, and over-the-air updates (OTA) with a token

## Build

```bash
WIFI_ENV=../../../m5stack/wifi.env scripts/build.sh bala2-fire/evo-06-balance
```

`WIFI_ENV` is optional. It points to a file outside the repo with up to two home networks:

```
SSID_01=first-network
PWD_SSID_01=its-password
SSID_02=second-network
PWD_SSID_02=its-password
```

`scripts/build.sh` passes these lines to the build, and the [bala2_link](../../components/bala2_link) component reads them. The passwords end up in `sdkconfig`, `build/` and `out/`, which git ignores. ESP-IDF reads them only when `sdkconfig` is made, so delete `sdkconfig` after you change the file. Without `WIFI_ENV` (as in CI), the robot always makes its own network.

Output: `out/bala2-fire-evo-06-balance-esp32.bin` (merged image for the first flash and the emulator) and `bala2-fire/evo-06-balance/build/balance.bin` (app image for updates over Wi-Fi).

## Run it

**First time, over USB.** This also writes the new partition table, with two 3 MB app slots for updates:

```bash
esptool --chip esp32 write-flash 0x0 out/bala2-fire-evo-06-balance-esp32.bin
```

Keep the robot lying still while it starts: it measures the gyro offset.

**Wi-Fi.** At boot the robot scans for the networks from `WIFI_ENV` and joins the one with the strongest signal. If none is in range, or it can't join in 10 s, it makes its own network, `BALA2-xxxx`, at 192.168.4.1. Either way it is `bala2.local` (mDNS), and the screen shows the network and its address.

The robot also has a **key**: 12 random characters, made on the first boot and saved in the robot. It is shown on the screen and the serial port, and it is not in the code. It is the password of the robot's own network, and the robot takes commands only with it.

The robot has a second secret, the **update token**: 16 random characters, also made on the first boot. The robot prints it only on the USB serial port (`update token: ...`), never on the screen. So someone who can see the robot can drive it, but cannot change its firmware.

Be on the same network as the robot. Put the key from the screen in `BALA2_KEY`, not on the command line, then:

```bash
read -s BALA2_KEY && export BALA2_KEY
```

```bash
python3 bala2-fire/evo-06-balance/tools/bala2_link.py --log run.csv
```

The tool sends `key <key>` first. The robot then listens only to this computer, until another one sends the key. Without the key the robot answers `need key`. After a wrong key it waits 1 s before it takes another try. The other tools (`explorer.py`, `qemu_world.py`) read `BALA2_KEY` too.

The tool finds the robot as `bala2.local`, or at 192.168.4.1 (`--host` picks another address). It shows the telemetry (`t_ms,state,tilt,rate,speed,position,u,setpoint`, about 40 to 50 times a second) and sends what you type as commands. It also sends a heartbeat. If the robot hears nothing for 1 second, it stops the servo and keeps balancing in place. So closing the tool does not make the robot fall. To stop it, type `stop` or press button B.

Wi-Fi, the updates and the web server are not in this example. They are in the shared component [bala2_link](../../components/bala2_link), so every BALA2 firmware can have them. The numbers you can change, and the 200 Hz samples, come from a second one, [bala2_mon](../../components/bala2_mon). A new firmware is on trial after an update: if it fails three starts, the robot goes back to the one before (see the component's README).

**From a phone.** Open `http://bala2.local/` (or the address on the robot's screen) in the phone's browser, on the same network. The page shows the state, the tilt, the speed and the battery, and it has:

- a big **STOP** button (it also stops the servo),
- a **Drive** tab with nine buttons: forward, back, turn left and right, the four arcs between them, and `hold` in the middle. The robot drives while you hold a button and holds its place when you let go. Two sliders set the speed (up to `dv`) and the turn rate (15 to 90 degrees per second). The page sends the order 5 times a second, so the robot stops by itself if the page closes or the phone sleeps (see [Driving](#driving)). All the rest is in the **Robot** tab,
- a slider for the servo, from -100% to +100%, and a button to stop it,
- a box for every number you can change (the Tuning card), filled from the list the robot sends. The **i** next to a name tells what the number does. **Save** keeps the numbers in the robot's flash, so it starts with them, and **Defaults** brings back the firmware's (see `save` below),
- a slider for the screen's backlight. It starts at 5%, which can still be read indoors and saves battery. `bl 50` sets it over UDP. `save` keeps it, like the other numbers.

Under the controls it shows what the robot reads, twice a second:

- **Balance:** the balance point, tilt rate, asked tilt, the balance point saved in flash, motor command, position, heading and turn rate.
- **Motion sensor (MPU6886):** acceleration and rotation on the three axes, raw, and the chip's temperature.
- **Wheels:** both encoder counts, and how many sensor reads failed since the start.
- **Buttons:** A, B and C light up while you press them.
- **Link and system:** network, address, signal, firmware build, the slot it runs from, time on, why it last restarted, and free memory.

The last card lists what the robot has and this firmware does not use: the magnetometer, the microphone, the speaker, the microSD card, Bluetooth and the servo headers S1 to S3.

The page is one file, `main/app.html`, built into the firmware. It asks the robot for its state twice a second (`GET /state`, JSON) and sends the same commands as the tool (`POST /cmd`). Unlike the tool, it has no heartbeat: if you close the page, the robot and the servo go on as they were. So stop them first. `GET /info` says which firmware is running. The page has a **Key** box: type the key from the screen once, and the browser keeps it. Every command sends it (`X-Key`). With a wrong key the robot answers 403, and the page says so. The page's icon is the same file as on StackChan's page (`components/tr_ota/favicon.svg`).

**Updates over Wi-Fi.** With the robot lying down (it refuses while it balances), put the update token in `BALA2_TOKEN`, not on the command line. Read it once over USB (`idf.py monitor`, or any serial monitor at 115200), and keep it somewhere safe:

```bash
read -s BALA2_TOKEN && export BALA2_TOKEN
python3 bala2-fire/evo-06-balance/tools/bala2_link.py --ota bala2-fire/evo-06-balance/build/balance.bin
```

Without the right token the robot answers 401, and it does not stop the motors. After the update it restarts. On its own network, the network goes away for a few seconds, and your computer may join another known network meanwhile.

**Balance.**

1. Lay the robot down. Then stand it up on its wheels and hold it where it does not pull to either side. Keep it still for 1 second (within 1.5 degrees, and less than 15 degrees from upright).
2. The screen turns green: `balancing`. Let go gently, within 1 or 2 seconds.
3. To stop: button B, or type `stop`. Lay it down before the next try.

## How it works

### The control law

The tilt comes from a complementary filter (gyro plus accelerometer, as in [03](../evo-03-imu-calibration)), with the gyro offset measured at every boot. 0 degrees is upright, and positive is leaning forward.

The base's motors behave as a **speed** command: the wheels reach the speed we ask for almost at once ([05](../evo-05-speed-sweep)). So the law gives a wheel speed in m/s:

```
goal    += v_drive * dt                                 m, where it should be
setpoint = -(kpos * (position - goal) + kvel * (speed - v_drive)) + trim   degrees, at most 5
trim    += kt * position * dt                           slow, at most 5
e        = tilt - setpoint                              rad
v_cmd    = kp*(e + tp*rate) + ki*SUM(e*dt) + kd*rate      kp goes down while it shakes (as)
v_cmd   += mk * (v_cmd - v_model)                       v_model follows v_cmd with a lag of mt
turn     = -kh * (heading - heading_goal) + w_drive * 0.077 / 2   m/s, at most 0.1
PWM      = (v_cmd -+ turn) / 0.00118 + off * min(1, |v| / ramp)   left, right
PWM      = at least ks for a still wheel, kr for a turning one
```

- **PID on the tilt.** P and D catch the fall. I keeps the wheels speeding up while the robot still leans, until they get under it.
- **Position loop (`kpos`, `kvel`, `kt`).** When the robot is ahead of where it started, or rolls forward, it is asked to lean back a little, so it comes back. The slow `kt` part removes what is left, so it returns to its start point.
- **Heading hold (`kh`).** The heading mixes the gyro Z axis (good over short times, does not care if a wheel slips) with the difference between the two encoders (does not drift). The left motor is a little faster, and pushes turn the robot too, so the right wheel gets a little more or less speed to keep the start heading. On our unit, gyro Z has the opposite sign to the encoders (test 10).
- **Motor line.** 0.00118 m/s per PWM unit is the slope we measured. `off` (31) jumps the motors' dead band. It grows from 0 over `ramp` m/s, so the gain near 0 stays low.
- **Balance point.** It is not 0, and it moves a lot with the load: -1.5 degrees for the bare robot, +8 to +9.4 with the servo on the back, and -3.5 to +0.7 with it on top (test 24). So the robot takes it from your hand: the mean tilt of the second you hold it still before the start becomes the balance point. A person feels where the robot stops pulling, and in test 27 that was within 0.3 degrees of the true point. The position loop takes care of the rest. No saved value and no buttons are needed after the load changes. `bp` (also in the Tuning card of the phone page) still moves it while it runs. Button A does nothing now. The page has no − and + for it any more: the robot finds the point by itself. The robot also learns the point while it balances (the mean tilt of each calm 10 s block, from the third block on) and saves the last one to flash when the run ends. That value is the start value after a restart and shows on the phone page, but the hand's angle replaces it at each start.
- **Tilt filter (`gw`).** The gyro's share of the tilt, per tick. The accelerometer also feels the wheels speed up, and a low `gw` lets that into the tilt. 0.995 shook less than 0.98 in tests 20 and 21, but not in test 22.
- **Wheel position loop (`kw`).** Off by default. It adds up the command into the place where the wheels should be, and pushes harder while they are behind. It cuts the slow sway but adds to the fast shake (tests 20 and 21).
- The rate for the D term goes through a low-pass filter (`rf`, 0.45, about 19 Hz).
- **Tilt prediction (`tp`).** Off. The P term uses the tilt the robot will have `tp` seconds later: the tilt plus the rate times `tp`. The rate here is not filtered. In the math it is the same as more D (`kp` × `tp`) on the raw rate. It made the shake worse (test 34).
- **Motor model (`mt`, `mk`).** Off. `v_model` is the speed the wheels should have now, if they follow the command with a lag of `mt` (80 ms, from test 11). With `mk` above 0 the law asks for more while the model is behind the command: the lag acts as `mt` / (1 + `mk`). It made the shake worse at every value (test 34). `v_model` is still worked out, to compare it with the real speed `v`.
- **Dead band with two steps (`ks`, `kr`, `kst`).** A still wheel starts at PWM 90 to 100, and a turning wheel keeps going down to 50 to 60 ([05](../evo-05-speed-sweep)). `ks` (90) is the least PWM for a wheel that stands still, and `kr` (55) for one that turns. A wheel stands still when the encoders gave no count for `kst` seconds (0.04). So a wheel that only changes direction gets no kick, but one that sticks in the dead band does. `ks` alone changed nothing. The two together shook a little less (test 34).
- **`kp` by the floor (`as`, `amin`).** A shake meter runs all the time: the part of the rate between about 5 and 10 Hz, as a mean over about 1 s, in deg/s. While it reads more than `as` (11), `kp` goes down slowly, to `kp` × `amin` at most. Under `as` it comes back. With `kp` 3.0 the meter reads 8 to 9 on the carpet and 13 to 16 on the hard floor. So `kp` stays at 3.0 on the carpet and goes down to about 2.5 on the hard floor (test 34). A push shakes the robot too. So `kp` does not change while the robot moves faster than `av` (0.15 m/s), nor in the 2 s after that. `as` 0 turns it off.

The telemetry and the 200 Hz samples show `v_model`, `shake` (the meter) and `kp_eff` (the `kp` in use).

Start values, all can be changed while it runs:

| Name | Value | Unit | What it does |
| --- | --- | --- | --- |
| `kp` | 3.0 | m/s per rad | P on the tilt (about 45 PWM per degree). It was 3.5 until test 33 |
| `ki` | 10 | m/s per rad·s | I on the tilt |
| `kd` | 0.07 | m/s per rad/s | D on the tilt |
| `rf` | 0.45 | share per tick | low-pass filter on the rate for D (0.32 is about 12 Hz, 0.45 about 19 Hz) |
| `tp` | 0 | s | tilt prediction for the P term (0 = off, at most 0.05). Off: it shook more |
| `mt` | 0.08 | s | motor lag in the motor model |
| `mk` | 0 | | ask for more while the model is behind the command (0 = off, at most 3). Off: it shook more |
| `ks` | 90 | PWM | least PWM for a wheel that stands still (0 = off) |
| `kr` | 55 | PWM | least PWM for a wheel that turns (0 = off) |
| `kst` | 0.04 | s | no encoder count for this long: the wheel stands still |
| `as` | 11 | deg/s | `kp` goes down while the shake meter reads more (0 = off) |
| `amin` | 0.6 | share | the least share of `kp` that `as` may leave |
| `av` | 0.15 | m/s | `as` does not change `kp` while the robot moves faster than this, nor for 2 s after |
| `kpos` | 18 | degrees per m | position loop |
| `kvel` | 16 | degrees per m/s | position loop, speed part. It was 8 until test 34 |
| `kt` | -0.05 | rad per m·s | slow return to the start point (with `kpos` and `kvel`; alone it fought the PID, test 6) |
| `kh` | 0.1 | m/s per rad | heading hold |
| `off` | 31 | PWM | dead band jump |
| `ramp` | 0.3 | m/s | how smoothly the jump comes in |
| `vmax` | 0.5 | m/s | speed limit (at most 0.55) |
| `max` | 500 | PWM | PWM limit (at most 600) |
| `gw` | 0.995 | share per tick | gyro share in the tilt filter (0.98 follows the accelerometer in about 0.25 s, 0.995 in about 1 s) |
| `kw` | 0 | 1/s | wheel position loop (0 = off): up to 0.1 m/s more when the wheels are behind the command |
| `dv` | 0.15 | m/s | the most a `drive` order may ask for (at most 0.25) |
| `dacc` | 0.2 | m/s² | how fast the driving speed changes |
| `dff` | 1 | share | how much of the driving speed goes straight to the wheels (0 = the robot only leans to move, test 36) |
| `ts` | 0.20 | m | distance sensor: no forward driving closer than this (0 = the sensor does not brake) |
| `tw` | 0.50 | m | distance sensor: full forward speed from this distance on |
| `tz` | 4 | detectors | distance sensor: side of the square it looks through (4 to 16) |
| `tcol` | 14 | column | distance sensor: where the square is, up and down on our robot (8 is the middle) |
| `trow` | 7 | row | distance sensor: where the square is, left and right on our robot (7 is the middle) |
| `kc` | 15 | degrees | kick: when the body is this close to upright, the catch starts (or the motors stop) |
| `kf` | 1 | share | kick: the catch's I term starts at this share of the wheel speed |
| `au` | 0 | s | get up alone: after the robot lies still this long, it gets up by itself (0 = never). Button C turns it on (3) and off. `save` does not keep it |
| `lp` | 300 | PWM | lie: how hard the push that tips the robot is |
| `lc` | 15 | degrees | lie: the push ends when the robot leans this far |
| `lb` | 0 | PWM per deg/s | lie: while it falls, the wheels follow the fall to slow it (0 = free fall) |

Commands: the name and a value (`kd 0.07`), `?` to print them all, `stop`. And twelve more:

- `save`: write the numbers of now to the robot's flash (NVS). The robot loads them at each start, so a good set needs no new firmware. They also stay after an update over Wi-Fi. `bp` and `servo` are left out: the balance point has its own place in flash, and a servo must not start by itself. The answer is `save: 26 values in flash`.
- `defaults`: delete the saved numbers and go back to the firmware's. Use it when a saved set makes the robot fall. Both commands only work while the robot does not balance, because a flash write stops both cores for a few ms. Tested on the robot on 2026-11-13, lying down: `kd 0.08` and `bl 10` were saved and came back after two updates over Wi-Fi, a servo order was not saved, and `defaults` brought back 0.07 and 5. Not tested: that the robot says no while it balances.
- `drive 0.1 30 2`: drive (see [Driving](#driving)).
- `bp 9.4`: set the balance point in degrees (from -25 to 25). The telemetry shows it as the setpoint while the robot waits.
- `servo 1700`: turn the servo on the base's S4 header (see [The servo](#the-servo)). It is not a test, and it stays until you change it.
- `rec 3`: send 3 s (at most 60) of every control tick, at 200 Hz, as `rec,...` lines (`tilt`, `rate`, `acc_tilt`, `x`, `v`, `u`, `v_model`, `shake`, `kp_eff`, `roll`, `pitch`). `roll` (to the side) and `pitch` (the tilt) come from a 3-axis estimate: all three gyros turn a gravity vector, and the accelerometer pulls it back only while it reads about 1 g. So they stay right while the robot is thrown around, and `pitch` goes all the way round: upside down is 180. The `tilt` of the balance uses one gyro. After a hard push from a stuck pose it read 168 degrees, for a true 18. They come as the robot takes them, about 20 ms later, and `rec_end lost 0` closes them. The normal telemetry runs at 50 Hz, and its UDP packets arrive in bursts.
- `up`: get up by itself from lying down, even from a stuck pose (see [Stand up and lie down](#stand-up-and-lie-down)). It records 6 s.
- `kick 700 200 1`: stand up with no hands (see [Stand up and lie down](#stand-up-and-lie-down)). Without the last `1` it only kicks and does not balance.
- `lie`: lie down on the front, on the distance sensor. `lie -1` lies down on the back.
- `rock -1023 150 4`: both wheels forward and back, to swing the robot out of a stuck pose (see [Stand up and lie down](#stand-up-and-lie-down)). PWM, half a swing in ms, and the number of swings (at most 8). A negative PWM starts backward.
- `wheels 0 600 150`: a test. Each wheel gets its own PWM (left, then right, + is forward) for some ms. It works only lying down, with the same limits as `kick`, and records 2 s. It is there to learn how one wheel can bring the robot out of a pose where it cannot stand up.
- `fall`: the next start is a fall test, not a balance. Hold the robot upright and still, and let go. The wheels hold their place, and it records 4 s at 200 Hz while the robot falls over. From how fast the tilt grows we get the robot's pendulum length (see [A physical model](#a-physical-model)).

The gains came from a search on a simulated robot. We kept the sets that worked for many guesses of the center of mass height (5 to 16 cm), motor lag (30 to 150 ms) and extra delay (0 to 40 ms). Then we tuned them on the robot.

### Driving

`drive <speed> <turn> [seconds]` moves the robot while it balances. It comes over UDP or `POST /cmd`, like every command.

| Order | What the robot does |
| --- | --- |
| `drive 0.1 0` | forward at 0.1 m/s |
| `drive -0.1 0` | back at 0.1 m/s |
| `drive 0 45` | turns left in place at 45 degrees per second (a negative value turns right) |
| `drive 0.1 30 2` | forward and left, for 2 seconds |
| `drive 0 0` | ends the order: the robot holds the place where it is |

- The speed is in m/s, at most `dv`. The turn is in degrees per second, at most 90.
- **An order ends by itself.** Without a time it lasts 0.5 s. With one, at most 5 s. A server that drives the robot sends the order again a few times a second. If the server or the link dies, the robot stops in 0.5 s and holds its place.
- `stop` is still the emergency stop: it cuts the motors and the robot falls over. To stop driving, send `drive 0 0`.
- The robot does not drive in the first 2 seconds after the start.
- `GET /state` has `"drive":[speed, turn]`: what the robot follows right now. It also has `"goal":[place, heading]`: the place (m from the start) and the heading (degrees) the robot holds. Compare them with `pos` and `heading` to see how far off it is.
- With a distance sensor, a forward order slows down and stops before a wall (see [The distance sensor](#the-distance-sensor)).

How it works: an order does not touch the motors. It moves the place and the heading that the robot holds. The position loop and the heading hold do the rest, so every balance and stop rule still works. The speed changes slowly (`dacc`), because the robot must lean before it can speed up. For a turn, the wheels also get the speed difference of that turn directly, because `kh` alone is too soft to follow it. While it drives, the slow trim and the learning of the balance point wait.

M5Stack's own code does it another way. The Arduino app that comes on the robot cannot drive: both wheels always get the same value. The UiFlow2 driver drives by leaning: its example moves the angle target one degree every 0.1 s, up to 20 degrees, and turns by adding a fixed value to one motor and taking it from the other (`set_turn_speed`). It has no speed limit, no heading hold, and an order does not end by itself. With our law a lean would not work: the position loop would pull the robot back.

The driving speed also goes straight to the wheels (`dff`). Without it the robot leaned as asked and still moved at a third of the speed, because the command stayed in the motors' dead band (test 36).

Tested on the robot on 2026-11-13 (test 36): forward and back at 0.10 and 0.15 m/s, turns of 90 degrees in place, and an arc. In the emulator the simulated robot drives forward too (see [Expected output](#expected-output)), but that model is too rough to set any value.

### Safety

The robot should rather fall over than drive away.

- Speed limit 0.5 m/s and PWM limit 500. Over Wi-Fi they can go up to 0.55 m/s and 600, never more.
- It only starts after it was lying down (more than 38 degrees), and then held upright and still for 1 second, right side up. Then the speed limit ramps up over 1 second. The other ways to start are `kick ... 1`, `up` and `au`, all from lying down (see [Stand up and lie down](#stand-up-and-lie-down)). `au` is off after each restart.
- It never starts upside down. The tilt of the balance cannot tell 18 degrees from upright from 18 degrees from upside down. On 2026-11-16 the robot lay on its head after a test, and the start saw "18 degrees, still for 1 s": it began to balance with the wheels in the air, until "too fast" stopped it. Now the start also needs the 3-axis estimate to say that up is up.
- It stops, and stays stopped, if the tilt goes past 25 degrees, if it is more than 0.3 m from where it should be (where it started, or where a `drive` order has moved that place to), if it goes faster than 0.4 m/s for 0.3 s, if the I2C bus fails three times in a row, if the loop runs late, or on button B.
- The base keeps the last speed it got ([04](../evo-04-wheels)). So the robot sends 0 at boot, and repeats 0 while it waits. A stuck loop resets the chip (task watchdog, 1 s).
- It never starts if the IMU cannot be read at boot.
- If the computer goes quiet for 1 second, or the home Wi-Fi drops, the robot keeps balancing in place and the screen says `balancing, link lost`. It used to cut the motors, and a healthy robot fell over for it. The position loop holds it where it started, and the stop rules above still work. The robot joins the network again by itself.
- Wi-Fi power saving is off, except in charge mode (see below). With it on, the robot answered pings late (up to 1.7 s) and lost one packet in three. One second without a packet stops the balance, so a slow link can stop it for no reason.
- It never starts on a nearly empty battery (IP5306 level under 25%), unless it is charging. Once, after about 4 hours of tests on battery, the robot switched off in the middle of a test.
- Updates need the token and are refused while it balances or runs a fall test. The robot does not start while an update runs. The flash is erased one sector at a time, so the control loop is never stalled for long. Erasing and writing keeps core 0 busy for the whole update, so its idle task does not run, and the task watchdog reset the robot in the middle of the update (twice; the backtrace was in `esp_ota_write`). So during an update the watchdog stops watching core 0's idle task. The control task stays watched. An upload that stalls ends after 30 s (three receive timeouts in a row).
- On the home network, any computer on that network can send UDP commands and gets the telemetry (the robot answers whoever talked last). Commands can change gains and limits, and `kick ... 1`, `up` and `au` start the robot with no hands. Use the robot's own network if you don't trust the other devices.

### Charge mode

The charger's current is shared. The Fire takes what it needs and the battery gets the rest. So the robot uses less power while it charges. When it has been lying down, waiting and charging for 10 s, it goes into charge mode and the screen says "charging, low power":

- Wi-Fi sleeps between the access point's beacons. The phone page and updates still work, a bit slower.
- The control loop runs at 10 Hz, not 200 Hz. It only has to notice when you stand the robot up.
- The screen dims to 2%. After 10 s more (20 s lying down in all) it goes off: the light and the panel. The phone page still shows the state, and `GET /state` says if the screen is on (`screen`).
- The main task runs at 5 Hz, not 50 Hz, and the log goes out once a second. So a short press of a button can be missed.
- When the screen goes off, the CPU drops from 160 to 80 MHz and sleeps while no task has work (light sleep). This needs `CONFIG_PM_ENABLE` and tickless idle. Outside charge mode the CPU stays at 160 MHz and never sleeps, as before.

Stand the robot up or send an update, and it goes back to normal at once. Pulling the cable ends it too, but then the robot restarts anyway (test 32).

The power chip's setting is not the limit. On our unit it may take up to 2.25 A from USB (register `0x24` reads `0xD6`). It lowers the charge by itself if the USB voltage falls to about 4.55 V (register `0x21`). The chip does not report the real current. `GET /state` gives its raw registers as `pwr`.

First check, 2026-11-13: the level read 50% for 8 minutes, then jumped to 75% a few seconds after charge mode began. The level comes from the battery voltage, so this shows the lower load, not a faster charge. We have not measured the charge time yet.

### The distance sensor

A Unit ToF4M (a VL53L1X laser distance sensor) on the Fire's Grove port A lets the robot stop before it hits something. Ours is fixed to the front of the base, 4 cm over the floor, and looks forward. The firmware looks for it at each start. Without one, nothing changes.

- **What it does.** A forward `drive` order gets less speed the closer the thing ahead is: all of it from `tw` (0.50 m) on, none under `ts` (0.20 m), and a straight line between. Driving back and turning stay free, because the sensor only looks forward. `ts 0` turns the brake off.
- **The stop line.** The place the robot holds is never past the line `ts` from the thing ahead. An order moves that place, and the robot runs a little behind it. So after the stop the robot may still roll slowly up to the line, and it stays there.
- **If the sensor stops answering** for half a second, the robot does not drive forward. A sensor that sees nothing it trusts means the way is free.
- **Where to see it:** `"tof"` in `GET /state` (mm, -1 for nothing in range, -2 for no sensor) and `"tof_slows"`, the last column of the telemetry, "Distance ahead" in the Drive tab of the phone page, and a bar on the right of the robot's screen. The bar is full at 1 m or more. It is red under `ts`, yellow under `tw` and green over it.
- **Port A is the robot's own I2C bus** (pins 21 and 22), with the motion sensor, the base and the power chip. So the control task reads the sensor too: it asks 50 times a second if a new distance is there, and never waits for one. The sensor measures 10 times a second, up to 4 m.

**The sensor sees the floor.** The robot leans forward when it balances (5 to 8 degrees with our load), and the sensor's view is 27 degrees wide. So the whole view reads the floor, 15 to 25 cm ahead, and the distance follows the tilt. The sensor has 16 x 16 detectors and can use a small square of them. `tz` is the side of the square, and `tcol` and `trow` are its center. One detector is about 1.7 degrees. Our unit lies on its side, so `tcol` is up and down, and a high value looks up. With `tz 4` and `tcol 14` it saw no floor in 32 s of balancing, and a box at once (test 37). `tzr` makes the zone a rectangle: with a value (4 to 16), `tz` counts the columns and `tzr` the rows, and 0 gives a square again. On our mount `tzr 16` with `tz 4` looks 27 degrees wide and still does not see the floor (test 41). It also sees much further: walls at 0.8 to 1.6 m that the small square read as nothing. The firmware still starts with the square (`tzr 0`), so set `tzr 16` and `save` to keep it. These are the start values. **For another mount, find your own:** change them while the robot balances and watch the bar.

### The explorer tool

`tools/explorer.py` drives the robot one order at a time, so an AI agent (Claude, in our case) can explore a room with it. An agent needs seconds between two orders, and a `drive` order ends in half a second. So each command of this tool does one whole thing, waits until the robot is still, prints one line of JSON and ends.

```bash
python3 bala2-fire/evo-06-balance/tools/explorer.py scan
```

| Command | What it does |
| --- | --- |
| `status` | The sensors (tilt, speed, place, heading, distance, battery, Wi-Fi), the pose and a list of warnings. `--raw` gives all of `GET /state` |
| `watch 5` | 5 s of sensor numbers without moving: least, most, mean and spread |
| `scan` | Turns once around, reads the distance sensor all the way, and lists the free sectors and the best one. `--arc 120` looks only ahead |
| `look` | A small fan ahead, with no movement: it moves the sensor's zone (`trow`) from side to side |
| `turn 90` | Turns left 90 degrees. A negative angle turns right. `--to 0` turns to a heading |
| `forward 0.4` | Goes 0.4 m ahead. A negative distance goes back, 0.15 m at most, because nothing looks that way |
| `halt` | Ends the order now. The robot keeps balancing |
| `goto 1.0 0.5` | Drives to a place (metres ahead and to the left of the start), through cells the map says are free |
| `explore --steps 3` | Scans, goes to the nearest edge of what the map knows, and does it again. `"done"` is true when no edge is left |
| `map` | Draws the map: `#` taken, `.` free, blank not seen yet, the path and the robot |
| `near` | A slow turn with the narrow zone: a map of 0.5 m around the robot in 5 cm cells, what stands in the way straight ahead, and the gaps |
| `gaps` | The gaps again, with what a person said about each one |
| `approach 2` | Goes toward gap 2 in steps of 10 cm and stops 0.3 m before it, so a person can look |
| `mark 2 real` | A person saw gap 2 (or `false`: something closes it, and the map gets it closed) |
| `pass 2` | Goes straight through gap 2, only if it is marked real and wide enough |
| `calibrate spin` | Measures the robot's model with its own sensors: degrees (`spin`), metres (`wall`), drift (`still`). `--apply` keeps the result |
| `origin` | Forgets the map. The place where the robot is becomes (0, 0) |
| `params` | Every value you can change: the tool's own, with what each one is, and the robot's |
| `set scan_rate 20` | Changes a value. If the name is one of the robot's (`set ts 0.25`), it goes to the robot |
| `cmd "save"` | Sends any command line to the robot |

- **How it moves.** The robot times each order, and an order moves the place or the heading it holds. So `turn 90` asks for 45 degrees per second for 2 s, and the heading hold does the rest. A slow link does not change how far it goes. The tool sends an order of 1.5 s again every half second. If the tool dies, the robot stops in 1.5 s at most.
- **When the way is closed.** `forward` ends early and says why in `"stopped"`: `tof` (the sensor stopped the robot before a wall), `stall` (the robot is more than `stall_lag` behind its goal and hardly moves, or more than `stall_hard` behind at any speed, so something the sensor did not see holds it; the tool then moves the goal back, before the robot's own 0.30 m stop makes it fall), `tilt` or `rssi` (the Wi-Fi got weak). The exit code is 3.
- **A scan.** Each direction is 10 degrees wide (`scan_bin`) and keeps the nearest distance it saw. A direction where the sensor sees nothing counts as `free_mm`. Samples taken while the robot leaned more than usual are dropped, because then the sensor may see the floor. A sector is free when nothing is closer than `clear_mm`, and passable when it is wide enough for `robot_w_mm` plus `margin_mm` on each side.
- **The pose.** The tool adds up what the wheels did, with the heading, to get x and y. It keeps them, the path and the points the scans saw in `~/.bala2-explorer`. The robot counts its place and heading from each start, so the map begins again when the robot starts again. If you stood it up between two commands and the tool did not see it, run `origin`.
- **The map.** A grid of cells of 10 cm (`map_cell`). The sensor does not see a line, it sees a cone, 27 degrees wide with the wide zone, and gives the nearest thing in it. So one reading says: every cell of the cone that is nearer is free, and something sits somewhere on the arc at that distance. One reading cannot say where on the arc. A turn can: the cones of the next readings pass over the arc and clear the cells where nothing is. That is why a `scan` marks taken cells, and a straight run only marks free ones. A stall puts a taken cell right in front of the robot, so the map also learns the things the sensor misses.
- **Finding a way.** `goto` looks for the shortest way through free cells, and keeps the robot's middle `robot_w_mm`/2 + `margin_mm` away from taken cells. It never drives through cells nobody has seen. It drives one stretch (`leg_max` at most), looks where it is, and plans again. If the sensor stops it, it scans and looks for another way.
- **Exploring.** An edge is a free cell the robot can get to, next to a cell nobody has seen. `explore` goes to the nearest one and scans there. It tries each edge twice at most.
- **The robot's model.** The pose is only as good as two numbers: how many real metres one reported metre is (`odo_dist`), and how many real degrees one reported degree is (`odo_head`). The robot can measure both by itself. `calibrate spin` turns more than twice on the spot and reads the distance all the way: the room is the same after one real turn, so the distances repeat, and that gives the reported degrees of one real turn. `calibrate wall` drives at a wall and back, and compares what the wheels say with what the sensor says. `calibrate still` stands and measures the drift. `GET /state` has `"head":[wheels, gyro]`, the heading from the wheels alone and from the gyro alone, so `spin` also says which of the two is closer to the truth.
- **Values for one call.** `--set name=value` changes one of the tool's values for that call only.

First run on the robot, 2026-11-13 (test 38), on the floor with a box 25 cm ahead:

- **Turns are good.** `turn 90` gave 88.7 and 89.9 degrees, and `turn -85.9` gave -86.8. No extra turn was needed.
- **The scan finds the box.** A full turn at 30 degrees per second took 122 samples. The box showed in 5 directions, 221 to 287 mm, where it was. After the robot moved 20 cm to the side, a 120 degree scan put the box 35 to 55 degrees to the right. `/state` was read about 7 times a second, not 10.
- **Most directions read "nothing".** With the small zone (`tz 4`) the sensor does not see the far walls of the room. So "nothing" means "nothing close", and we don't know yet how far that is. Do not trust `free_mm` as a real distance.
- **Long moves work, short ones do not.** `forward 0.3` moved 0.25 and 0.28 m. But `forward 0.2` moved 0.08 m, and `forward -0.1` moved 0.05 and 0.01 m. The robot holds its place loosely: before the first order it stood 0.18 m from where it started. A short order is lost in that.
- **The stall check was not sound.** The tool could not read the robot's goal, so it counted the lag from 0 at each order, and the robot may already be 0.1 m off. A free run reached a lag of 0.12 m, and the first rule (0.12 m, at any speed) ended a free run as a stall. Now it also needs the robot to be nearly still. After this test the firmware got `"goal"` in `GET /state`. The tool now takes the lag from it, asks for the distance from where the robot is (not from where its goal is), and waits until the robot is within `settle_off` of its goal. Each `forward` reports `off_goal`. Tested in the second run, below.

Second run, the same day, with the new firmware (test 39):

- **Short moves work now.** `forward -0.1` moved 0.07 m and `forward -0.15` moved 0.11 and 0.12 m. Before, the same orders moved 0.01 to 0.05 m. Free runs of 0.3 m moved 0.24 and 0.22 m.
- **The robot stops 3 to 4 cm before its goal** (`off_goal` from 0.031 to 0.039 m, every time). `settle_off` is 0.04 m, so there is little room. The lag while it drives at 0.10 m/s went up to 0.155 m.
- **A box at the edge of the view.** With the box 25 cm ahead, the firmware's own stop line kept the robot in place (`forward 0.3` moved 0.07 m), but the tool did not say why. Now it reports `tof` when the sensor slows the robot within `tof_stop_m` of the stop line. Not tested yet.
- **One run ended 0.11 m behind its goal**, with the sensor reading 26 cm in 2 samples of 15 and nothing in the rest. Then `forward -0.1` moved the goal 0.21 m back, and the robot did not move: it stayed 0.10 m ahead of its goal. Diego looked: the right wheel was caught on the corner of the box, and the sensor looked past it. With `tz 4` the view is about 7 degrees wide, much less than the robot. So the brake only sees what is right ahead, and a thing in front of one wheel is not seen. The stall check did not fire, because `stall_lag` was 0.15 m. It is 0.08 m now (with the robot nearly still). Not tested yet.
- `turn 90` gave 88.3 degrees, `turn -89.8` gave -88.5.

Third run, the same day (test 40), at the same corner:

- **The stall check works.** The first try missed it: the lag went over 0.08 m only after the order had ended, and the check only ran during the order. Now it also runs while the robot settles. Then `forward 0.05` and `forward 0.2`, with the wheel on the corner, both ended as `stall` in a few seconds, with a lag of 0.10 to 0.11 m.
- **Moving the goal back did not free the robot.** The goal went 0.075 m behind the robot and the robot stayed. `forward -0.15` moved it 0.03 m and ended as a stall too. The wheel was caught, and it took a hand to free it. After a stall the goal now goes `stall_back` (0.10 m) behind the robot, not 0.03 m.
- A stall while it goes back moves the goal forward, into the thing that held it first. This is wrong here and still to fix.

Fourth run, the same day (test 41), with the rectangle zone (`tzr`) and the box again in front of the right wheel:

- **The wide zone sees the box.** With `tz 4` alone the sensor read nothing in 23 samples of 23. With `tzr 16` it read the box at 234 to 262 mm, every time.
- **It is not the floor.** The robot turned in steps of 45 degrees and read 1.65 m, 0.88 m, 1.22 m and 0.87 m, then 0.24 m again when it faced the box.
- **The brake holds.** `forward 0.3` at the box ended at once as `tof` and the robot did not move.
- **A scan sees the room now.** 33 of 36 directions had a real distance, from 235 mm to 1.5 m. In test 38 it was 8 of 36. The view is 27 degrees wide, so a thing looks wider than it is: the box filled 5 directions.
- While the box read under `ts`, the robot went back about 0.23 m by itself. The stop line moves the goal back to the robot each time it sways back, and never forward again.
- The robot sways all the time (tilt from 3.9 to 8.4 degrees, turn rate up to 20 degrees per second while it stands). So "still" is judged by means over one second.

The other start values (`clear_mm`, `tof_offset_mm`, `look_sign`) are still guesses. `robot_w_mm` is 90, measured from wheel edge to wheel edge. `look` ran, but it had nothing in front to see.

### Testing the explorer without the robot

`tools/sim_robot.py` is a stand-in for the robot in a flat world of walls. It answers `GET /state` and `POST /cmd` like the firmware, with the same `drive` rules. It also copies the trouble we saw in tests 38 to 41: it stops a few cm before its goal, it sways, its heading drifts, its distances are a bit off, the sensor sees a cone, and low things stop the wheels where the sensor sees nothing. `GET /truth` gives the real place and the world.

```bash
python3 bala2-fire/evo-06-balance/tools/sim_robot.py --port 8099 --world rooms
```

```bash
BALA2_HOST=127.0.0.1:8099 python3 bala2-fire/evo-06-balance/tools/explorer.py explore --steps 3
```

`tools/explorer_test.py` runs it all: it starts the stand-in in a world of two rooms, measures the model, explores until no edge is left, and compares the map and the pose with the truth. `--speed 5` makes the stand-in's clock run 5 times faster, and `BALA2_TIME_SCALE=5` does the same for the tool; the test sets both.

```bash
python3 bala2-fire/evo-06-balance/tools/explorer_test.py
```

What the test gave on 2026-11-13, in the world of two rooms (the stand-in's heading is 2 degrees off per turn, and its distances 3%):

| | With the model measured | With the model left at 1.0 |
| --- | --- | --- |
| `odo_head` / `odo_dist` | 0.9938 / 0.9756 (the truth: 0.9944 / 0.9709) | 1.0 / 1.0 |
| Exploration | ended by itself after 6 steps | did not end in 30 steps |
| Place error at the end | 0.075 m | 0.59 m |
| Heading error at the end | 2.1 degrees | 78 degrees |
| Taken cells that are near a real wall | 225 of 225 | 138 of 359 |
| Reachable floor mapped as free | 711 of 720 | 582 of 720 |

So the model comes first. Without it every scan lands a little turned, the walls smear, and the robot keeps finding new edges that are not there.

The new firmware also ran 40 s in QEMU: it starts, balances its simulated robot and drives 0.26 m to the wall.

The stand-in does not balance, and its sensor is a perfect cone. The real sensor is not, and the real room has chair legs and dark things. So a pass here says the logic is right, not that the values fit the robot.

### The explorer against the firmware in QEMU

QEMU has no Wi-Fi radio for the ESP32, but it has an Ethernet card. A second build of this firmware uses that card for its link (`sdkconfig.qemu`, see [bala2_link](../../components/bala2_link)). So the tool can talk to the firmware itself: its own `drive` rules, its brake, its commands and its web server. The stand-in only copies those by hand.

In that build the simulated robot takes its orders from outside, not from a script. It has two wheels now, so it turns. It has no world: its distance sensor reads what the command `simtof <mm>` gives it (-1 for nothing). `tools/qemu_world.py` is the world. It stands between the tool and the firmware, moves the robot through the same walls as the stand-in, and tells the firmware 10 times a second what the sensor sees.

Build it, and copy the image where your QEMU run scripts look for it (`.work/fw/balance-net/build/flash.bin`, made 16 MB long with `truncate -s 16M`):

```bash
VARIANT=qemu scripts/build.sh bala2-fire/evo-06-balance
```

Start QEMU there, with the firmware's port 80 at port 8099 of your computer:

```bash
PORT=8099 ./run-native.sh balance-net 2400
```

Then the world, and the tool through it:

```bash
BALA2_KEY=<key> python3 bala2-fire/evo-06-balance/tools/qemu_world.py --robot 127.0.0.1:8099
```

The firmware in QEMU prints its key on the console at boot (`key ...`).

```bash
BALA2_HOST=127.0.0.1:8142 python3 bala2-fire/evo-06-balance/tools/explorer.py scan
```

```bash
python3 bala2-fire/evo-06-balance/tools/explorer_test.py --robot 127.0.0.1:8142
```

What it gave on 2026-11-14:

- **The link works.** The firmware gets its address 12 s after the start. 50 reads of `/state` took 0.5 s, and the firmware's clock ran at the real speed.
- **By hand:** `drive 0.1 0` for 3 s took the robot 0.39 m forward, `drive 0 45` for 4 s turned it 212 degrees (the order goes on for 1 s after the last one), and it stood for 20 s more without a fall.
- **`scan`** saw the room in all 36 directions, with the box at 0.75 to 0.88 m on the left.
- **The whole test failed.** The exploration ended by itself, after 19 steps, but the map came out turned: 1.92 m and 50 degrees off at the end, 142 of 334 taken cells near a real wall, 546 of 720 of the floor mapped as free.
- **Why:** `calibrate spin` is not exact enough. It gave `odo_head` 0.9897 in the test, for a truth of 0.9944. Four more runs gave 0.9945, 0.9931, 0.9911 and 0.9965 (the last one with 4.5 turns). That is about 0.3% from run to run, or 1 degree per turn. The test turned the robot about 30 times, so the error grew to 50 degrees. The stand-in had hidden this: its one run gave 0.9938, and its exploration took 6 steps.
- `odo_dist` was fine: 0.9686 for a truth of 0.9709.

So the heading cannot come from the wheels and the gyro alone over a long run. See [Try next](#try-next).

Limits of this setup:

- Native QEMU only. The browser emulator has no network.
- Only TCP comes through to the computer, so the answers the firmware sends over UDP (a refused command) do not.
- Low things do not work: nothing here can hold the wheels of the firmware's robot.
- The simulated robot is still too rough to set any gain.
- Part of the spread in `calibrate spin` may come from the setup: the distance the firmware has can be 0.1 to 0.2 s old. Nobody measured how much.

### The explorer on the robot

The first run on the real robot, on 2026-11-16, in a room with walls and furniture 0.2 to 2 m away.

- **`calibrate still`** (20 s, balancing): the heading moved -1.5 degrees per minute, the place -3.3 cm per minute.
- **`calibrate spin`**, three times: `odo_head` 1.0503, 1.0588 and 1.0511 (2.5, 2.5 and 4 turns). That is about 0.8% from run to run, more than twice the spread in QEMU, or about 3 degrees per turn. `sure` was 2.1, 4.5 and 2.2, so two of them were just above 2, the least value to trust. The wheels said about 342 degrees for one real turn, the gyro about 366. So the wheels count 5% short in a turn, and the gyro 2% long.
- **`goto`**, with `odo_head` 1.0534 (the mean): 0.55 m out and back. The tool said it ended 3 cm from the start. On the floor it was under 5 cm from a mark.
- **`explore --steps 3`**: three steps, no fall. In the first one a stall stopped the robot, and the tool found no way to the edge. In the second, the distance sensor stopped it before the goal. The map came out like the room: 515 free cells and 115 taken ones. Once the robot came 9 cm from a thing, which is close.
- The map's x axis points where the robot faced when the firmware started, not where it faces now. `goto 0.6 0` gave "no way" for that reason: that place was next to things. `map` shows the axis.

So short trips work. A long run will not: with 0.8% on the heading the map turns, as it did in QEMU.

### Around a thing, with a person to help

The goal: go straight, go around a thing in the way, and go on along the same line. The tool does not do it alone. An agent (Claude) drives it step by step with the telemetry, and asks a person at the points where the sensor can be wrong.

`near` makes the small map for this. The wide zone of the sensor is 27 degrees, so at 0.5 m one reading covers 24 cm, about the gap the robot needs (90 mm + 2 x 50 mm of room = 190 mm). So `near` turns slowly (15 deg/s) with the narrow zone (`tzr 0`, about 7 degrees, 6 cm at 0.5 m) and puts the readings in cells of 5 cm. It then says:

- `blocking`: the thing that touches the strip ahead as wide as the robot needs, how far it is, and how far it reaches to the left and to the right. The far side is only the part the sensor saw: the back of a thing can be farther.
- `gaps`: ways out between the things it saw, with their width. A width comes from 5 cm cells, so it can be some cm short. Most of the circle free is `open`, not a gap.

A person answers with `mark`. The sensor misses low, thin and dark things, so `pass` goes only through a gap marked real.

Tested on 2026-11-16:

- **Stand-in, a wall with two gaps** 0.45 m ahead: the 30 cm gap came out as 26 to 32 cm, the 12 cm gap as 11.5 cm (not passable). `pass` went through the 30 cm one only after `mark ... real`.
- **Stand-in, a box on the line:** `blocking` gave the box to the cm (22 cm ahead, 10 cm to the left, 25 to 30 cm to the right). The robot went around on the short side, 25 cm off the line, came back to the line (6 mm off) and went on to the wall.
- **The robot, an object on the line**, with steps chosen by Claude and two questions to a person:
  1. `near`: something 31 cm ahead, from 1 cm right to 16 cm left of the line. The plan was the right side. The person said: use the left.
  2. To the left, a thing 25 cm away braked the robot, so it got only 16 cm off the line, not 31. Ahead the sensor saw nothing. The person said: straight on clears it.
  3. Ahead in steps, with a look to the right after each one: the object at 6 and 7 cm, then clear. Once a stall stopped the robot and it backed off 10 cm. It touched nothing.
  4. To the right, toward the line, the sensor saw the object again at 12.5 cm and braked, so the robot went on 0.37 m first. Then the right was clear, and it went back to the line.
  5. It ended 1.33 m from the start, on the line (2 mm off by the tool), facing the same way. The person saw it on the line.
- **The robot, with diagonals** instead of right angles, the same day. Here `near` came out patchy: the robot slid 13 cm to the side while it turned, and `blocking` found nothing. So the person gave the size of the object (20 cm wide, 10 cm deep, on the line) and `watch 1` gave its front, 25 cm ahead. From that, three points: A (20 cm ahead, 23 cm left), B (47 cm ahead, 23 cm left, past its back) and C (85 cm ahead, on the line). Before each new way, a look with `watch 1` (the nearest of about 8 readings): 1.7 m free toward A, 0.88 m toward C. A and B went straight. On the way to C a stall stopped the robot after 8 cm, but nothing had touched it, and the same leg went fine the next time (the battery was at 25%, so the robot was slow to start). It ended 1.07 m from the start, 2 cm off the line by the tool, and on the line for the person. Three legs, against eight turns and side looks with right angles.
- The wide zone still sees the corner of a thing after the robot has passed it. And the back of a thing can be farther than `near` saw (step 4). So the agent decides "passed" from the side looks and from how far the robot went, not from one reading.

### The servo

One servo of the M5Stack Servo Kit 360° is plugged into the base's **S4** header. It is a speed servo: it turns without end and cannot hold an angle. The base makes its 50 Hz signal; we only write the pulse width to the base (I2C 0x3A, register 0x36, in microseconds).

| Command | What the servo does |
| --- | --- |
| `servo 1500` | stops |
| `servo 1700` | turns one way; the further from 1500, the faster |
| `servo 1300` | turns the other way |

The value is kept between 500 and 2500. `?` shows it at the end of the gains line.

- The base keeps the last pulse it got, like the motor speed. So the robot sends 1500 at boot, and button B and `stop` send it too.
- If a computer was talking to the robot and goes quiet for 1 second, the servo stops. The balance goes on.
- Only the control task talks to the base. A command just stores the value, and the control task sends it on its next tick, when it changes.
- Each servo stops at a slightly different pulse. Ours stands still at 1500 (checked by eye). If yours creeps, try values near it.
- It works while the robot balances, but that is not measured: a turning servo shakes the body a little and uses the same battery as the motors (up to 750 mA if it is blocked).

### Stand up and lie down

The robot can stand up and lie down by itself, with the wheels alone. Tested on 2026-11-16, with the servo on the back and the distance sensor on the front.

Lying down, it rests on the distance sensor at +45 degrees, or on the servo at -42 degrees.

**Stand up: `kick 700 200 1`.** The wheels run at PWM 700 toward the side the robot lies on, for 200 ms at most. They push the base under the body, and the body comes up. When it is `kc` (15) degrees from upright, the balance takes over. The command works only from a pose it can stand up from (see below), with enough battery, and not in charge mode. `stop` and button B end it. It records 2 s at 200 Hz (as `rec 2`). The base takes up to PWM 1023 for a kick, and the kick lasts 400 ms at most.

- **Why the catch.** Without it (`kick 700 200`), the motors stop at 15 degrees and the body still comes up to 1 or 2 degrees from upright. Then it falls back. That is not gravity: at PWM 0 the base stops the wheels at once, from 0.54 m/s, and that throws the body back down.
- **How the catch starts.** At 15 degrees the body still comes up at about 460 deg/s, and the P and D terms nearly cancel. With the I term at 0, the loop would ask for 0 m/s, which brakes the wheels like the stop. So the I term starts at the wheel speed of that moment (`kf` 1), and there is no soft start. The balance point is the saved one, not a hand's angle. All other stop rules work as usual.
- **From the front:** 5 of 5, and 11 of 11 more later that day. It goes 7 degrees past upright (11.7 past the balance point) and is still after 0.6 to 1.4 s. It moves 5 to 13 cm.
- **From the back, PWM 700 is not enough.** It worked 2 of 2 at first, but it rolled 0.23 to 0.26 m, and later it failed 3 times. The body comes up at only about 285 deg/s (460 from the front), so it goes just 2 to 7 degrees past the balance point. To brake, the position loop lets the body lean at most 5 degrees past it. So the wheels stay over 0.4 m/s for 345 to 420 ms, and the "too fast" stop (0.3 s) or the 0.3 m stop ends the balance. `kc` 20 and `kf` 0.6 did not help.
- **From the back: `kick 850 200 1`.** 8 of 8. The body comes up at 469 deg/s and goes about 16 degrees past upright. The wheels are over 0.4 m/s for 115 ms, and the robot moves 13 to 16 cm. PWM 650 failed: for 200 ms the body never got to 15 degrees, and for 300 ms the catch was at the 0.5 m/s limit from the first moment, so it could not push harder and the body fell back.
- A weaker kick is not enough. PWM 400 lifted the body only 6 degrees. PWM 600 brought it to 6 degrees from upright, then it fell back.

**Lie down: `lie`.** The wheels push back (`lp` 300) until the robot leans `lc` (15) degrees forward, or for 200 ms. Then the motors stop and it falls on the distance sensor. `lie -1` does the same toward the back. `stop` is not enough to lie down: near the balance point the gearbox holds the robot up. It stood at 2 and at 10 degrees with the motors off. In 4 of 4 tests it landed on the front, and then `kick 700 200 1` stood it up again (3 of 3 full rounds). Later that day `lie` worked 7 of 7 and `lie -1` 7 of 7.

**Softer landing.** A free fall (`lb` 0) hits the floor at about 260 deg/s. The body sinks to 53 degrees, then comes back at about 170 deg/s. With `lb`, the wheels follow the fall: the faster it falls, the faster they go toward it. In the air this works (`lb` 1.5: about 200 deg/s at the floor). But the wheels still run when the robot lands, and they push it over the sensor. With `lb` 3 the body went to 88 degrees, and with `lb` 1.5 to 68 degrees, even when the wheels slow down over 0.15 s after the landing. From past about 60 degrees the kick cannot lift it any more. So `lb` stays 0.

**When it cannot stand up.** A kick works only from 35 to 55 degrees down, with the robot no more than 8 degrees to the side. Out of that, once the robot has been still for 0.5 s, the screen says `can't stand up, help me` in red, with the tilt and the side angle under it. It stays until the robot is in a good pose again, or upright. `kick` says no from such a pose. `GET /state` has `"stuck": true` and the side angle as `"roll"`. Charge mode waits too, because it would turn the screen off. The angles are the 3-axis ones (see `rec`), so upside down counts as stuck as well.

Tested on 2026-11-16. In the two rests the robot is 1 to 1.5 degrees to the side. On one wheel, with the other in the air, it was 71 degrees down and 15.5 to the side: the screen showed the warning, `kick` said no, and the wheels did not move. Back on its front, the warning went away. The 55 degrees is not measured: the kick worked from 40 to 46 degrees and failed from 71 to 76.

**Out of a stuck pose: `rock`.** In the pose on one wheel the robot lies on its face (the sensor, the case and the servo), and both wheels turn almost free: at PWM 800 for 200 ms they gave 495 and 467 counts. So one wheel cannot push it anywhere. A pulse of one wheel moved the body 1 to 3 degrees, then it came back. Both wheels at full power for 300 ms lifted it about 12 degrees and dragged it 26 to 28 cm, then it fell back. Once, going forward, they rolled it over its face and onto its head.

`rock` swings it instead: both wheels forward, then back, again and again. It stops when the swings are done, on `stop`, or at a turn when the pose is one a kick can fix and the robot is still. The same limits as `kick` apply.

- `rock -600 150 3` and `rock -800 150 4` did not get it out.
- `rock -1023 150 4` did, once. After the first swing (300 ms) the wheel in the air was down (from 15 to 0.4 degrees to the side) and the tilt was 60. But the robot never got still, so the rock went on and threw it from front to back, near upright a few times, until it fell on its back at -44 degrees. From there `kick 700 200 1` stood it up and it balanced. In all it moved 7 cm (15 at most), far less than one pulse.
- `rock -1023 150 1` (one swing) worked 6 of 6. Four times the robot lay on its face on one wheel, about 72 degrees down and 16 to the side, and it came to rest on its front at 45 to 46 degrees. Twice it lay on its back with 40 degrees to the side, and it came to rest on its back at -41. Each time the wheel was down after that one swing (300 ms), and the robot moved 2 to 7 cm (28 at most). Then a kick stood it up.

**Get up by itself: `up`, `au` and button C.** `up` does the steps above by itself. It waits until the robot is still for 0.5 s. Then, if a kick can stand it up, it kicks: PWM 700 on the front, 850 on the back, 200 ms at most, then the catch. If the robot is stuck, it does one swing (`rock -1023 150 1`) and waits again. It tries at most 2 kicks and 3 swings. Then it gives up, and the red screen asks for help. `stop` and button B end it.

With `au` above 0, the robot does the same alone, once it has been lying still for that many seconds. It does it once each time it lies down, and not while it charges, so it does not leave the charger. Button C turns `au` on (3 s) and off. The last line of the screen says `C: auto up ON (3 s)` in green, or `C: auto up off` in grey. `au` is 0 after each restart, and `save` does not keep it. So after a restart the robot never gets up alone until you ask.

Tested on 2026-11-16. By hand first: three full rounds in a row (lie on the back, stand up, lie on the front, stand up), 12 of 12 steps. Then with the new firmware: `up` from the front. `au 3` after `lie -1` (it kicked at PWM 850, 3.5 s after it landed) and after `lie`. And from the pose on one wheel: still for about 3.5 s, then one swing put the wheel down (from 16 to 1 degree to the side), and 0.8 s later the kick stood it up. Button C turned `au` on and off, and the screen showed it.

The robot rests on the sensor and on the servo, on one side only, and one wheel can lift. So we will add bars, and it will rest the same way on both sides. After that, all these numbers must be measured again.

### Two cores

The control loop runs alone on core 1, at 200 Hz. The I2C bus is created on core 1 too, so its interrupt runs there. Wi-Fi, the screen and the log run on core 0.

## What we tried on the robot

Tests on 2026-10-30. Most tests changed one thing; test 7 changed two. From test 7 on, the robot was also pushed by hand during the test.

| Test | Law | Result |
| --- | --- | --- |
| 1 | M5Stack's: PWM from tilt, rate, speed, position | Did not shake, but leaned 5 degrees and rolled on at a fixed speed until the 0.3 m stop. A tilt only gave a speed, never the acceleration needed to get back under the robot. |
| 2 | Acceleration from LQR, added up into the speed | Shook at 12 Hz or more, then ran to the 0.3 m stop. Far too much gain for the real delays. |
| 3 | Same, softer gains | Once 18 s up, but shaking and drifting ±25 cm. |
| 4 | Plus a 15 Hz filter on the D term | The fast shake was gone, a 3 to 5 Hz rocking was left. |
| 5 | PID on the tilt (M5Stack's PD, plus I) | **40 s up, twice.** Fell when the slow balance point trim drifted to -5 degrees. |
| 6 | Trim off (`kt 0`) | Tilt held well (±1.5 degrees), but it crept forward to the 0.3 m stop. Still shaking. |
| 7 | Position loop, smoother dead band (`ramp` 0.03 → 0.1) | **48 s up while we pushed it, until stopped by hand.** Tilt ±1.2 degrees, half the shaking, less than 18 cm of travel. |
| 8 | `ramp` 0.2 | The fine shaking felt a little smaller, but it swayed more and drifted to the 0.3 m stop twice. Back to 0.1. |
| 9 | `kd` 0.10 → 0.07 | **Best so far: 35, 45 and 54 s, with pushes.** Changes of direction down from 3.6 to about 2 per second, less than 15 cm of travel. Left alone, it stood fully still: tilt ±0.03 degrees, rate ±1 deg/s. |
| 10 | `kd` 0.05, position I (`kt` -0.05), heading measured only | Returns to its start point (mean position 1 to 2 cm, was 8). `kd` 0.05 shook more: back to 0.07. It turned ±19 degrees in 40 to 50 s, both ways. Gyro Z had the opposite sign to the encoders. |
| 11 | Heading hold on (`kh` 0.1, `ys` -1) | Heading held: +2 degrees at the end, 9.7 at most. The shaking is a resonance: 75% of it at 6 to 10 Hz, peak 8.5 Hz. After a push it took 2 to 10 s to stop. |
| 12 | Notch at 8.5 Hz, and a stiffer position loop (`kvel` 10, `kpos` 15, `kv` 0.1) | Much worse: strong rocking at 5.3 Hz. The 8.5 Hz peak was gone. Not finished: the battery ran out. |

Tests on 2026-10-31, with the 200 Hz recorder (`rec 5`). Each setting got two windows of 5 s, with the robot left alone. Two windows with the same gains differ by about ±25%, so small improvements are hard to see.

| Test | Change | Result |
| --- | --- | --- |
| 13 | Our law against the factory law (`law 1`) | The factory law could not stand: twice it leaned forward 2 to 6 degrees, sped up to 0.34 m/s, and the 0.3 m stop ended it after about 2 s. So we compare our law only with itself. |
| 14 | `kd` 0.05, 0.07, 0.09 and `kp` 2.5, 4.5 | The shake peak moved with the gains: 6 Hz at `kd` 0.05, 8 Hz at 0.07, 9 Hz at 0.09. So it comes from the loop, not from the gears. At `kp` 4.5 it shook most (54 deg/s), at 2.5 least. |
| 15 | `kp` 2.0 to 3.5, then pushes at 2.5 and 3.5 | Lower `kp` halves the 4 to 10 Hz part and the motor reversals, but the robot sways more (tilt 1.5 degrees at 2.0, 0.85 at 3.5). After a push, `kp` 2.5 took about 1 s longer to stop. We kept 3.5. |
| 16 | `rf` 0.2, 0.32, 0.45, 0.6 (new command) | 0.2 shook most (up to 47 deg/s). 0.45 shook least (20 to 24 deg/s, 7 to 11 reversals per second, was 13 to 15). 0.6 was no better. The peak stayed at 7.5 to 8.5 Hz. |
| 17 | `ramp` 0.1, 0.2, 0.3, 0.5 | A softer dead band jump moved the peak down to 5.5 to 7 Hz and halved the motor reversals. The robot swayed a little more (tilt 1.15 against 1.0 degrees). No drift to the 0.3 m stop this time (compare test 8). |
| 18 | `rf` 0.45 with `ramp` 0.3, against the old values, with pushes | **Better on all counts:** 41 against 71 deg/s of shaking, 6 against 17 cm of travel after a push, and it stopped sooner. The pushes were by hand, and those on the old values were a little stronger, so the exact numbers are not reliable. These are now the start values. |

Test on 2026-11-12: one run of 92 s with the start values, left alone and pushed by hand, with seven 200 Hz recordings.

| Test | Change | Result |
| --- | --- | --- |
| 19 | None, only measured | The shake peak was at 6.4 to 8.8 Hz, with 50 to 74% of the rate's power between 5 and 10 Hz. **The command was under PWM 55 for 33 to 67% of the time, and there the wheels mostly stand still:** 71% of the time under PWM 20, 57% at 20 to 40, 30% at 40 to 55, and 5% at 75 to 95. At the shake frequency the wheels gave 0.37 to 0.43 mm/s per PWM unit, a third of the measured line, with only 25 to 30 ms of delay. The accelerometer added 0.13 to 0.21 degrees (RMS) of false tilt between 5 and 10 Hz, to a true tilt of 0.23 to 0.64. Replaying the filter on the same data with `gw` 0.995 gave 0.08 to 0.10. The mean tilt was about -1.5 degrees. The run ended after a push: the command stayed at the speed limit for 0.35 s with only 2 to 4 degrees of tilt, and the 0.4 m/s stop ended it. |

Tests 20 and 21, the same day: the robot was left alone and a script changed one setting about every 25 s, with two 200 Hz recordings of 5 s each. The robot stood through each test without a stop (about 3 and 4 minutes). "Shake" is the rate between 5 and 10 Hz, "sway" is the tilt under 2 Hz, both RMS.

| Test | Setting | Shake (deg/s) | Sway (degrees) |
| --- | --- | --- | --- |
| 20, 21 | Start values of that day (`gw` 0.98), 10 recordings | 12.5 to 28.1, mean 16.9 | 0.82 to 1.05 |
| 20, 21 | `gw` 0.995, 6 recordings | 0.2 to 14.7, mean 9.2 | 0.06 to 0.87 |
| 20 | Dither of 30 and 50 PWM at 50 Hz, opposite on the two wheels | 13.7 to 21.3 | 0.68 to 0.96 |
| 20 | `kw` 10 | 25.0, 30.4 | 0.49, 0.52 |
| 20 | `kw` 20 | 42.1, 38.5 | 0.27, 0.31 |
| 21 | `kw` 10 with `kp` 2.5 | 17.2, 22.8 | 0.84, 0.87 |
| 21 | `kw` 10 with `kp` 2.5 and `gw` 0.995 | 14.4, 14.6 | 0.94, 0.82 |
| 21 | `kw` 20 with `kp` 2.5 and `gw` 0.995 | 13.4, 19.0 | 0.34, 0.62 |

- `gw` 0.995 became the start value after these two tests: 9.2 against 16.9 deg/s on average. Test 22 did not repeat it (see below), so the gain is not sure.
- The dither changed nothing, so it is not in the code.
- `kw` cuts the slow sway to a half or a third, but the shake grows with it. With a lower `kp` and `gw` 0.995, the shake is back to where it was and part of the sway gain is left. It stays off: no clear gain yet.
- Most of the robot's movement is the slow sway, about 1 degree under 2 Hz, not the shake.

Test 22, the same day, with `gw` 0.995 as the start value and the simpler code. Same method, three recordings per setting, one run of about 5 minutes without a stop. It was also the first start from lying down with `gw` 0.995, and it started well.

| Setting | Shake (deg/s) | Sway (degrees) | Travel (mm) |
| --- | --- | --- | --- |
| Start values, 9 recordings | 11.0 to 20.9, mean 15.4 | 0.83 to 1.00 | 8 to 22 |
| `kw` 5 | 21.8, 21.4, 17.5 | 0.86, 0.85, 0.86 | 11 to 13 |
| `kw` 10 | 20.7, 23.3, 22.3 | 0.59, 0.64, 0.67 | 7 to 9 |
| `kw` 15 | 28.0, 25.9, 26.4 | 0.50, 0.36, 0.23 | 5 to 6 |
| `kx` 0 and `kv` 0, with `kpos` 18 and `kvel` 8 | 14.9, 12.9, 8.8 | 0.93, 0.78, 0.87 | 5 to 10 |

- With `gw` 0.995 the shake was 15.4 deg/s on average, about the same as with 0.98 in tests 20 and 21. Over all three tests it is 12.9 (15 recordings) against 16.9 (10 recordings). So 0.995 is a little better at most.
- `kw` is the same trade as before: the sway and the travel go down, the shake goes up. `kw` 5 only adds shake.
- `kx` and `kv` can go: the position loop does the same job when `kpos` and `kvel` take their share. Not tested with pushes here, so the start values did not change yet (see test 23).

Test 23, the same day: pushes by hand, about one every 10 s. The script changed between the two settings every 25 s, and the person pushing did not know which one was on. All pushes were soft (0.09 to 0.17 m/s at the peak), and none stopped the robot.

| Setting | Pushes | Travel (mm) | Travel per m/s of push (mm) | Time to stop (s) |
| --- | --- | --- | --- | --- |
| `kx` 0.5, `kv` 0.3, `kpos` 10, `kvel` 3 | 5 | 82 | 565 | 2.6 (0.2 to 5.6) |
| `kx` 0, `kv` 0, `kpos` 18, `kvel` 8 | 4 | 61 | 453 | 3.4 (0.4 to 5.8) |

No clear difference with so few pushes, and the new setting was not worse. So `kx` and `kv` are gone, and `kpos` 18 and `kvel` 8 are the start values. Hard pushes, close to the 0.4 m/s stop, are not tested.

A check of the final firmware, started from lying down and left alone, six recordings: shake 10.5 to 17.8 deg/s (mean 13.9), sway 0.89 to 1.03 degrees, travel 7 to 14 mm. About the same as the old start values in test 22, with less travel.

That run ended after 80 s with one hard push by hand. The tilt jumped 3 degrees in 0.1 s, the command stayed at the speed limit (PWM 455, 0.50 m/s) and the tilt kept growing to 10 degrees. The 0.4 m/s stop ended it 0.4 s later, 19 cm ahead. The old start values failed the same way in test 19, so one push does not tell the two apart. The battery read 25% under load.

Test 24, the same day: the servo moved from the base to the body.

- **Servo on the back.** The robot ran away to the servo's side and fell in 1 to 2 s, every time. We tried balance points from -1.75 to +13.5 degrees, and none helped. We do not know the cause. The battery read 0% in most of these runs, and in some the charging cable was plugged in, so it may not be the servo alone.
- **The charging cable holds the robot up.** With the cable plugged in, the robot stood at about 6.5 degrees with the motors doing nothing. It looks like a balance, but the wheels moved less than 1 mm in a minute and the command stayed under the dead band. Do not test with the cable in.
- **Servo on top, cable out.** The robot balanced. It started at +1.5 degrees, the trim brought it to -3.2 in about 20 s, and the mean tilt over the last minute was -3.4 to -3.5. Shake 15.6 deg/s, travel 3 cm. The battery read 0% here too, so the shake needs a new check on a full battery. In the next run, 20 minutes later, the point was +0.7. We do not know what changed (the servo was not fixed in place, or the cable still hung from the robot).
- **Servo on the back again, cable out.** The robot balanced, with a mean tilt of 9.4 to 9.6 degrees over 50 s and shake of 12.8 to 16.9 deg/s. So the servo on the back was not the problem in the first runs. The cable and the battery were, and the start window too: the robot only starts within 3 degrees of its balance point, and that point was far off.
- **The robot restarts when the charging cable comes out** (test 32 found that it is only then, and why). It happened every time. The balance point then went back to its start value. This is why the robot now learns the point and saves it.

Test 25, the same day: Bluetooth. The ESP32 in the Fire has it, but this firmware does not use it. A test build with NimBLE (224 KB larger) scanned for 5 s with Wi-Fi on and found 33 devices (131 adverts, best signal -38 dBm), then advertised as `BALA2` with no error. Wi-Fi telemetry went on during the scan. We did not check from a phone that the advert is seen. The test code is not in the repo.

Test 27, the same day: start from the hand's angle. Servo on the back, cable out, no buttons. Two starts, held at 8.4 and 8.2 degrees. The mean tilt later in each run was 8.1 and 7.9, so the hand was 0.3 degrees off. The robot moved 0.5 cm and 4.3 cm in the first 3 s (8 cm in test 24, with a 4 degree error), and balanced for 177 s and 46 s. After the first run it saved 7.59 as the learned point.

Test 28, the same day: the link code moved to the `bala2_link` component. Four updates over Wi-Fi with it, and the page, the UDP link and the saved balance point all worked (after a restart the robot started with the saved 7.59). Three things came up:

- **A wrong key restarted the robot.** The first version left the connection open after a 401, the server read the 1 MB body as new requests, and the watchdog restarted the robot. Now the connection closes at once. A wrong key, no key and a bad image give 401, 401 and 400, with no restart.
- **One start as "sim", with no Wi-Fi.** After one update the robot did not find the base or the IMU and started the simulated robot, which has no Wi-Fi. A reset fixed it. A restart can cut an I2C transfer in two and leave the data line held. The start now tries 5 times, with a bus reset between tries.
- **Smaller.** The app went from 1,083,456 to 1,053,616 bytes: IPv6 is off, and only the components this firmware uses are built.

Test 29, the same day: the commands and the 200 Hz samples moved to the `bala2_mon` component. A firmware now names its numbers once, and the commands, the list, the state for the page and the boxes on the page come from that. The samples no longer wait in memory to be sent later: they go out as they come. Robot lying still, home network: a command and its answer took 13 ms (median), 86 ms at worst. A 3 s take gave 600 of 600 samples, none lost, each about 18 ms behind (median), 74 ms at worst. Every number now has a range: `kp 999` gives 20.

Test 30, the same day: what was left to check, with the two components in place. Servo on the back, cable out.

- **Rollback.** An app that fails on purpose at each start went in over Wi-Fi. 12 s later the robot was back on the app before it, alone.
- **It still balances.** Three runs of 26 s, 8 s and over 60 s, each ended by hand. Shake 13 deg/s in the long one, as before.
- **A bad hold at the start.** Held about 3 degrees back from the balance point (5.9 against 8 to 9), twice: the robot rolled 11 cm and came back. Held about 3 degrees forward (11.5): it rolled 12 cm and came back. So the start takes a hand that is 3 degrees off, at the cost of about 11 cm.
- **The link while it balances.** A command and its answer took 9 ms (median), 36 ms at worst. Four takes of 10 s at 200 Hz lost no sample.
- **The robot's own network.** An app built with no home networks made `BALA2-xxxx`. A phone joined it with the key from the screen and opened the page at `http://192.168.4.1/`. It was also the first time the page ran on a real phone. That app was made to stay on trial, and two presses of reset brought the normal one back, on the home network.

Test 31, the same day: a lost link no longer stops the balance. With the robot balancing, a computer sent a heartbeat for 8 s with the servo turning (1600), then went quiet for 20 s. The servo went back to 1500 within 2 s. The robot kept balancing all the time, within 3 cm of where it started, and the screen and the page said `balancing, link lost`. When the heartbeat came back, so did `balancing`.

Test 32, the same day: why the robot restarts with the charging cable. A test build showed the reason of the last restart and the power chip's registers (IP5306), and a script logged each restart.

| Cable to | Plugged in | Pulled out |
| --- | --- | --- |
| A computer, twice | charges, no restart | restarts, `power on`, back in 7 s |
| A computer, with the chip's "keep the boost on" bit set, twice | charges, no restart | restarts, `power on`, back in 7 s |
| A wall charger, twice | charges, no restart | restarts, `power on`, back in 8 s |

So it restarts only when the cable comes out, six times out of six, and never when it goes in. The chip sees a cold start, not a crash or a watchdog. The serial chip is not the cause, because a charger with no data does the same. The cause is the power path of the Fire: with the cable in, the Fire runs from USB, and when the cable comes out the power chip must start its boost from the battery. The supply drops for a moment, long enough to restart the ESP32. The "keep the boost on" bit (register 0x00, bit 1) does not help; we put it back. The other settings were already what M5Stack's library sets. Firmware cannot fix this. It does little harm: the robot lies down while it charges, it is back in 7 s, and it takes its balance point from the hand. `GET /info` and the phone page now show the reason of the last restart.

Test 33, the same day: parquet. All the tests before this one were on a smooth carpet. On parquet the robot stood, but badly.

| | Carpet | Parquet |
| --- | --- | --- |
| Shake | 6 to 15 deg/s | 23 to 25 deg/s |
| Where the shake's power is | under 2 Hz (the slow sway) | 75 to 81% between 5 and 10 Hz, peak at 8 Hz |
| Travel in 10 s | 1 to 4 cm | 11 to 25 cm |
| Mean motor command | PWM 50 to 78 | PWM 90 to 110 |

It is the loop's own shake at 6 to 9 Hz (tests 14 to 18). The carpet's pile damps it, a hard floor does not, and the gains were set on the carpet. The wheels did not slip: the encoders and the tilt agree.

The start was a second problem. In the first parquet runs the balance point was 15.3 degrees, and the robot only started within 15 degrees of upright. So it had to be let go off its balance, and each start began with a lurch of 25 cm. The start window and the range of `bp` are now 25 degrees.

Two sweeps on parquet, each setting twice for 8 s, in the order A to E and back:

| Setting | Shake (deg/s) | Tilt sd (degrees) | Travel (cm) |
| --- | --- | --- | --- |
| `kp` 3.5 (the start value) | 25.4, 25.0 | 1.32, 1.25 | 11.2, 7.2 |
| `kp` 3.0 | 20.3, 18.9 | 1.65, 1.49 | 10.9, 10.4 |
| `kp` 2.5 | 16.9, 17.3, 18.2, 19.1 | 1.73, 1.64, 1.42, 1.53 | 10.6, 9.0, 5.2, 8.8 |
| `kp` 2.0 | 16.1, 15.1 | 2.01, 1.78 | 10.4, 10.3 |
| `kp` 2.5, `kd` 0.05 | 17.1, 15.4 | 1.91, 1.34 | 12.0, 6.2 |
| `kp` 2.5, `kw` 10 | 27.6, 31.2 | 1.06, 1.13 | 7.9, 4.8 |
| `kp` 2.5, `kw` 20 | 44.8, 28.6 | 1.26, 0.87 | 6.7, 2.8 |
| `kp` 2.0, `kw` 10 | 22.4, 23.2 | 1.14, 1.19 | 3.9, 3.6 |
| `kp` 2.0, `kw` 20 | 34.1, 27.6 | 1.18, 1.01 | 8.9, 3.5 |

- A lower `kp` cuts the 8 Hz shake: 25 deg/s at 3.5, 18 at 2.5, 16 at 2.0. The slow sway grows a little with it.
- `kw` cuts the sway and the travel, and brings the shake back, as on the carpet. It stays off.
The same sweep on the carpet, right after, with the same load:

| Setting | Shake (deg/s) | Tilt sd (degrees) | Travel (cm) |
| --- | --- | --- | --- |
| `kp` 3.5 | 15.6, 17.2 | 1.03, 1.06 | 1.6, 2.7 |
| `kp` 3.0 | 16.5, 16.1 | 1.28, 1.26 | 2.4, 2.2 |
| `kp` 2.5 | 16.4, 17.0 | 1.57, 1.61 | 2.9, 3.5 |
| `kp` 2.0 | 15.7, 17.6 | 1.71, 1.96 | 3.5, 3.7 |
| `kp` 2.5, `kd` 0.05 | 18.7, 19.4 | 1.59, 1.60 | 3.4, 3.0 |

- On the carpet `kp` does not change the shake (16 deg/s for all), but a lower `kp` adds sway and travel.
- So the two floors want different values: 3.5 on the carpet, 2.5 or less on parquet. **3.0 is the new start value.** On parquet it takes away a fifth of the shake (25 to 20 deg/s). On the carpet it costs a fifth more sway (1.05 to 1.27 degrees) and no more travel. For one floor only, set `kp` from the phone page.
- Each number here is two takes of 8 s. Pushes were only tested with 3.5 (test 23).
- In these sweeps the balance point was 9.2 degrees (8.3 on the carpet), not 15.3, on the same floor an hour apart. We do not know what moved. One guess: the sensor sits on the servo's arm, so each turn of the servo moves its weight.

Test 34, on 2026-11-13: four new parts of the law, on a hard floor and then on the carpet. Servo on the back, cable out. Each setting had two takes of 8 s at 200 Hz, in the order A to E and back. The last comparisons had two takes of 20 s. "Shake" is the spread (sd) of the rate. "5 to 10 Hz" is the share of the shake's power in that band.

- **Tilt prediction (`tp`): worse.** The shake moved from 8 Hz to 9.6 Hz and grew: 19 to 20 deg/s with 0, 19 to 21 with 0.01, 24 to 31 with 0.02, 38 to 45 with 0.03.
- **Motor model (`mk`): worse.** 20 deg/s with 0, 28 with 0.3, 36 to 39 with 0.6, 57 to 65 with 1. A shorter `mt` (0.04) did not help. While the robot balances, the model explains only half of the wheels' real speed, so we could not set `mt` from these takes.
- **Dead band (`ks`, `kr`): a little better, only with both.** `ks` 60 or 90 alone changed nothing. `ks` 90 with `kr` 55 shook a little less in the two sweeps that compared them (17 to 18 deg/s against 20 to 21 without them, with `kp` 2.5 and `kvel` 16).
- **`off`:** 45 and 58 changed nothing we could measure. In the takes, a wheel under load follows about 0.00118 × (PWM − 47), not − 31.
- **`kvel` 16 halves the travel**, on both floors. Alone it adds some shake on the hard floor (26 to 29 deg/s). With a lower `kp` it does not.

The hard floor, takes of 20 s:

| Setting | Shake (deg/s) | 5 to 10 Hz | Tilt sd (degrees) | Travel (cm) |
| --- | --- | --- | --- | --- |
| `kp` 3.0, `kvel` 8 (the old start values) | 19.4, 22.2 | 68%, 73% | 1.47, 1.55 | 9.9, 12.1 |
| `kp` 2.5, `kvel` 16, `ks` 90, `kr` 55 | 18.0, 17.5 | 33%, 35% | 1.40, 1.38 | 6.6, 6.8 |

The carpet, takes of 20 s:

| Setting | Shake (deg/s) | 5 to 10 Hz | Tilt sd (degrees) | Travel (cm) |
| --- | --- | --- | --- | --- |
| `kp` 3.0, `kvel` 8 (the old start values) | 15.7, 14.4 | 32%, 35% | 1.23, 1.17 | 3.5, 2.4 |
| `kp` 2.5, `kvel` 16, `ks` 90, `kr` 55 | 15.8, 15.8 | 18%, 17% | 1.39, 1.38 | 2.1, 2.4 |
| `kp` 3.0, `kvel` 16, `ks` 90, `kr` 55 | 14.9, 16.4 | 26%, 25% | 1.10, 1.15 | 1.8, 1.9 |
| The same with `as` 11 | 15.5, 13.8 | 24%, 21% | 1.14, 1.06 | 1.7, 1.7 |

- The two floors still want a different `kp`: 3.0 on the carpet, 2.5 on the hard floor, as in test 33.
- **`as` 11 gives each floor its `kp`.** With `kp` 3.0 the shake meter reads 8 to 9 on the carpet and 13 to 16 on the hard floor. On the hard floor `as` 11 took `kp` down to 2.5 to 2.6 in about 12 s, with the same result as a fixed 2.5 (two takes of 8 s). On the carpet `kp` stayed between 2.95 and 3.0 for 40 s.
- **New start values:** `kvel` 16, `ks` 90, `kr` 55, `as` 11. `tp` and `mk` stay at 0.
- Two takes of the same setting differ by up to 3 deg/s and 4 cm, so we trust the small gains (`ks`, `kr`) less than the large ones (`kp`, `kvel`). No pushes in this test. The battery went from 100% to 50%.

Test 35, the same day: pushes by hand with the new start values, on the hard floor. Servo on the back, cable out, battery at 50%. Two takes of 60 s at 200 Hz.

- **First take, pushes up to 0.25 m/s.** The robot stood, and moved 10 cm at most. But `as` took the pushes for a shaking floor: `kp` went down to 1.8, its least value, and stayed there. It was back at 3.0 about 30 s after the last push. With the low `kp` the robot swayed more (tilt sd 2.0 degrees over the take, against 1.2 to 1.4 at rest).
- **The fix: `av`.** `kp` no longer changes while the robot moves faster than 0.15 m/s, nor in the 2 s after that.
- **Second take, with `av`.** Two pushes of 0.31 and 0.32 m/s: the robot stood, moved 15 cm, and the command reached PWM 437 to 440 (the limit is 500). `kp` stayed between 2.2 and 2.5, where the hard floor had it before the pushes. Two harder pushes, 0.41 and 0.45 m/s, and the robot fell both times. That is over the 0.4 m/s stop. We did not read the stop reason, so we cannot say for sure that it was the stop and not a real fall.
- The pushes of the second take were harder than those of the first, so the two takes do not compare well. A fixed push is still missing (see [Try next](#try-next)).

Test 36, the same day: `drive` on the robot, over UDP from a script that sent the order 10 times a second. On the carpet, servo on the back, cable out, battery at 75%. `kp` stayed at 3.0 in all of it (the shake meter read 5 to 10). The numbers come from the 50 Hz telemetry. Each order ran once, so they show what works, not how exact it is.

| Order | Asked | Got | Notes |
| --- | --- | --- | --- |
| `drive 0.05 0` for 1 s, then back, `dff` 0 | 5 cm each way | +1 cm, -4.5 cm | lost in the robot's own sway: it had moved 9 cm by itself before the order |
| `drive 0.1 0` for 2 s, then back, `dff` 0 | 17.5 cm each way | +5 cm in the 2 s, +10 cm after 5 s more; -1 cm, then -9 cm | 0.03 to 0.04 m/s |
| `drive 0.1 0` for 2 s, then back, `dff` 1 | 17.5 cm each way | +14 cm, -13 cm | up to 0.075 m/s, still within 1 s of the order's end |
| `drive 0.15 0` for 2 s, then back, `dff` 1 | 30 cm each way | +27 cm, -23 cm | 0.14 m/s for 1 s, still within 1 s, no overshoot |
| `drive 0 45` for 2 s, then `drive 0 -45` | 90 degrees each way | +90, then back to +2 | at the end of the order it was at 40 to 49 degrees; the rest took 3.5 s more. It stayed within 3 cm |
| The same, `kh` 0.3 | 90 degrees each way | +93, then back to +2 | 52 degrees at the end of the first order, all of it 1.5 s later |
| `drive 0.1 30` for 3 s, then `drive -0.1 -30`, `kh` 0.3 | 30 cm and 90 degrees each way | +26 cm and +92 degrees, then -20 cm and back to 0 | the turn kept up while the wheels rolled: 86 degrees at the end of the order |

- **Without `dff` the robot leaned and did not go.** With `dff` 0 an order only moves the place the robot holds. The asked tilt went up by 2.9 degrees and the tilt followed it, but the robot moved at 0.03 to 0.04 m/s when 0.10 was asked. The mean command was PWM 60 to 90, under the least value that starts a still wheel (`ks` 90). So the motors pushed without turning the wheels, and that push held the lean. It stayed like that for seconds after the order, 8 cm short, leaning 2.5 degrees more than before.
- **`dff` 1 fixes it.** The driving speed is added to the wheel command, so the command leaves the dead band. `dff` came with a new firmware in the middle of the test, sent over Wi-Fi.
- **The first half second of an order does little.** The speed grows at `dacc`, and the wheels wait until the command is out of the dead band.
- **A turn in place is slow and jerky.** 45 degrees per second is only 0.03 m/s on each wheel, inside the dead band. The wheels move when the heading error has grown enough, in steps (the turn rate jumps between 15 and 45 degrees per second). The final heading is right, to 2 or 3 degrees. A higher `kh` (0.3) gets there sooner and did not change the shake in 5 s of standing still. It is not the start value yet: one run.
- After these runs the phone page got its Drive tab. Driving the robot with it from a phone worked, on the same carpet. Nothing was measured there.
- The robot never stopped or fell in these runs. The heading stayed within 3 degrees while it drove straight.

Test 37, the same day: the distance sensor. A Unit ToF4M on port A, fixed to the front of the base, 4 cm over the floor, lying on its side. On the carpet, servo on the back, battery at 50%.

- **The robot found it** at the start, with no I2C errors. Lying down, the robot now rests on the sensor, at 45 degrees and not 83, and the sensor reads 0 mm.
- **The whole view reads the floor.** 30 s of balancing with nothing ahead: every measure was good, between 150 and 280 mm, and it followed the tilt (254 mm at 3 degrees, 207 at 5, 174 at 8). A fit gives a sensor 37 mm over the floor.
- **A small square that looks up does not.** Views tried for 5 s each, with nothing ahead: the whole view (`tz 16`) read 240 mm all the time, a square of 4 at `tcol 2` read 186 mm, and at `tcol 14` it saw nothing 86% of the time. So on our unit the column is up and down. A second round did not count: a hand was moving in front of the sensor.
- **`tz 4`, `tcol 14`, `trow 7`, 80 s.** Nothing ahead for 32 s: no measure at all, so no false wall. Then a box, put about 30 cm ahead by eye: 199 to 229 mm for 48 s, 214 in the middle, while the tilt went from 2.5 to 8.5 degrees. The 30 cm were a guess, so this does not say how exact the sensor is.
- **The brake.** With the box in place, `drive -0.1 0` for 3 s took the robot 23 cm back, and the sensor went from 214 to 453 mm: the same 24 cm. Then `drive 0.15 0` for 4 s, which is 60 cm with no wall. The robot reached 0.17 m/s, slowed down as the box came closer, and stood still 3.5 s after the order began, with the box 185 mm ahead. It did not touch the box and it kept its balance.
- **The distance is right, at least up close.** Some minutes later the box stood about 14 cm from the sensor, measured by hand, and the sensor read 138 to 150 mm.
- **It crept closer after the stop:** 3 cm in the next 5 s, to 157 mm, and to about 14 cm in the minutes after. The place it held was still the one the order was going to, past the box. A first fix only worked under `ts`. In the next run the robot stopped at 21 cm, stood still for 5 s, and then jumped 7 cm, to 15 cm from the box.
- **The fix: a stop line.** The place the robot holds can no longer be past the line `ts` from the box. A run with it, from 72 cm: the robot slowed down, stood at 28 to 29 cm when the order ended, and rolled on slowly (0.015 m/s at most) to the line in the next 15 s. It ended at 191 to 201 mm and stayed there. No jump.
- One run of each, and one box. Dark, thin or low things, and how exact the distance is, are not tested.

Test 26, on 2026-11-12: the lights. Two small green LEDs are lit on the lower part of the robot. We tried to drive them as SK6812 LEDs on GPIO 15, where a normal Fire has its two LED bars (10 LEDs), with state colors and a brightness command. They stayed green. So they are not those LEDs. The BALA2 base takes the place of the Fire's LED base, and the green lights belong to the base itself: its schematic shows a system LED on the base's own chip (STM32 pin PA15). The base's firmware is not published and no register for the lights is known, so this firmware cannot change them. The LED code is not in the repo.

Removed from the code on 2026-11-12, to keep the control loop small: the factory law (`law 1`, test 13), the notch filter (`nf` and `nq`, test 12), the gains `khr` and `ys`, which never changed, and M5Stack's two terms `kx` and `kv` (tests 22 and 23). They are in the git history, up to commit 17b83ac.

What we learned:

- Fit the law to the actuator. These motors follow a speed, so a pure P on the tilt (M5Stack's law) leaves the robot leaning.
- A dead band jump that comes in too fast doubles the gain near zero, and the robot shakes around its balance point.
- Two slow integrators (the PID's I and the balance point trim) fight each other. A position loop with a P part is calmer.
- The simulated robot was good enough to show the problem in test 1, but not to set the final gains. The robot and live tuning over Wi-Fi did that.
- The shake (tests 14 to 18) is a mode of the loop: its frequency follows `kp` and `kd`. Every change that lowers the gain near zero speed (`kp`, `ramp`) or cuts the delay (`rf`) helps a little, but none removes it. Near zero, the dead band jump adds about 37% gain, and that is where the motors reverse 10 to 15 times per second.
- Looking ahead does not fix a shake that comes from too much gain. The tilt prediction and the motor model both add gain at 6 to 10 Hz, where the loop already shakes, and both made it worse (test 34). A lower `kp` on the hard floor did help.
- From test 11 data: the wheel follows the command with about 20 ms delay and an 80 ms lag, and with the robot's weight it reaches about 20% less speed than with no load (about 0.44 m/s at PWM 500). To stop after a push, the robot must first lean back. With 5 degrees of lean it can brake at about 0.86 m/s², so from 0.3 m/s the best stop is about 0.5 s and 5 to 8 cm.

## A physical model

The control needs one number above all: the pendulum length L = I / (m·d), where m is the mass, d the height of the center of mass over the axle, and I the moment of inertia around the axle. For small tilts, a robot whose wheels do not move falls as

```
tilt'' = (g / L) · tilt      so      tilt(t) ≈ tilt0 · e^(λt),   λ = √(g / L)
```

The `fall` test measures λ from the 200 Hz recording, and so L. A scale and a pencil give m and d (lay the robot on the pencil and find where it balances). A string pendulum gives I as a check: hang the robot by a point at a known distance from its center of mass and time the swing with the IMU.

### Fall test results

On 2026-10-31 we ran `fall` four times over Wi-Fi, with a full battery. One run did not count: the robot was held for the whole 4 s, so the recording ended before it fell. Let go as soon as the screen says "let go". The other three:

| Run | Fell | λ (accel fit) | λ (energy fit) | L = g/λ² |
|---|---|---|---|---|
| 1 | forward | 10.40 1/s | 10.36 1/s | 91 mm |
| 3 | back | 10.31 1/s | 9.83 1/s | 92 mm |
| 4 | forward | 10.43 1/s | 10.34 1/s | 90 mm |

**λ = 10.4 1/s and L = 91 mm**, the same on both sides. The accel fit is a straight line through tilt'' against sin(tilt), for tilts from 3 to 35 degrees. The energy fit uses tilt'² = 2λ²(1 − cos tilt). It assumes the fall starts at exactly 0 degrees, so it is a little off when the true balance point is not 0. We use the accel fit. The first 0.1 s after release grows more slowly, because the hand is still on the robot. We leave it out.

The encoders did not move during the falls (x stayed at 0). The gearbox holds the wheels to the body, so the whole robot rolls over like one rigid body and turns around the wheel's contact point, not around the axle. So this L is measured from the floor, not from the axle. That is the number the control needs. To split it into m, d and I we still need the scale and the pencil.

What it means for the control: a tilt grows e times every 96 ms and doubles every 67 ms. The motors need about 20 ms to start and have an 80 ms lag, which is the same order of time. So the loop has very little phase margin. Tests 14 to 18 confirmed it: the 6 to 8 Hz shake comes from the loop, not from gear play.

## Expected output

On the robot (serial or Wi-Fi), lying down and then balancing:

```
gains kp 3 ki 10 kd 0.07 rf 0.45 tp 0 mt 0.08 mk 0 ks 90 kr 55 kst 0.04 as 11 amin 0.6 av 0.15 kpos 18 kvel 16 kt -0.05 off 31 ramp 0.3 kh 0.1 vmax 0.5 max 500 gw 0.995 kw 0 dv 0.15 dacc 0.2 dff 1 ts 0.2 tw 0.5 tz 4 tcol 14 trow 7 bp -1.5 servo 1500 bl 5
t_ms,state,tilt,rate,speed,position,u,setpoint,heading_enc,heading,yaw_rate,turn,battery,charging,v_model,shake,kp_eff,tof
9677,0,84.75,-0.3,0.000,0.000,0,0.00,0.0,0.0,0.0,0.000,0,1,0.000,0.1,3.00,-2
```

State: 0 waiting, 1 balancing, 2 stopped.

In QEMU, with the simulated robot:

```
W (...) balance: no IMU or base (emulator?), using a simulated robot
I (...) balance: start
sim: drove 0.26 m, wall at 0.45 m
sim: done, balancing
```

The simulated robot gets an order to drive forward for 5 s at 0.1 m/s, which would be 0.45 m. A made-up wall stands 0.45 m ahead, and the robot stops about 0.20 m from it. The distance changes a little from run to run. Some seconds after `sim: done` it sways too far and a stop rule ends the run: the gains were set on the real robot, not on this model.

## Try next

- Stand up and lie down, after the bars: measure the rests on both sides, then the kick PWM for each side (now 700 on the front, 850 on the back). Try `kc` and `kf` for less overshoot after the catch. Try `lb` again: with the new rest it may not tip over. Decide if `kick` needs the update token, now that a command can start the robot.
- `up` and `au`: count how often the robot gets up over many rounds, on both sides and from the stuck poses. With 4 swings the robot passed near upright a few times: a catch there could stand it up with no kick.
- The learned balance point is saved (test 27), but nobody checked that a restart loads it. With the start from the hand's angle it matters little. Decide if it stays.
- Start from the hand's angle with the servo on top, and with a hold more than 3 degrees off, to find where the start fails.
- Push the robot hard, close to the 0.4 m/s stop, with the new position loop (`kpos` 18, `kvel` 16, no `kx` and `kv`). Test 23 only had soft pushes. To go back, use commit 17b83ac.
- The slow sway (about 1 degree, under 2 Hz) is most of the robot's movement, and it comes from the motors' dead band. `kw` cuts it but adds shake (tests 20 to 22). Find a way to get one without the other.
- Check `gw` again with more recordings: 0.995 was better in tests 20 and 21 and the same in test 22.
- Before test 23 the robot restarted once while it was handled (its clock went from 548 s back to 10 s). Nobody saw why. If it happens again, read the serial port to see if it was a crash or the watchdog.
- Check `av` with a fixed push: the same push with `av` 0.15 and with `av` 1 (which never holds `kp`). Test 35 only had pushes by hand. Read the stop reason after each fall.
- Check `as` 11 with another load and with a low battery. The carpet reads 8 to 9, so there is little room.
- The 6 to 9 Hz shake is still there. Looking ahead (`tp`, `mk`) made it worse, so the next idea goes the other way: less gain at those frequencies.
- Test pushes with a fixed push (a pendulum or a weight on a string), so two settings get the same push.
- `drive`, after test 36: repeat each order a few times, and try 0.25 m/s, turns at 90 degrees per second, a higher `dacc`, and the hard floor (test 36 was on the carpet only). Check `kh` 0.3 over a long run before it becomes the start value.
- A turn in place stays in the dead band. Try a least wheel speed for turns, like `kr` does for the balance.
- The distance sensor, after test 37: check the stop without the creep, measure the distance against a tape, and try dark, thin and low things. Then let the robot back away or turn when the way is closed, not only stop.
- Around a thing: do it more times, with things of other sizes, and on both sides. Look to the side with the narrow zone, so the corner of a thing does not count as still there. If it works the same way each time, make it one command (`detour`), with the questions to the person kept in.
- The explorer on the robot (see [The explorer on the robot](#the-explorer-on-the-robot)): run `calibrate wall`, a `goto` around a square and back to the mark, and a longer `explore`. Keep more room from things: once it came 9 cm close.
- `calibrate spin` gives `odo_head` to about 0.3% in QEMU (50 degrees after 30 turns) and 0.8% on the robot. Take the mean of some runs, and find what makes it change from run to run. Better: correct the heading while the robot explores, by fitting each new scan to the map.
- The explorer tool, after tests 38 to 40: check the `tof` stop with a box in the middle of the view. After a stall, do not move the goal into the thing that stopped the robot before. Decide if `tzr 16` becomes the start value, and check it at 0.2 m: there the view is about 10 cm wide and the robot is wider. Make the robot reach its goal, not stop 4 cm before it. Run `forward` to a wall and against a low thing the sensor does not see. Find how far the small zone sees, to give "nothing" a real distance. Set `look_sign` with a box on one side, and measure a scan against a tape.
- The sensor only looks forward. For all around, put it on the servo. The servo turns without end and does not say where it points, so the firmware must find that out first.
