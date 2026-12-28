"""The streaming detector, the same logic as door_nn.c, and the model's file (door_model.h).

Change one side and you must change the other: tests/host/test_door_nn.c and
test_door_nn.py compare them.

The gate and the "upright" check use whole numbers only, so both sides decide
to run the model at exactly the same samples. Only the model uses floats.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

import numpy as np

import kdr

# --- The same numbers are in door_nn.c ---
RING = 192              # samples kept: the longest window a model can have
SLOW_SHIFT = 6          # gravity: follows with a time constant of 64 samples, 1.3 s
MOVED_SHIFT = 4         # gravity while the board is not upright: catch up fast, 0.3 s
FAST_SHIFT = 3          # motion: 8 samples, 0.16 s
GATE_LSB = 41           # 10 mg between the two: there is motion
HOLD = 50               # keep looking for 1 s after the last motion
EVERY = 8               # run the model every 8 samples while there is motion
SETTLE = 75             # 1.5 s at rest: the place where the board is now is its place
FLAT_PCT = 25           # gravity on z: more than 25 % of its square (30 degrees of lean)
TURN_PCT = 82           # cos(25 degrees) squared, in percent: gravity turned more than that
STREAK = 2              # runs in a row that must agree
REARM = 0.3             # the class must fall under this before it can count again
QUIET = 35              # 0.7 s between two events
REPEAT = 125            # 2.5 s before the same event again, unless the other one came between
SQUASH = 0.1            # x / (|x| + 0.1): a slow swing and a hard slam both fit


@dataclass(frozen=True)
class Config:
    """The shape of a model."""
    name: str
    frame: bool = True          # turn the axes so gravity is one of them
    decim: int = 2              # 2: average pairs, 25 Hz
    n_in: int = 64              # samples in, after that
    gap: bool = False           # average over time before the output layer
    channels: tuple[int, ...] = (8, 16, 16)
    kernels: tuple[int, ...] = (5, 5, 3)
    strides: tuple[int, ...] = (2, 2, 2)
    threshold: float = 0.7

    @property
    def span(self) -> int:
        return self.n_in * self.decim

    def lengths(self) -> list[int]:
        out = [self.n_in]
        for k, s in zip(self.kernels, self.strides):
            out.append((out[-1] - k) // s + 1)
        return out

    def shapes(self) -> dict[str, tuple[int, ...]]:
        shapes, before = {}, 3
        for i, (c, k) in enumerate(zip(self.channels, self.kernels), 1):
            shapes[f"w{i}"], shapes[f"b{i}"] = (c, before, k), (c,)
            before = c
        shapes["wo"] = (3, before if self.gap else before * self.lengths()[-1])
        shapes["bo"] = (3,)
        return shapes

    def parameters(self) -> int:
        return sum(int(np.prod(s)) for s in self.shapes().values())

    def multiply_adds(self) -> int:
        shapes, lengths = self.shapes(), self.lengths()
        return (sum(int(np.prod(shapes[f"w{i}"])) * lengths[i]
                    for i in range(1, len(self.channels) + 1)) + int(np.prod(shapes["wo"])))


@dataclass
class Model:
    config: Config
    weights: dict[str, np.ndarray]

    def logits(self, x: np.ndarray) -> np.ndarray:
        """(n, 3, n_in) features -> (n, 3) outputs, before the softmax."""
        cfg = self.config
        for i, (k, s) in enumerate(zip(cfg.kernels, cfg.strides), 1):
            view = np.lib.stride_tricks.sliding_window_view(x, k, axis=2)[:, :, ::s]
            x = np.einsum("oik,nitk->not", self.weights[f"w{i}"], view, optimize=True)
            x = np.maximum(x + self.weights[f"b{i}"][None, :, None], 0)
        x = x.mean(axis=2) if cfg.gap else x.reshape(len(x), -1)
        return x @ self.weights["wo"].T + self.weights["bo"]

    def probabilities(self, windows: np.ndarray) -> np.ndarray:
        """(n, span, 3) raw samples -> (n, 3) probabilities of none, opening and closing."""
        out = [softmax(self.logits(squash(features(part, self.config))))
               for part in np.array_split(windows, len(windows) // 4096 + 1) if len(part)]
        return np.concatenate(out) if out else np.zeros((0, 3), np.float32)


def softmax(x: np.ndarray) -> np.ndarray:
    e = np.exp(x - x.max(axis=1, keepdims=True))
    return e / e.sum(axis=1, keepdims=True)


def features(windows: np.ndarray, cfg: Config) -> np.ndarray:
    """(n, span, 3) raw samples -> (n, 3, n_in) in g, without gravity.

    With cfg.frame the three are: level in the door's plane, up, and out of the door.
    """
    x = windows.astype(np.int32)
    x = x.reshape(len(x), cfg.n_in, cfg.decim, 3).sum(axis=2)
    unit = np.float32(1.0 / (cfg.decim * kdr.LSB_PER_G))
    mean = x.sum(axis=1).astype(np.float32) * unit / np.float32(cfg.n_in)
    d = x.astype(np.float32) * unit - mean[:, None, :]
    if cfg.frame:
        size = np.sqrt(mean[:, 0] ** 2 + mean[:, 1] ** 2)
        ok = size > 0.1
        gx = np.where(ok, mean[:, 0] / np.where(ok, size, 1), np.float32(1))[:, None]
        gy = np.where(ok, mean[:, 1] / np.where(ok, size, 1), np.float32(0))[:, None]
        dx, dy = d[:, :, 0], d[:, :, 1]
        d = np.stack([dy * gx - dx * gy, dx * gx + dy * gy, d[:, :, 2]], axis=2)
    return d.transpose(0, 2, 1).astype(np.float32)


def squash(x):
    """Works on numpy arrays and on torch tensors."""
    return x / (abs(x) + SQUASH)


def windows_at(samples: np.ndarray, ends: np.ndarray, span: int) -> np.ndarray:
    """The windows whose last sample is at each of `ends`."""
    if len(ends) == 0:
        return np.zeros((0, span, 3), np.int16)
    return samples[np.asarray(ends)[:, None] + np.arange(-span + 1, 1)]


@dataclass
class Gate:
    """For each sample: is the detector awake, and is the board upright on a door."""
    awake: np.ndarray
    upright: np.ndarray

    def runs(self) -> np.ndarray:
        """The samples at which the detector runs the model."""
        i = np.arange(len(self.awake))
        return np.flatnonzero(self.awake & self.upright & ((i + 1) % EVERY == 0) & (i + 1 >= RING))


def gate(samples: np.ndarray) -> Gate:
    n = len(samples)
    awake, upright = np.zeros(n, bool), np.zeros(n, bool)
    slow = fast = None
    hold, still, is_up, ref = 0, 0, False, None
    for i, (x, y, z) in enumerate(samples.tolist()):
        if slow is None:
            slow = [x << 8, y << 8, z << 8]
            fast = list(slow)
        moved = 0
        follow = SLOW_SHIFT if is_up else MOVED_SHIFT
        for k, v in enumerate((x, y, z)):
            v <<= 8
            slow[k] += (v - slow[k]) >> follow
            fast[k] += (v - fast[k]) >> FAST_SHIFT
            d = (fast[k] - slow[k]) >> 8
            moved += d * d
        if moved > GATE_LSB * GATE_LSB:
            hold, still = HOLD, 0
        else:
            hold = max(0, hold - 1)
            still = min(SETTLE, still + 1)
        g = [v >> 10 for v in slow]
        size = g[0] * g[0] + g[1] * g[1] + g[2] * g[2]
        flat = g[2] * g[2] * 100 > size * FLAT_PCT
        if flat:
            is_up = False
        elif still >= SETTLE:
            is_up, ref = True, g
        elif is_up:
            dot = g[0] * ref[0] + g[1] * ref[1] + g[2] * ref[2]
            ref2 = ref[0] * ref[0] + ref[1] * ref[1] + ref[2] * ref[2]
            if dot <= 0 or dot * dot * 100 < size * ref2 * TURN_PCT:
                is_up = False
        awake[i], upright[i] = hold > 0, is_up
    return Gate(awake, upright)


@dataclass
class Result:
    runs: np.ndarray                    # the samples at which the model ran
    probabilities: np.ndarray           # what it said, (runs, 3)
    events: list[tuple[int, int, float]] = field(default_factory=list)  # (sample, class, score)


def decide(g: Gate, runs: np.ndarray, p: np.ndarray, threshold: float) -> list:
    """From the model's outputs to events, one for each move."""
    events = []
    streak, armed = [0, 0, 0], [True, True, True]
    last, last_class = -REPEAT, 0
    before = None
    for i, row in zip(runs.tolist(), p):
        # The detector starts fresh after it slept, or when the board was moved.
        if before is not None and i - before > EVERY:
            streak, armed = [0, 0, 0], [True, True, True]
        before = i
        for c in (1, 2):
            streak[c] = streak[c] + 1 if row[c] >= threshold else 0
            if row[c] < REARM:
                armed[c] = True
        for c in (1, 2):
            wait = REPEAT if c == last_class else QUIET
            if streak[c] >= STREAK and armed[c] and i - last >= wait:
                events.append((i, c, float(row[c])))
                armed[c] = False
                last, last_class = i, c
    return events


