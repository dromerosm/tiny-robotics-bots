# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "numpy>=2",
#   "torch>=2.6",
#   "matplotlib>=3.9",
# ]
# ///
"""Teach the kitchen board to know when the fridge door opens and closes, from its accelerometer.

    uv run door_nn.py fetch --env path/to/kitchen.env --out data
    uv run door_nn.py synth --out data/synth --sessions 40
    uv run door_nn.py inspect data/session-1.kdr --plot data/session-1.png
    uv run door_nn.py train data/*.kdr --out data/model --install
    uv run door_nn.py eval data/session-9.kdr

See README.md.
"""

from __future__ import annotations

import argparse
import datetime
import json
import sys
import textwrap
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

import cloud
import detector as det
import kdr
import synth

ROOT = Path(__file__).resolve().parents[2]
MODEL_H = ROOT / "cores3-lite/evo-07-kitchen/main/door_model.h"
VECTORS_H = ROOT / "tests/host/door_nn_vectors.h"
SYNTHETIC_NOTE = "SYNTHETIC data, from a physical model. It says nothing yet about a real door."

TRAIN, VAL, TEST = 0, 1, 2
SPLITS = ["train", "validation", "test"]
BLOCK = 4               # with few sessions, this many intervals in a row stay together

# When the model should say "a move just ended", in samples after the end of the burst.
SURE_FROM, SURE_TO = 5, 36
UNSURE_FROM, UNSURE_TO = -15, 60
MATCH = 75              # an event up to 1.5 s after the end of a move belongs to it

CANDIDATES = [
    det.Config("raw-50hz-2.6s-avg", frame=False, decim=1, n_in=128, gap=True),
    det.Config("raw-25hz-2.6s", frame=False, n_in=64),
    det.Config("level-25hz-2.6s-avg", n_in=64, gap=True),
    det.Config("level-25hz-2.6s", n_in=64),
    det.Config("level-25hz-3.8s", n_in=96),
    det.Config("level-50hz-3.8s", decim=1, n_in=192),
]


# --- Data: streams with labels and splits ---

@dataclass
class Stream:
    """Samples in a row, with the intervals in them and the split of each interval."""
    name: str
    samples: np.ndarray
    intervals: list[kdr.Interval]
    splits: list[int]
    _gate: det.Gate | None = field(default=None, repr=False)

    @property
    def gate(self) -> det.Gate:
        if self._gate is None:
            self._gate = det.gate(self.samples)
        return self._gate


