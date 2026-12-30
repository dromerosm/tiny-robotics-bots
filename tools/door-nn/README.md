# A tiny network that knows when the fridge door moves

The kitchen board, an M5Stack CoreS3 Lite, sticks to the fridge door. This tool teaches it to know when the door opens and when it closes, from the accelerometer alone. The gyroscope can stay off, which saves battery.

You record a few guided sessions on the board. The tool finds the moves in them, trains a small neural network, tests it on moves it has never seen, and writes the C header that the firmware uses.

> **The model in the repo today learned from synthetic data only.** A small physical model of a door made that data. The numbers below show that the pipeline works. They do not show how well it does on a real door.

| | |
| --- | --- |
| **Reads** | `.kdr` recordings from the board |
| **Writes** | `door_model.h` (the weights) and `door_nn_vectors.h` (data for the C test) |
| **Needs** | [uv](https://docs.astral.sh/uv/). It installs NumPy, PyTorch and Matplotlib the first time |

## Use

Run these from the root of the repo. Keep your recordings in `tools/door-nn/data/`, which git ignores.

### 1. Record

The firmware does this part: see the evo's README. The screen tells you what to do ("open the door now"), and the board saves what it feels. When the session ends, the board sends the recording to the [kitchen Worker](../../workers/kitchen), which keeps it in a private bucket. So you can record several sessions in a row without the computer.

Then bring them here:

```bash
uv run tools/door-nn/door_nn.py fetch --env path/to/kitchen.env --out tools/door-nn/data
```

The file in `--env` has two lines, `KITCHEN_URL=https://...` and `KITCHEN_TOKEN=...`: the same values as in the board's build. Without `--env`, the tool reads them from the environment. It only brings the recordings that are not in the folder yet, as `rec-<date>-<time>-<id>.kdr`, and it needs `curl` with HTTP/2. The token goes to curl on its standard input, not on the command line.

A board with no Worker keeps the last recording in memory. Take it with `curl -H "X-Token: <token>" http://cores3-lite.local/record -o session-1.kdr`.

A session is short: stand still, open the door, close it, 22 seconds in all. Record one each time you go to the fridge, on different days and with different people: 20 or more if you can. The things that must not count (a knock, another door, the board taken off) are not in a session, so they come from made-up sessions (`--extra`, see below).

### 2. Look at a recording

```bash
uv run tools/door-nn/door_nn.py inspect tools/door-nn/data/session-1.kdr --plot tools/door-nn/data/session-1.png
```

It lists each prompt and the bursts of motion after it. It marks the moves that it cannot use: no motion, more than one burst, or still moving at the next prompt.

### 3. Train

```bash
uv run tools/door-nn/door_nn.py train tools/door-nn/data/*.kdr --out tools/door-nn/data/model --install
```

It trains six designs, chooses one, tests it and writes the two headers and a `report.json` in the `--out` folder. With `--install` it also copies the headers to their places:

- `cores3-lite/evo-07-kitchen/main/door_model.h`
- `tests/host/door_nn_vectors.h`

Always install both together. The C test compares one with the other.

| Option | Default | What it does |
| --- | --- | --- |
| `--extra FILES` | none | More recordings that only train and never test. Use it to add synthetic sessions to a few real ones |
| `--only NAME` | all | Trains only these designs |
| `--epochs` | 20 | How many times it goes over the data |
| `--seed` | 1 | The same seed and the same files give the same model on the same computer |

### 4. Evaluate

```bash
uv run tools/door-nn/door_nn.py eval tools/door-nn/data/session-9.kdr --events
```

It runs the installed model over whole recordings, with the same logic as the C code. It reports the moves it found and missed, and the false events per hour. It warns you if the training used any of the files. `--pairs` also tries openings and closings 0.5 to 1.5 s apart, which it makes from single moves.

### Synthetic recordings

```bash
uv run tools/door-nn/door_nn.py synth --out tools/door-nn/data/synth --sessions 40
```

These only exist to test the pipeline. Each one has its own hinge distance, board angle and noise. `--no-moves` writes sessions where the door stays shut and only other things happen.

## How it works

1. **Gate.** Two averages follow the accelerometer, one slow and one fast. When they differ by more than 10 mg, something moves. The network only runs then, and for one second after.
2. **Upright check.** The board must hang on a door. If gravity points along z, or turns more than 25 degrees, somebody has the board in their hands. The detector then waits for 1.5 s at rest.
3. **Network.** Every 8 samples (160 ms) it looks at the last 2.56 s and says which move just ended: none, opening or closing.
4. **Decision.** Two runs in a row must give the same class 0.7 or more. The same event cannot come again for 2.5 s, unless the other one came in between.

Before the network, the code averages pairs of samples (25 Hz), subtracts the mean of the window, and turns the axes so that one points up. The angle of the board on the door then does not matter. The last step is `x / (|x| + 0.1)`, so a slow swing and a hard slam both fit.

### Labels

A prompt says what to do, not when it happened. The tool finds the largest burst after each prompt and uses its end as the time of the move. It skips the prompts where that is not clear.

A window never crosses from the training part to a held-out part. With six sessions or more, the tool holds out whole sessions. With fewer, it holds out blocks of four prompts in a row.

## The model

Three convolution layers (8, 16 and 16 channels) and one output layer, in float32.

| | |
| --- | --- |
| **Parameters** | 1,859 (7.3 KB of flash) |
| **Work** | 16,816 multiply-adds a run, at most 6.25 runs a second |
| **Memory** | 4,184 bytes for the whole detector |

## Results (synthetic data)

These are the six designs on the validation sessions: 287 moves in 0.96 hours, plus 134 moves in quick pairs. "Level" means that the axes are turned so one points up. "Raw" keeps the board's axes, and the training turns them at random. "Avg" takes the average over time before the output layer.

| Design | Parameters | Multiply-adds | Missed or wrong | False events | Same, in quick pairs |
| --- | --- | --- | --- | --- | --- |
| raw, 50 Hz, 2.6 s, avg | 1,619 | 36,800 | 43 | 2 | 25 and 1 |
| raw, 25 Hz, 2.6 s | 1,859 | 16,816 | 10 | 2 | 6 and 1 |
| level, 25 Hz, 2.6 s, avg | 1,619 | 16,576 | 16 | 4 | 12 and 1 |
| **level, 25 Hz, 2.6 s** | **1,859** | **16,816** | **7** | **3** | **4 and 1** |
| level, 25 Hz, 3.8 s | 2,051 | 27,120 | 5 | 4 | 3 and 0 |
| level, 50 Hz, 3.8 s | 2,627 | 58,032 | 7 | 4 | 7 and 1 |

The tool takes the cheapest design among those that chance could explain as equal to the best. The longer window made three errors fewer (12 against 15), but it costs 60 % more. The average over time loses the order of things, and it does worse. 50 Hz gave nothing over 25 Hz.

Then we ran the chosen model on data that did not train or choose it:

| Data | Moves found | False events |
| --- | --- | --- |
| Held-out test sessions, 0.96 h | 282 of 289 | 4 |
| 20 new sessions, 2.39 h | 694 of 708 | 21 |
| Quick pairs from those 20 sessions | 314 of 320 | 2 |
| Door always shut, 6.07 h of knocks, other doors and handling | none to find | 5, all "closing" after another door shut |

- On the 20 new sessions, openings had a precision of 0.943 and a recall of 0.972. Closings had 1.000 and 0.989.
- All 21 false events there were "opening" with the door already open: somebody moved it a little, or it bounced. The firmware can ignore an opening when it knows that the door is open.
- The event comes 0.30 s after the end of the move (median). 95 % come within 0.46 s.
- The C code and the NumPy code give the same events, and outputs within 0.000001.

## Limits

- No real door has tested it yet. Real seals, hands and fridges will differ from the physical model.
- Very slow moves are hard to see. When the motion stayed under 30 mg, it found 4 of 9.
- It reports moves, not the state of the door. If it misses a closing, the firmware must find out in another way, for example with a time limit.
- It reports nothing for the first 3.8 s after a start, or while the board is not upright.
- A move that starts before the board has rested for 1.5 s on the door does not count.
- After a gap in the samples, call `door_nn_init` again.

## The recording format

A `.kdr` file is little-endian:

| Part | Content |
| --- | --- |
| Header, 16 bytes | `KDR1`, `uint16` rate in Hz (50), `uint16` number of events, `uint32` number of samples, `uint32` 0 |
| Samples, 6 bytes each | `int16` x, y, z. 4096 is 1 g. z points out of the screen |
| Events, 8 bytes each | `uint32` sample index, `uint8` kind, 3 bytes of 0 |

| Kind | Prompt |
| --- | --- |
| 1 | Open the door now |
| 2 | Close the door now |
| 3 | Do nothing |
| 4 | Knock on the door |
| 5 | Shut another door or drawer |
| 6 | Take the board off and put it back |
| 7 | End of the session |

The board shows the prompts about 6 s apart. After a prompt 1 or 2, make the move once, before the next prompt.

## Files

| File | What it has |
| --- | --- |
| `door_nn.py` | The commands, the training and the scores |
| `detector.py` | The detector in NumPy, and the reader and writer of `door_model.h` |
| `kdr.py` | The recording format, and the search for moves |
| `synth.py` | The synthetic door |

`detector.py` and `cores3-lite/evo-07-kitchen/main/door_nn.c` have the same logic and the same constants. Change both.

If you add a larger design, the C code may stop the build with "raise DOOR_NN_WORK". Raise that number in `door_nn.h`. The two 50 Hz designs need it (496 for the first, 752 for the last).

## Tests

```bash
uv run --with pytest --with numpy --with torch pytest tools/door-nn
```

They make their own recordings. With a C compiler, they also build `door_nn.c` with each of the six designs and compare it with NumPy.

The C test runs with the other host tests, and needs no Python:

```bash
cc -std=gnu17 -Wall -Wextra -Werror -O2 tests/host/test_door_nn.c cores3-lite/evo-07-kitchen/main/door_nn.c -lm -o .tools/test_door_nn && .tools/test_door_nn
```