def detect(samples: np.ndarray, model: Model, g: Gate | None = None) -> Result:
    """What the board would report for this stream."""
    g = g or gate(samples)
    runs = g.runs()
    p = model.probabilities(windows_at(samples, runs, model.config.span))
    return Result(runs, p, decide(g, runs, p, model.config.threshold))


# --- door_model.h ---

HEADER_TOP = """// clang-format off
// door_model: the weights for door_nn.c. Made by tools/door-nn/door_nn.py train; do not edit.
//
"""


def to_header(model: Model, notes: list[str]) -> str:
    cfg = model.config
    lines = [HEADER_TOP + "\n".join(f"// {n}".rstrip() for n in notes), "#pragma once", "",
             f'#define DOOR_MODEL_NAME "{cfg.name}"',
             f"#define DOOR_MODEL_FRAME {int(cfg.frame)}",
             f"#define DOOR_MODEL_DECIM {cfg.decim}",
             f"#define DOOR_MODEL_IN {cfg.n_in}",
             f"#define DOOR_MODEL_GAP {int(cfg.gap)}",
             f"#define DOOR_MODEL_THRESHOLD {cfg.threshold:g}f"]
    for i, (c, k, s, n) in enumerate(zip(cfg.channels, cfg.kernels, cfg.strides,
                                         cfg.lengths()[1:]), 1):
        lines += [f"#define DOOR_MODEL_C{i} {c}", f"#define DOOR_MODEL_K{i} {k}",
                  f"#define DOOR_MODEL_S{i} {s}", f"#define DOOR_MODEL_L{i} {n}"]
    for name, shape in cfg.shapes().items():
        values = [c_float(v) for v in model.weights[name].reshape(-1)]
        lines += ["", f"// {' x '.join(map(str, shape))}",
                  f"static const float door_model_{name}[{len(values)}] = {{"]
        lines += ["    " + ", ".join(values[i:i + 8]) + "," for i in range(0, len(values), 8)]
        lines.append("};")
    return "\n".join(lines) + "\n"


