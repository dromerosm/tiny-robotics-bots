"""Recordings of the kitchen board's accelerometer: the .kdr file, and where the moves are.

The prompts in a recording say what the person was asked to do, not when they
did it. find_bursts() looks for the motion after each prompt, and label() turns
that into the exact times the training uses.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

RATE = 50
LSB_PER_G = 4096
MAGIC = b"KDR1"
HEADER = struct.Struct("<4sHHII")
EVENT = struct.Struct("<IB3x")

OPEN, CLOSE, NOTHING, KNOCK, OTHER, TAKE_OFF, END = range(1, 8)
KIND_NAMES = {OPEN: "open", CLOSE: "close", NOTHING: "nothing", KNOCK: "knock",
              OTHER: "other door", TAKE_OFF: "take off", END: "end"}
CLASSES = ["none", "opening", "closing"]

BURST_G = 0.015     # motion above this, after a 0.1 s average, is a burst
MERGE_GAP = 40      # bursts closer than this (0.8 s) are one move: push, coast, slam
MAIN_RATIO = 4.0    # the main burst must have this many times the energy of the next one
EDGE = 25           # samples at each end of an interval used to find the resting value


@dataclass
class Recording:
    name: str
    samples: np.ndarray                                     # (n, 3) int16
    events: list[tuple[int, int]] = field(default_factory=list)  # (sample index, kind)
    rate: int = RATE


@dataclass
class Burst:
    start: int      # first sample of the motion
    end: int        # last sample of the motion
    energy: float
    peak: float     # in g
    core_end: int = -1  # 95 % of the motion is over; after it, maybe only a small wobble


@dataclass
class Interval:
    """The time from one prompt to the next."""
    start: int
    end: int                    # one past the last sample
    kind: int
    bursts: list[Burst]
    move: Burst | None = None   # the door's move, when it is clear which burst it is
    problem: str = ""           # why there is no move after an open or close prompt

    @property
    def label(self) -> int:
        return self.kind if self.kind in (OPEN, CLOSE) else 0


def write(path: Path, rec: Recording) -> None:
    samples = np.asarray(rec.samples, "<i2")
    if samples.ndim != 2 or samples.shape[1] != 3:
        raise ValueError("samples must have 3 columns")
    with open(path, "wb") as f:
        f.write(HEADER.pack(MAGIC, rec.rate, len(rec.events), len(samples), 0))
        f.write(samples.tobytes())
        for index, kind in rec.events:
            f.write(EVENT.pack(index, kind))


def read(path: Path) -> Recording:
    data = Path(path).read_bytes()
    if len(data) < HEADER.size:
        raise ValueError(f"{path}: too short for a header")
    magic, rate, n_events, n_samples, _ = HEADER.unpack_from(data)
    if magic != MAGIC:
        raise ValueError(f"{path}: not a KDR1 file")
    if rate != RATE:
        raise ValueError(f"{path}: {rate} Hz, but the model needs {RATE} Hz")
    events_at = HEADER.size + n_samples * 6
    if len(data) != events_at + n_events * EVENT.size:
        raise ValueError(f"{path}: {len(data)} bytes, expected "
                         f"{events_at + n_events * EVENT.size}. The file is cut or damaged")
    samples = np.frombuffer(data, "<i2", n_samples * 3, HEADER.size).reshape(-1, 3)
    events = [EVENT.unpack_from(data, events_at + i * EVENT.size) for i in range(n_events)]
    last = 0
    for index, kind in events:
        if index < last or index > n_samples or kind not in KIND_NAMES:
            raise ValueError(f"{path}: bad event (sample {index}, kind {kind})")
        last = index
    return Recording(Path(path).stem, samples.astype(np.int16), events, rate)


def motion(samples: np.ndarray) -> np.ndarray:
    """How far each sample is from rest, in g, after a 0.1 s average."""
    g = np.asarray(samples, float) / LSB_PER_G
    # At rest: the quieter end of the interval. A person rarely moves the door
    # both right at the prompt and right before the next one.
    ends = [g[:EDGE], g[-EDGE:]]
    rest = min(ends, key=lambda part: part.std(axis=0).sum()).mean(axis=0)
    kernel = np.ones(5) / 5
    padded = np.pad(g - rest, ((2, 2), (0, 0)), mode="edge")
    smooth = np.stack([np.convolve(padded[:, i], kernel, "valid") for i in range(3)], axis=1)
    return np.linalg.norm(smooth, axis=1)


def find_bursts(samples: np.ndarray) -> list[Burst]:
    """The bursts of motion in one interval, in order. Indexes are from its start."""
    if len(samples) < 2 * EDGE:
        return []
    d = motion(samples)
    threshold = max(BURST_G, 4 * float(np.percentile(d, 20)))
    active = np.flatnonzero(d > threshold)
    if len(active) == 0:
        return []
    cuts = np.flatnonzero(np.diff(active) > MERGE_GAP)
    starts = np.concatenate([[active[0]], active[cuts + 1]])
    ends = np.concatenate([active[cuts], [active[-1]]])
    out = []
    for s, e in zip(starts, ends):
        part = d[s:e + 1]
        core = int(np.searchsorted(np.cumsum(part), 0.95 * part.sum()))
        out.append(Burst(int(s), int(e), float(np.sum(part ** 2)), float(part.max()),
                         int(s) + core))
    return out


def label(rec: Recording) -> list[Interval]:
    """The intervals of a recording, each with its bursts and its move."""
    out = []
    for i, (start, kind) in enumerate(rec.events):
        end = rec.events[i + 1][0] if i + 1 < len(rec.events) else len(rec.samples)
        if kind == END or end <= start:
            continue
        found = [Burst(b.start + start, b.end + start, b.energy, b.peak, b.core_end + start)
                 for b in find_bursts(rec.samples[start:end])]
        interval = Interval(start, end, kind, found)
        if interval.label:
            by_energy = sorted(found, key=lambda b: -b.energy)
            if not found:
                interval.problem = "no burst"
            elif len(found) > 1 and by_energy[0].energy < MAIN_RATIO * by_energy[1].energy:
                interval.problem = "more than one burst"
            elif by_energy[0].end >= end - 3:
                interval.problem = "still moving at the next prompt"
            else:
                interval.move = by_energy[0]
        out.append(interval)
    return out