def assign_splits(sessions: list[list[kdr.Interval]], seed: int) -> list[list[int]]:
    """A split for each interval: whole sessions when there are 6 or more, else blocks in a row."""
    rng = np.random.default_rng(seed)
    if len(sessions) >= 6:
        held = max(1, round(0.2 * len(sessions)))
        order = rng.permutation(len(sessions))
        of = {int(s): TEST if i < held else VAL if i < 2 * held else TRAIN
              for i, s in enumerate(order)}
        return [[of[i]] * len(s) for i, s in enumerate(sessions)]
    blocks = [(i, b) for i, s in enumerate(sessions) for b in range(-(-len(s) // BLOCK))]
    held = max(1, round(0.2 * len(blocks)))
    order = rng.permutation(len(blocks))
    of = {blocks[int(b)]: TEST if i < held else VAL if i < 2 * held else TRAIN
          for i, b in enumerate(order)}
    return [[of[(i, k // BLOCK)] for k in range(len(s))] for i, s in enumerate(sessions)]


def rest_before(rec_samples: np.ndarray, iv: kdr.Interval) -> np.ndarray:
    """The still samples between the prompt and the first motion."""
    end = iv.bursts[0].start - 5 if iv.bursts else iv.end
    return rec_samples[iv.start:end]


def lead_in(rest: np.ndarray, rng) -> np.ndarray:
    """Four and a half seconds of a still board, from samples of a still board."""
    return rest[rng.integers(0, len(rest), 225)]


def splice_pairs(stream: Stream, rng, share=0.6) -> list[Stream]:
    """An opening and a closing (or the reverse) 0.5 to 1.5 s apart, from one session.

    The prompts of a session are seconds apart, so it has no quick pairs. Both
    moves come from the same split, so nothing held out leaks into the training.
    """
    out = []
    for split in (TRAIN, VAL, TEST):
        moves = [iv for iv, s in zip(stream.intervals, stream.splits)
                 if s == split and iv.move and len(rest_before(stream.samples, iv)) >= 15]
        by = {c: [iv for iv in moves if iv.label == c] for c in (1, 2)}
        if not by[1] or not by[2]:
            continue
        for _ in range(int(np.ceil(share * min(len(by[1]), len(by[2]))))):
            first = int(rng.choice([1, 2], p=[0.7, 0.3]))
            a = by[first][rng.integers(len(by[first]))]
            b = by[3 - first][rng.integers(len(by[3 - first]))]
            rest_a, rest_b = rest_before(stream.samples, a), rest_before(stream.samples, b)
            if np.abs(np.median(rest_a, 0) - np.median(rest_b, 0)).max() > 0.05 * kdr.LSB_PER_G:
                continue        # the board was moved between the two
            gap = int(rng.integers(25, 76))
            lead = lead_in(rest_a, rng)
            tail = min(gap // 2, a.end - 1 - a.move.end)
            before = min(gap - tail, b.move.start - b.start)
            head = stream.samples[a.move.start - 3:a.move.end + 1 + tail]
            rest = stream.samples[b.move.start - before:b.end]
            s1 = len(lead) + 3
            e1 = s1 + a.move.end - a.move.start
            cut = len(lead) + len(head)
            s2 = cut + before
            e2 = s2 + b.move.end - b.move.start
            samples = np.concatenate([lead, head, rest])
            m1 = kdr.Burst(s1, e1, a.move.energy, a.move.peak, s1 + a.move.core_end - a.move.start)
            m2 = kdr.Burst(s2, e2, b.move.energy, b.move.peak, s2 + b.move.core_end - b.move.start)
            out.append(Stream(f"{stream.name}+pair", samples,
                              [kdr.Interval(0, cut, a.kind, [m1], m1),
                               kdr.Interval(cut, len(samples), b.kind, [m2], m2)],
                              [split, split]))
    return out


def targets(stream: Stream) -> np.ndarray:
    """What the model should say at each sample: 0, 1, 2, or -1 for "not clear, do not use"."""
    n = len(stream.samples)
    t = np.full(n, -1)
    for iv in stream.intervals:
        t[iv.start:iv.end] = 0
    for iv in stream.intervals:
        if iv.label and not iv.move:
            t[iv.start:iv.end + UNSURE_TO] = -1
    for iv in stream.intervals:
        if iv.move:
            e = iv.move.end
            t[iv.move.core_end + UNSURE_FROM:e + UNSURE_TO] = -1
            t[e + SURE_FROM:e + SURE_TO] = iv.label
    return t


def split_of_window(stream: Stream) -> np.ndarray:
    """The split of the window that ends at each sample; -1 when it touches two splits."""
    s = np.full(len(stream.samples), -1)
    for iv, split in zip(stream.intervals, stream.splits):
        s[iv.start:iv.end] = split
    changes = np.concatenate([[True], s[1:] != s[:-1]])
    since = np.arange(len(s)) - np.maximum.accumulate(np.where(changes, np.arange(len(s)), 0))
    return np.where(since >= det.RING - 1, s, -1)


def window_ends(stream: Stream, split: int, step: int) -> tuple[np.ndarray, np.ndarray]:
    """The ends of the usable windows of one split, and their targets.

    Only while the detector is awake: the model never sees the rest.
    """
    t = targets(stream)
    ok = stream.gate.awake & (t >= 0) & (split_of_window(stream) == split)
    ends = np.flatnonzero(ok)
    ends = ends[ends % step == 0]
    return ends, t[ends]


# --- Scores, on events ---

@dataclass
class Score:
    confusion: np.ndarray = field(default_factory=lambda: np.zeros((3, 3), int))
    extra: int = 0              # events besides the one of a move
    no_burst: int = 0           # prompts with no motion we can see; also counted as moves
    unclear: int = 0            # prompts where the move is not clear
    seconds: float = 0.0
    false_by_kind: dict = field(default_factory=dict)
    delays: list = field(default_factory=list)  # samples from the end of the move to the event

    def add(self, other: "Score"):
        self.confusion = self.confusion + other.confusion
        self.extra += other.extra
        self.no_burst += other.no_burst
        self.unclear += other.unclear
        self.seconds += other.seconds
        self.delays += other.delays
        for k, v in other.false_by_kind.items():
            self.false_by_kind[k] = self.false_by_kind.get(k, 0) + v

    @property
    def moves(self) -> int:
        return int(self.confusion[1:].sum())

    @property
    def found(self) -> int:
        return int(self.confusion[1, 1] + self.confusion[2, 2])

    @property
    def false(self) -> int:
        """Every event that is not the right one for a move."""
        return int(self.confusion[0, 1:].sum() + self.confusion[1, 2] + self.confusion[2, 1]
                   + self.extra)

    @property
    def errors(self) -> int:
        return self.moves - self.found + self.false

    def per_class(self) -> dict:
        out = {}
        for c in (1, 2):
            right = int(self.confusion[c, c])
            said = int(self.confusion[:, c].sum()) + self.false_by_kind.get(f"extra {c}", 0)
            true = int(self.confusion[c].sum())
            out[kdr.CLASSES[c]] = {"precision": right / said if said else None,
                                   "recall": right / true if true else None, "events": true}
        return out

    def summary(self) -> str:
        rate = f"{self.false / self.seconds * 3600:.1f}/h" if self.seconds else "-"
        return (f"{self.found}/{self.moves} moves found, {self.moves - self.found} missed or "
                f"wrong, {self.false} false events in {self.seconds / 3600:.2f} h ({rate})")

    def text(self) -> str:
        lines = [self.summary(), "",
                 "  what happened      said none   opening   closing"]
        for c, name in enumerate(["nothing (interval)", "opening", "closing"]):
            lines.append(f"  {name:<18}" + "".join(f"{v:>10}" for v in self.confusion[c]))
        lines.append("")
        for name, v in self.per_class().items():
            p, r = (f"{x:.3f}" if x is not None else "-" for x in (v["precision"], v["recall"]))
            lines.append(f"  {name}: precision {p}, recall {r} ({v['events']} events)")
        if self.extra:
            lines.append(f"  {self.extra} extra events around moves")
        if self.false_by_kind:
            kinds = ", ".join(f"{k}: {v}" for k, v in sorted(self.false_by_kind.items())
                              if not k.startswith("extra"))
            if kinds:
                lines.append(f"  false events by prompt: {kinds}")
        if self.no_burst or self.unclear:
            lines.append(f"  {self.no_burst} prompts with no motion to see and {self.unclear} "
                         "that are not clear; they count as moves")
        if self.delays:
            d = np.percentile(self.delays, [50, 95]) / kdr.RATE
            lines.append(f"  time from the end of a move to its event: median {d[0]:.2f} s, "
                         f"95 % under {d[1]:.2f} s")
        return "\n".join(lines)

    def as_dict(self) -> dict:
        return {"moves": self.moves, "found": self.found, "false": self.false,
                "hours": round(self.seconds / 3600, 3), "confusion": self.confusion.tolist(),
                "per_class": self.per_class(), "false_by_kind": self.false_by_kind}


def score(stream: Stream, events: list, split: int | None = None) -> Score:
    """Compares the detector's events with the intervals (of one split, or all of them)."""
    out = Score()
    left = list(events)
    chosen = [(iv, split is None or s == split)
              for iv, s in zip(stream.intervals, stream.splits)]
    # First the moves take their events, so a late one does not count against the next prompt.
    for iv, counts in chosen:
        if not iv.label:
            continue
        first, last = ((iv.move.start, iv.move.end + MATCH) if iv.move
                       else (iv.start, iv.end + MATCH // 2))
        near = [e for e in left if first <= e[0] <= last]
        right = [e for e in near if e[1] == iv.label]
        mine = right[0] if right else near[0] if near else None
        if mine:
            left.remove(mine)
        if counts:
            out.confusion[iv.label, mine[1] if mine else 0] += 1
            out.no_burst += iv.problem == "no burst"
            out.unclear += bool(iv.problem) and iv.problem != "no burst"
            if right and iv.move:
                out.delays.append(mine[0] - iv.move.end)
    for iv, counts in chosen:
        mine = [e for e in left if iv.start <= e[0] < iv.end]
        if not counts:
            continue
        out.seconds += (iv.end - iv.start) / kdr.RATE
        if not iv.label:
            out.confusion[0, mine[0][1] if mine else 0] += 1
            if mine:
                name = kdr.KIND_NAMES[iv.kind]
                out.false_by_kind[name] = out.false_by_kind.get(name, 0) + 1
            mine = mine[1:]
        out.extra += len(mine)
        for e in mine:
            key = f"extra {e[1]}"
            out.false_by_kind[key] = out.false_by_kind.get(key, 0) + 1
    return out


def score_all(streams: list[Stream], model: det.Model, split: int | None = None) -> Score:
    total = Score()
    for s in streams:
        if split is None or split in s.splits:
            total.add(score(s, det.detect(s.samples, model, s.gate).events, split))
    return total


# --- Training ---

def fit(cfg: det.Config, x: np.ndarray, y: np.ndarray, seed: int, epochs: int) -> det.Model:
    """Trains one candidate. x: features in g, (n, 3, n_in)."""
    import torch
    from torch import nn

    torch.manual_seed(seed)
    torch.set_num_threads(1)            # the same result on every run
    torch.use_deterministic_algorithms(True)

    layers, before = [], 3
    for c, k, s in zip(cfg.channels, cfg.kernels, cfg.strides):
        layers += [nn.Conv1d(before, c, k, s), nn.ReLU()]
        before = c
    convs = nn.Sequential(*layers)
    head = nn.Linear(cfg.shapes()["wo"][1], 3)

    def forward(v):
        v = convs(det.squash(v))
        return head(v.mean(dim=2) if cfg.gap else v.flatten(1))

    xt, yt = torch.from_numpy(x), torch.from_numpy(y).long()
    counts = np.bincount(y, minlength=3).clip(1)
    weight = torch.tensor(np.sqrt(counts.sum() / (3 * counts)), dtype=torch.float32)
    loss_of = nn.CrossEntropyLoss(weight=weight, label_smoothing=0.02)
    parameters = [*convs.parameters(), *head.parameters()]
    adam = torch.optim.AdamW(parameters, lr=3e-3, weight_decay=1e-3)
    batch = 256
    steps = epochs * max(1, -(-len(xt) // batch))
    plan = torch.optim.lr_scheduler.OneCycleLR(adam, 6e-3, total_steps=steps)
    for _ in range(epochs):
        order = torch.randperm(len(xt))
        for part in order.split(batch):
            v, n = xt[part], len(part)
            # The hinge can be on the other side: mirror the level axis.
            v = v * torch.cat([torch.randint(0, 2, (n, 1, 1)) * 2.0 - 1, torch.ones(n, 2, 1)], 1)
            if not cfg.frame:           # and the board can be stuck at any angle
                a = torch.rand(n, 1) * 2 * np.pi
                c, s = a.cos(), a.sin()
                v = torch.stack([c * v[:, 0] - s * v[:, 1], s * v[:, 0] + c * v[:, 1], v[:, 2]], 1)
            v = v * (0.7 + 0.7 * torch.rand(n, 1, 1)) + 0.001 * torch.randn_like(v)
            adam.zero_grad()
            loss_of(forward(v), yt[part]).backward()
            adam.step()
            plan.step()
    weights = {}
    conv_layers = [m for m in convs if isinstance(m, nn.Conv1d)]
    for i, m in enumerate(conv_layers, 1):
        weights[f"w{i}"], weights[f"b{i}"] = m.weight, m.bias
    weights["wo"], weights["bo"] = head.weight, head.bias
    return det.Model(cfg, {k: v.detach().numpy().astype(np.float32).copy()
                           for k, v in weights.items()})


def load(paths: list[Path]) -> tuple[list[kdr.Recording], list[bool]]:
    recs = [kdr.read(p) for p in paths]
    return recs, [is_synthetic(p) for p in paths]


def is_synthetic(path: Path) -> bool:
    """synth writes a .json next to each recording; its name says it too."""
    side = path.with_suffix(".json")
    if side.exists():
        return bool(json.loads(side.read_text()).get("synthetic"))
    return path.name.startswith("synth-")


def cmd_train(args) -> int:
    recs, fake = load(args.files)
    more, more_fake = load(args.extra)
    names = [r.name for r in recs + more]
    if len(set(names)) != len(names):
        print("two files have the same name", file=sys.stderr)
        return 1
    fake_note = SYNTHETIC_NOTE if all(fake + more_fake) else (
        "a mix of real and synthetic recordings" if any(fake + more_fake) else "real recordings")
    print(f"data: {len(recs)} sessions, {fake_note}")

    labelled = [kdr.label(r) for r in recs]
    splits = assign_splits(labelled, args.seed)
    streams = [Stream(r.name, r.samples, iv, sp) for r, iv, sp in zip(recs, labelled, splits)]
    for r in more:
        iv = kdr.label(r)
        streams.append(Stream(r.name, r.samples, iv, [TRAIN] * len(iv)))
    rng = np.random.default_rng(args.seed)
    pairs = [p for s in streams for p in splice_pairs(s, rng)]

    counts = {name: {k: 0 for k in kdr.CLASSES} for name in SPLITS}
    for s in streams:
        for iv, split in zip(s.intervals, s.splits):
            counts[SPLITS[split]][kdr.CLASSES[iv.label]] += 1
    how = "whole sessions" if len(recs) >= 6 else f"blocks of {BLOCK} intervals in a row"
    print(f"held out: {how}")
    for name, c in counts.items():
        print(f"  {name:<11}" + ", ".join(f"{v} {k}" for k, v in c.items()))
        if name != "train" and not (c["opening"] and c["closing"]):
            print(f"  warning: no openings or no closings in {name}; record more sessions")
    unusable = sum(bool(iv.problem) for s in streams for iv in s.intervals)
    print(f"  {unusable} moves are not clear and are not used to train; {len(pairs)} quick pairs "
          "made from single moves")

    ends = [(s, *window_ends(s, TRAIN, args.step)) for s in streams + pairs]
    y = np.concatenate([t for _, _, t in ends])
    if len(np.unique(y)) < 3:
        print("the training part needs openings, closings and nothing", file=sys.stderr)
        return 1
    print(f"  {len(y)} training windows: " + ", ".join(
        f"{int(n)} {c}" for n, c in zip(np.bincount(y, minlength=3), kdr.CLASSES)))

    chosen = [c for c in CANDIDATES if not args.only or c.name in args.only]
    results = []
    for cfg in chosen:
        x = np.concatenate([det.features(det.windows_at(s.samples, e, cfg.span), cfg)
                            for s, e, _ in ends if len(e)])
        model = fit(cfg, x, y, args.seed, args.epochs)
        val, val_pairs = score_all(streams, model, VAL), score_all(pairs, model, VAL)
        results.append((val.errors + val_pairs.errors, model, val, val_pairs))
        print(f"\n{cfg.name}: {cfg.parameters()} parameters, {cfg.multiply_adds()} multiply-adds")
        print(f"  validation: {val.summary()}")
        print(f"  validation, quick pairs: {val_pairs.summary()}", flush=True)
    # The cheapest one whose errors on the validation part are as few as the best one's, give
    # or take what chance does to a count (its square root).
    fewest = min(r[0] for r in results)
    good = [r for r in results if r[0] <= fewest + np.sqrt(fewest)]
    best = min(good, key=lambda r: (r[1].config.multiply_adds(), r[0]))[1]
    test, test_pairs = score_all(streams, best, TEST), score_all(pairs, best, TEST)
    print(f"\nchosen: {best.config.name}\n\ntest (never used to train or to choose): {test.text()}")
    print(f"\ntest, quick pairs: {test_pairs.text()}")

    cfg = best.config
    notes = [f"Trained on {datetime.date.today().isoformat()}. Data: {fake_note}",
             f"Model: {cfg.name}, {cfg.parameters()} parameters, {cfg.multiply_adds()} "
             "multiply-adds a run."]
    notes += textwrap.wrap("Files: " + ", ".join(r.name for r in recs) + ".", 96)
    if more:
        notes += textwrap.wrap("Files only used to train: " + ", ".join(r.name for r in more)
                               + ".", 96)
    notes += [f"Intervals in {k}: " + ", ".join(f"{n} {c}" for c, n in v.items()) + "."
              for k, v in counts.items()]
    notes += [f"Held out ({how}), test part: {test.summary()}."]
    for name, v in test.per_class().items():
        if v["precision"] is not None and v["recall"] is not None:
            notes.append(f"  {name}: precision {v['precision']:.3f}, recall {v['recall']:.3f}")
    notes += [f"Quick pairs, test part: {test_pairs.summary()}."]
    args.out.mkdir(parents=True, exist_ok=True)
    header = det.to_header(best, notes)
    # What we test and ship is what the header says, not what is in memory.
    model = det.from_header(header)
    vectors = vectors_header(vector_streams(streams, pairs, model, rng), model, fake_note)
    (args.out / "door_model.h").write_text(header)
    (args.out / "door_nn_vectors.h").write_text(vectors)
    (args.out / "report.json").write_text(json.dumps({
        "data": fake_note, "seed": args.seed, "chosen": cfg.name, "held_out": how,
        "intervals": counts, "test": test.as_dict(), "test_pairs": test_pairs.as_dict(),
        "candidates": [{"name": m.config.name, "parameters": m.config.parameters(),
                        "multiply_adds": m.config.multiply_adds(), "validation": v.as_dict(),
                        "validation_pairs": p.as_dict()} for _, m, v, p in results],
    }, indent=2) + "\n")
    print(f"\nwrote door_model.h, door_nn_vectors.h and report.json in {args.out}")
    if args.install:
        MODEL_H.write_text(header)
        VECTORS_H.write_text(vectors)
        print(f"installed {MODEL_H.relative_to(ROOT)} and {VECTORS_H.relative_to(ROOT)}")
    else:
        print("run it with --install to copy the two headers into the evo and the host tests")
    return 0


# --- Test vectors for the C code ---

def vector_streams(streams, pairs, model, rng) -> list[tuple[str, np.ndarray]]:
    """A few short streams from the test part: one for each kind of prompt, and quick pairs."""
    out = []
    for kind in (kdr.OPEN, kdr.CLOSE, kdr.KNOCK, kdr.OTHER, kdr.TAKE_OFF):
        picks = []
        for s in streams:
            for iv, split in zip(s.intervals, s.splits):
                rest = rest_before(s.samples, iv)
                if split != TEST or iv.kind != kind or not iv.bursts or len(rest) < 15:
                    continue
                part = np.concatenate([lead_in(rest, rng), s.samples[iv.start:iv.end]])
                picks.append(part)
        # One where the model is right, so the C test also shows real events.
        want = [kind] if kind in (kdr.OPEN, kdr.CLOSE) else []
        good = [p for p in picks[:40] if [e[1] for e in det.detect(p, model).events] == want]
        if picks:
            out.append((kdr.KIND_NAMES[kind], (good or picks)[0]))
    for want in ([1, 2], [2, 1]):
        for p in pairs:
            if p.splits[0] == TEST and [iv.label for iv in p.intervals] == want \
                    and [e[1] for e in det.detect(p.samples, model).events] == want:
                out.append((" then ".join(kdr.KIND_NAMES[k] for k in want), p.samples))
                break
    return out


def vectors_header(streams, model: det.Model, data_note: str) -> str:
    lines = ["// clang-format off",
             "// door_nn_vectors: short streams, and what the numpy detector says about them.",
             "// Made by tools/door-nn/door_nn.py train together with door_model.h; do not edit.",
             f"// Data: {data_note}", "#pragma once", "", "#include <stdint.h>", "",
             "typedef struct {", "    const char *name;",
             "    const int16_t (*samples)[3];", "    int n_samples;",
             "    const int32_t *run_at;     // the samples at which the model runs",
             "    const float (*p)[3];       // and its outputs: none, opening, closing",
             "    int n_runs;",
             "    const int32_t (*events)[2]; // sample, 1 opening or 2 closing",
             "    int n_events;", "    int upright;               // after the last sample",
             "} door_vector_t;", ""]

    def table(kind, name, rows, per_line):
        body = [", ".join(rows[i:i + per_line]) for i in range(0, len(rows), per_line)]
        return [f"static const {kind} {name} = {{"] + [f"    {b}," for b in body or ["0"]] + ["};"]

    entries = []
    for i, (name, samples) in enumerate(streams):
        g = det.gate(samples)
        r = det.detect(samples, model, g)
        n, e = max(1, len(r.runs)), max(1, len(r.events))
        lines += table("int16_t", f"v{i}_samples[{len(samples)}][3]",
                       ["{%d,%d,%d}" % tuple(v) for v in samples.tolist()], 6)
        lines += table("int32_t", f"v{i}_run_at[{n}]", [str(v) for v in r.runs], 16)
        lines += table("float", f"v{i}_p[{n}][3]",
                       ["{" + ", ".join(det.c_float(v) for v in row) + "}"
                        for row in r.probabilities] or ["{0}"], 2)
        lines += table("int32_t", f"v{i}_events[{e}][2]",
                       ["{%d, %d}" % (a, c) for a, c, _ in r.events] or ["{0}"], 8)
        lines.append("")
        entries.append(f'    {{"{name}", v{i}_samples, {len(samples)}, v{i}_run_at, v{i}_p, '
                       f"{len(r.runs)}, v{i}_events, {len(r.events)}, {int(g.upright[-1])}}},")
    lines += [f"static const door_vector_t door_vectors[{len(entries)}] = {{", *entries, "};"]
    return "\n".join(lines) + "\n"


# --- The other commands ---

def cmd_synth(args) -> int:
    print("This is synthetic data, from a physical model. Use it to test the pipeline, not to "
          "judge the detector on a real door.")
    args.out.mkdir(parents=True, exist_ok=True)
    for seed in range(args.seed, args.seed + args.sessions):
        rec, truth = synth.session(seed, args.intervals, moves=not args.no_moves)
        if args.no_moves:
            rec.name += "-still"
        kdr.write(args.out / f"{rec.name}.kdr", rec)
        (args.out / f"{rec.name}.json").write_text(json.dumps(truth, indent=1) + "\n")
        print(f"{rec.name}.kdr: {len(rec.samples) / kdr.RATE / 60:.1f} min, "
              f"{len(truth['moves'])} moves")
    return 0


def cmd_fetch(args) -> int:
    url, token = cloud.settings(args.env)
    new, old = cloud.fetch(url, token, args.out)
    for path in new:
        rec = kdr.read(path)
        print(f"{path}: {len(rec.samples) / rec.rate:.0f} s, {len(rec.events)} prompts")
    print(f"{len(new)} new, {old} already here")
    return 0


def cmd_inspect(args) -> int:
    rec = kdr.read(args.file)
    intervals = kdr.label(rec)
    g = det.gate(rec.samples)
    note = " (synthetic)" if is_synthetic(args.file) else ""
    print(f"{args.file.name}{note}: {len(rec.samples)} samples, "
          f"{len(rec.samples) / rec.rate:.1f} s at {rec.rate} Hz")
    if len(rec.samples) == 0:
        return 0
    middle = np.median(rec.samples, axis=0) / kdr.LSB_PER_G
    print(f"gravity (median): x {middle[0]:+.2f}  y {middle[1]:+.2f}  z {middle[2]:+.2f} g; "
          f"upright {g.upright.mean() * 100:.0f} % of the time, "
          f"the model would run {len(g.runs())} times")
    print("prompts: " + ", ".join(f"{name} {n}" for k, name in kdr.KIND_NAMES.items()
                                  if (n := sum(e[1] == k for e in rec.events))))
    print("\n   at s  prompt      bursts (start and length in s from the prompt, peak in g)")
    for iv in intervals:
        bursts = "  ".join(f"{(b.start - iv.start) / rec.rate:.1f}+"
                           f"{(b.end - b.start + 1) / rec.rate:.1f} ({b.peak:.2f})"
                           for b in iv.bursts)
        problem = f"  <- {iv.problem}, not used to train" if iv.problem else ""
        print(f"{iv.start / rec.rate:7.1f}  {kdr.KIND_NAMES[iv.kind]:<10}  {bursts or '-'}{problem}")
    moves = [iv for iv in intervals if iv.label]
    print(f"\n{sum(bool(iv.move) for iv in moves)} of {len(moves)} moves are clear; "
          f"{sum(not iv.bursts for iv in moves)} have no burst, "
          f"{sum(len(iv.bursts) > 1 for iv in moves)} have more than one")
    if args.plot:
        plot(rec, intervals, args.plot)
        print(f"wrote {args.plot}")
    return 0


def plot(rec: kdr.Recording, intervals: list[kdr.Interval], path: Path, row_s: float = 60):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    g = rec.samples / kdr.LSB_PER_G
    t = np.arange(len(g)) / rec.rate
    rows = max(1, int(np.ceil(t[-1] / row_s)))
    fig, axes = plt.subplots(rows, 1, figsize=(16, 2.2 * rows), squeeze=False, layout="constrained")
    colors = ["#2a78d6", "#1baf7a", "#4a3aa7"]
    for r, ax in enumerate(axes[:, 0]):
        part = (t >= r * row_s) & (t < (r + 1) * row_s)
        for k, axis in enumerate("xyz"):
            ax.plot(t[part], g[part, k], lw=0.8, color=colors[k], label=axis)
        ax.set_xlim(r * row_s, (r + 1) * row_s)
        ax.set_ylim(-1.6, 1.6)
        ax.set_ylabel("g")
        for iv in intervals:
            at = iv.start / rec.rate
            if r * row_s <= at < (r + 1) * row_s:
                ax.axvline(at, color="#888", lw=0.6)
                ax.text(at + 0.1, 1.4, kdr.KIND_NAMES[iv.kind], fontsize=7, va="top")
            for b in iv.bursts:
                ax.axvspan(b.start / rec.rate, b.end / rec.rate, lw=0,
                           color="#eda100" if b is iv.move else "#999", alpha=0.25)
    axes[0, 0].legend(loc="lower right", ncols=3, fontsize=8)
    axes[-1, 0].set_xlabel("seconds (orange: the move used to train; gray: other motion)")
    fig.savefig(path, dpi=110)
    plt.close(fig)


def cmd_eval(args) -> int:
    text = args.model.read_text()
    model = det.from_header(text)
    print(f"model: {model.config.name}, {model.config.parameters()} parameters")
    recs, fake = load(args.files)
    if any(fake):
        print("note: some or all of these files are synthetic")
    comment = " ".join(line[2:] for line in text.splitlines() if line.startswith("//"))
    known = set(comment.replace(",", " ").replace(". ", " ").split())
    seen = [r.name for r in recs if r.name in known]
    if seen:
        print(f"warning: the training used {len(seen)} of these files, so the results are too "
              f"good: {', '.join(seen[:5])}{' ...' if len(seen) > 5 else ''}")
    total, runs, pairs_total = Score(), 0, Score()
    rng = np.random.default_rng(0)
    for rec in recs:
        iv = kdr.label(rec)
        stream = Stream(rec.name, rec.samples, iv, [TEST] * len(iv))
        r = det.detect(rec.samples, model, stream.gate)
        one = score(stream, r.events)
        runs += len(r.runs)
        total.add(one)
        print(f"{rec.name}: {one.summary()}")
        if args.events:
            for at, c, p in r.events:
                print(f"  {at / rec.rate:8.2f} s  {kdr.CLASSES[c]}  {p:.2f}")
        if args.pairs:
            pairs_total.add(score_all(splice_pairs(stream, rng), model))
    print(f"\nall: {total.text()}")
    print(f"  the model ran {runs} times, {runs / max(1e-9, total.seconds):.2f} a second on average")
    if args.pairs:
        print(f"\nquick pairs made from these files: {pairs_total.text()}")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)

    p = commands.add_parser("fetch", help="bring the board's recordings from the kitchen Worker")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--env", type=Path, metavar="FILE",
                   help="a KEY=value file with KITCHEN_URL and KITCHEN_TOKEN (default: the environment)")
    p.set_defaults(run=cmd_fetch)

    p = commands.add_parser("synth", help="write made-up recordings, to test the pipeline")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--sessions", type=int, default=1)
    p.add_argument("--seed", type=int, default=1, help="of the first session; the next add 1")
    p.add_argument("--intervals", type=int, default=60, help="prompts in each session")
    p.add_argument("--no-moves", action="store_true", help="only things that must not count")
    p.set_defaults(run=cmd_synth)

    p = commands.add_parser("inspect", help="what is in a recording")
    p.add_argument("file", type=Path)
    p.add_argument("--plot", type=Path, metavar="PNG")
    p.set_defaults(run=cmd_inspect)

    p = commands.add_parser("train", help="train, choose, test and export a model")
    p.add_argument("files", type=Path, nargs="+")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--extra", type=Path, nargs="+", default=[],
                   help="more recordings that only train, never test (for example synthetic ones)")
    p.add_argument("--install", action="store_true",
                   help="also copy the headers into the evo and tests/host")
    p.add_argument("--only", nargs="+", choices=[c.name for c in CANDIDATES], metavar="NAME",
                   help="train only these candidates")
    p.add_argument("--epochs", type=int, default=20)
    p.add_argument("--step", type=int, default=3, help="samples between training windows")
    p.add_argument("--seed", type=int, default=1)
    p.set_defaults(run=cmd_train)

    p = commands.add_parser("eval", help="run the exported model over recordings")
    p.add_argument("files", type=Path, nargs="+")
    p.add_argument("--model", type=Path, default=MODEL_H, help="default: the evo's door_model.h")
    p.add_argument("--events", action="store_true", help="print each event")
    p.add_argument("--pairs", action="store_true", help="also try quick pairs made from the moves")
    p.set_defaults(run=cmd_eval)

    args = parser.parse_args(argv)
    try:
        return args.run(args)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