def c_float(v) -> str:
    """Nine digits give the same float back."""
    s = f"{float(np.float32(v)):.9g}"
    return (s if "." in s or "e" in s else s + ".0") + "f"


def from_header(text: str) -> Model:
    d = dict(re.findall(r"#define DOOR_MODEL_(\w+) (\S+)", text))
    if "IN" not in d:
        raise ValueError("this is not a door_model.h")
    layers = range(1, 4)
    cfg = Config(name=d["NAME"].strip('"'), frame=d["FRAME"] == "1", decim=int(d["DECIM"]),
                 n_in=int(d["IN"]), gap=d["GAP"] == "1",
                 channels=tuple(int(d[f"C{i}"]) for i in layers),
                 kernels=tuple(int(d[f"K{i}"]) for i in layers),
                 strides=tuple(int(d[f"S{i}"]) for i in layers),
                 threshold=float(d["THRESHOLD"].rstrip("f")))
    arrays = {name: np.array([float(v.strip().rstrip("f")) for v in body.split(",") if v.strip()],
                             np.float32)
              for name, body in re.findall(r"float door_model_(\w+)\[\d+\] = \{(.*?)\};", text, re.S)}
    weights = {name: arrays[name].reshape(shape) for name, shape in cfg.shapes().items()}
    return Model(cfg, weights)
