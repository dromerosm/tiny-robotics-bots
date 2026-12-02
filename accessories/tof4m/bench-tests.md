# ToF4M bench tests

A set of tests for one Unit ToF4M on its own, not on the robot. The goal is a model of the sensor for the stand-in robot ([`sim_robot.py`](../../bala2-fire/evo-06-balance/tools/sim_robot.py)), made from measures, not from guesses.

Why: on 2026-11-16 the explorer's tools on the real robot did not match the stand-in.

- The stand-in gives the nearest thing in the sensor's cone. The real sensor seems to give what fills most of its zone: the edges of a box came out where the middle of the zone crossed them.
- With the narrow zone (4 x 4) the real sensor saw nothing of a dark box 0.64 m away. The stand-in sees anything up to 1 m with that zone.
- A guess (only the middle half of the cone counts) made the stand-in's end-to-end test fail. So the next model must come from data.

## The setup

- One spare controller with a Grove port A (StickS3, AtomS3 Lite or CoreS3 Lite) and the second ToF4M. Same driver as the robot (ST's Ultra Lite Driver setup, as in `tr_tof.c`).
- The sensor on a fixed stand, at the height of the sensor on the robot, and level. A board that turns on a pin, with a protractor under it, for the angle tests.
- A tape on the floor from the sensor, marked every 10 cm.
- Targets: a white card, plain cardboard (like the boxes), something black and matte (foam or cloth), something glossy, the two real boxes, a pole about 2 cm wide (a broom stick), and a cable on the floor.
- Note the light in the room for each test (daylight, lamp, dark). The sensor's ambient reading shows it too.

## The bench firmware

A small ESP-IDF project in this repo (for example `accessories/tof4m/bench`). For each measure it sends one CSV line over USB serial or UDP:

`t_ms, cols, rows, col, row, budget_ms, mode, status, mm, signal, ambient, spads`

- `status` is the sensor's range status, all of them, not only "good" (9). Today the robot throws away every measure that is not good, and that hides why a dark box gives nothing.
- `signal`, `ambient` and `spads` come from the driver's signal rate, ambient rate and number of active detectors. They say how sure a measure is.
- Commands set the zone (`cols rows col row`), the timing budget, the distance mode (short or long), and `n 100` takes 100 measures and stops.
- The computer side is a Python script that runs a test point by point: it says "put the target at 0.50 m, press Enter", takes 100 measures, and saves them with the point's numbers. Python standard library only, like the other tools.

## The tests

Each test fixes one part of the model. "Points" is how many places or angles, each with 100 measures. Unless a test says so, it runs with three zones: 4 x 4 (narrow), 8 x 4 (the 8 rows of `measure`) and 16 x 16 (wide).

| # | Test | How | What it gives the model | Points |
| --- | --- | --- | --- | --- |
| T1 | Distance and noise | White card, square to the sensor, from 0.10 to 2.00 m | Error and spread against distance, per zone | 20 x 3 zones |
| T2 | Dark and bright things | T1 again with cardboard, black and glossy | How far each one is seen, per zone; when the sensor says nothing | 4 x 10 x 3 zones |
| T3 | The edge of a thing | A card at 0.40 m, moved sideways across the view in 1 cm steps. Behind it: a wall at 0.80 m, then nothing | What the sensor gives when the zone sees two things: the near one, the far one, a mix, or nothing. This is the key test | 2 backgrounds x 30 x 3 zones |
| T4 | A thing at an angle | Cardboard at 0.50 m, turned from 0 to 80 degrees in steps of 10 | When a face at an angle stops being seen; error at an angle | 9 x 3 zones |
| T5 | Where the zone looks | The pole at 0.50 m, moved sideways in 1 cm steps, for each zone and for `trow` 2, 7 and 13 | The true width of each zone and where it points; checks `look_sign` | about 40 x 5 |
| T6 | Time | The card moved fast from 0.30 to 0.80 m (a hand), for budgets 33, 50 and 100 ms | How old a measure is when we read it (the explorer guesses 0.1 s, `scan_lag_s`) | 3 x 10 moves |
| T7 | The floor | The stand tilted down 0 to 12 degrees in steps of 2, floor free ahead | From which tilt the sensor sees the floor, and how far away. The robot leans 3 to 9 degrees while it balances | 7 |
| T8 | Thin and low things | The pole, the cable, a step 3 cm high, at 0.30 and 0.60 m | What the sensor misses, so the person knows what to look for | 3 x 2 x 3 zones |
| T9 | Light | T1 at 0.5, 1.0 and 1.5 m, with daylight and with the room dark | How much light changes the reach | 3 x 2 x 2 zones |

## The model

From the tests, the stand-in's sensor gets these numbers, each from one test:

- the noise of a measure against distance (T1),
- how far it sees each kind of thing, per zone (T2, T9),
- the rule for two things in one zone (T3),
- the angle past which a face is not seen (T4),
- the true width and aim of each zone (T5),
- the age of a measure (T6),
- when the floor shows up (T7),
- what it does not see (T8).

## How we know the model is good

1. Keep some points of each test out of the fit. The model must predict them: the distance within the noise of T1, and "seen" or "not seen" right in 9 of 10 cases.
2. Put the two boxes of 2026-11-16 in the stand-in, as they were. A `measure --profile` in the stand-in must look like the ones the robot recorded that day ([`data/`](data/), with the zone of 4 x 4 and of 8 rows): the box from -14 to +13 degrees, the box on the left at about 0.64 m from +37 degrees.
3. `explorer_test.py` must pass three runs in a row with the new model. Today it gives different results from run to run, with the old model too.

## Open points

- Which spare controller has a free port A and can hold the sensor on a stand.
- The height of the sensor on the robot, and its tilt, to copy them on the stand.
- The second ToF4M is the same model with the same address (0x29). On its own bus that does not matter.
