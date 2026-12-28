"""Made-up recordings from a simple physical model of a fridge door.

They only exist to test the pipeline before there are real recordings. A model
trained on them has never seen a real door.

A door that turns by the angle a(t) around an upright hinge, with the board at
the radius R, gives the accelerometer:
    z                      R a''    (z points out of the fridge)
    toward the hinge       R a'^2   (level, in the plane of the door)
    up, in the plane       1 g
"""

from __future__ import annotations

import numpy as np

import kdr

SIM = 200           # steps per second; 4 are averaged into one sample
G = 9.81


def _unit(rng):
    v = rng.normal(size=3)
    return v / np.linalg.norm(v)


class Door:
    """One recording session: a door, where the board is on it, and the noise."""

    def __init__(self, seed: int):
        self.rng = rng = np.random.default_rng(seed)
        self.radius = rng.uniform(0.25, 0.6)
        self.side = rng.choice([-1.0, 1.0])               # hinge on the left or the right
        self.turn = rng.uniform(-np.pi, np.pi)            # the board, turned in the door's plane
        self.lean = np.radians(rng.uniform(-3, 3))        # the board is not quite flat on the door
        self.hinge_lean = np.radians(rng.uniform(-0.5, 0.5))
        self.bias = rng.uniform(-0.02, 0.02, 3)
        self.noise = 0.002 * rng.uniform(0.8, 1.3)
        self.hum_hz = rng.uniform(47, 53)
        self.hum_g = rng.uniform(0.001, 0.006)
        self.hum_dir = _unit(rng)
        self.hum_on = False
        self.angle = 0.0
        self.chunks, self.events, self.truth = [], [], []
        self.n = 0                                        # simulation steps so far

    # --- parts of the motion; each adds to `self.acc` (door frame: level, up, out; in g)

    def begin(self, seconds: float):
        # Whole samples, so a prompt always falls on one.
        steps = int(seconds * kdr.RATE) * (SIM // kdr.RATE)
        self.acc = np.zeros((steps, 3))
        self.theta = np.full(steps, self.angle)
        self.down = None                                  # set when the board is off the door
        self.hum = np.full(steps, float(self.hum_on))

    def add(self, at: float, wave: np.ndarray):
        i = int(at * SIM)
        part = wave[:max(0, len(self.acc) - i)]
        self.acc[i:i + len(part)] += part

    def shock(self, at: float, peak: float, direction=None, ring_ms=(15, 60)):
        """A hit: a short pulse, then a ringing that dies out."""
        rng = self.rng
        t = np.arange(int(0.4 * SIM)) / SIM
        tau = rng.uniform(*ring_ms) / 1000
        d = np.array([0.0, 0.0, 1.0]) if direction is None else np.array(direction, float)
        d = d + rng.normal(scale=0.35, size=3)
        wave = np.exp(-t / tau) * np.cos(2 * np.pi * rng.uniform(8, 45) * t)
        other = np.exp(-t / tau) * np.sin(2 * np.pi * rng.uniform(10, 60) * t)
        self.add(at, peak * (np.outer(wave, d / np.linalg.norm(d))
                             + 0.5 * np.outer(other, _unit(rng))))

    def shake(self, at: float, seconds: float, rms: float, low: float, high: float):
        """Random shaking between two frequencies, fading in and out."""
        n = int(seconds * SIM)
        spectrum = np.fft.rfft(self.rng.normal(size=(n, 3)), axis=0)
        f = np.fft.rfftfreq(n, 1 / SIM)
        spectrum[(f < low) | (f > high)] = 0
        wave = np.fft.irfft(spectrum, n, axis=0)
        wave *= rms / max(1e-9, wave.std())
        self.add(at, wave * np.sin(np.pi * np.arange(n) / n)[:, None] ** 0.5)

    def swing(self, at: float, speed: np.ndarray):
        """The door turns with this speed (radians per second, outward is +)."""
        i = int(at * SIM)
        speed = speed[:max(0, len(self.acc) - i)]
        path = np.cumsum(speed) / SIM
        slope = np.gradient(speed) * SIM if len(speed) > 1 else speed * 0
        self.acc[i:i + len(speed), 2] += self.radius * slope / G
        self.acc[i:i + len(speed), 0] += self.side * self.radius * speed ** 2 / G
        self.theta[i:i + len(speed)] += path
        self.theta[i + len(speed):] += path[-1] if len(path) else 0

    def profile(self, turn: float, seconds: float, end_speed: float) -> np.ndarray:
        """A speed that starts at 0, turns the door by `turn`, and ends at a part of its mean."""
        for _ in range(60):
            x = np.arange(int(seconds * SIM)) / (seconds * SIM)
            a, b = self.shape
            bump = x ** a * (1 - x) ** b
            bump /= bump.mean()
            tail = np.clip(x / 0.6, 0, 1) ** 2
            tail /= tail.mean()
            speed = (1 - end_speed) * bump + end_speed * tail
            speed *= turn / seconds / speed.mean()
            push = self.radius * np.abs(np.gradient(speed) * SIM).max() / G
            if push < 0.6 and np.abs(speed).max() < 4.5:
                break
            seconds *= 1.1                                # nobody pulls that hard
        return speed

    # --- what happens after each prompt

    def open_door(self):
        rng = self.rng
        at = rng.uniform(0.8, 2.6)
        self.shape = (rng.uniform(1.1, 2.5), rng.uniform(1.1, 3.0))
        speed = self.profile(np.radians(rng.uniform(15, 110)), self.duration(), 0.0)
        end = at + len(speed) / SIM
        self.shock(at, rng.uniform(0.01, 0.25))           # the seal lets go
        self.swing(at, speed)
        self.shake(at, len(speed) / SIM, rng.uniform(0.002, 0.02), 1, 15)
        if rng.random() < 0.25:                           # it reaches its stop and shakes
            self.shock(end - 0.05, rng.uniform(0.03, 0.2), [0, 0, -1])
        if rng.random() < 0.3:
            self.wobble(end, small=True)
        return at, end

    def close_door(self):
        rng = self.rng
        at = rng.uniform(0.8, 2.6)
        self.shape = (rng.uniform(1.1, 2.5), rng.uniform(1.1, 3.0))
        speed = self.profile(-self.angle, self.duration(), rng.uniform(0.1, 0.7))
        end = at + len(speed) / SIM
        self.swing(at, speed)
        self.shake(at, len(speed) / SIM, rng.uniform(0.002, 0.02), 1, 15)
        # The seal stops the door: all the speed that is left goes in some hundredths of a second.
        last = abs(speed[-1])
        steps = int(rng.uniform(0.02, 0.06) * SIM)
        pulse = np.sin(np.pi * (np.arange(steps) + 0.5) / steps)
        pulse *= self.radius * last / G / (pulse.sum() / SIM)
        self.add(end, np.outer(np.minimum(pulse, 2.0), [0, 0, 1]))
        if rng.random() < 0.9:
            self.shock(end, float(np.clip(rng.uniform(0.3, 1.5) * last, 0.05, 2.0)))
        self.theta[int(end * SIM):] = 0.0
        return at, end + 0.05

    def duration(self) -> float:
        return float(np.exp(self.rng.uniform(np.log(0.4), np.log(3.0))))

    def wobble(self, at: float, small=False):
        """An open door that somebody holds, or that swings a little."""
        rng = self.rng
        seconds = rng.uniform(1.0, 3.0)
        t = np.arange(int(seconds * SIM)) / SIM
        size = np.radians(rng.uniform(0.3, 1.5) if small else rng.uniform(1, 6))
        hz = rng.uniform(0.5, 2.0)
        path = size * np.sin(2 * np.pi * hz * t) * np.sin(np.pi * t / seconds) ** 2
        self.swing(at, np.gradient(path) * SIM)

    def nothing(self):
        rng = self.rng
        what = rng.random()
        if self.angle > 0:                                # the door is open
            if what < 0.35:
                self.wobble(rng.uniform(0.3, 2.5))
            elif what < 0.75:                             # bottles
                at = rng.uniform(0.3, 2)
                for _ in range(rng.integers(3, 15)):
                    self.shock(at, rng.uniform(0.01, 0.25), _unit(rng), (8, 30))
                    at += rng.exponential(0.2)
        elif what < 0.4:                                  # the compressor starts or stops
            at = rng.uniform(0.5, 4)
            self.hum_on = not self.hum_on
            self.hum[int(at * SIM):] = float(self.hum_on)
            self.shake(at, rng.uniform(0.3, 0.8), rng.uniform(0.004, 0.025), 5, 40)
        elif what < 0.55:                                 # somebody leans on the fridge or walks by
            self.shake(rng.uniform(0.3, 2), rng.uniform(0.5, 2.5), rng.uniform(0.003, 0.015), 1, 10)

    def knock(self):
        rng = self.rng
        at = rng.uniform(0.6, 3)
        for _ in range(rng.integers(1, 6)):
            self.shock(at, rng.uniform(0.05, 1.0), [0, 0, -1], (8, 40))
            at += rng.uniform(0.12, 0.45)

    def other_door(self):
        rng = self.rng
        at = rng.uniform(1.0, 3.5)
        self.shake(max(0, at - 1), 1.0, rng.uniform(0.001, 0.01), 2, 30)    # it rolls or turns
        self.shock(at, rng.uniform(0.05, 0.9), _unit(rng))
        t = np.arange(int(1.2 * SIM)) / SIM               # and the whole fridge rocks
        rock = np.exp(-t / rng.uniform(0.1, 0.35)) * np.sin(2 * np.pi * rng.uniform(2.5, 8) * t)
        self.add(at, np.outer(rng.uniform(0.005, 0.08) * rock, [0.3, 0, rng.choice([-1, 1])]))

    def take_off(self):
        """The board comes off, turns in a hand, and goes back on, maybe a bit turned."""
        rng = self.rng
        n = len(self.acc)
        off = rng.uniform(0.6, 2.0)
        back = n / SIM - rng.uniform(1.5, 2.5)
        t = np.arange(n) / SIM
        start = np.array([0.0, 1.0, 0.0])
        new_turn = self.turn + rng.normal(scale=np.radians(12))
        tilt, spin = rng.uniform(np.radians(25), np.radians(100)), rng.normal(scale=0.6)
        move = rng.uniform(0.3, 1.0)
        ease = lambda x: x * x * (3 - 2 * x)
        amount = (ease(np.clip((t - off) / move, 0, 1))
                  - ease(np.clip((t - back + move) / move, 0, 1)))
        sway = 0.15 * np.sin(2 * np.pi * rng.uniform(0.3, 1.2) * t) * amount
        a, s = tilt * amount + sway, spin * amount
        self.down = np.stack([start[1] * np.sin(s) * np.cos(a), np.cos(s) * np.cos(a),
                              rng.choice([1, 1, 1, -1]) * np.sin(a)], axis=1)
        self.shake(off, back - off, rng.uniform(0.03, 0.2), 0.5, 6)
        self.shock(off, rng.uniform(0.05, 0.5))
        self.shock(back, rng.uniform(0.2, 1.5), [0, 0, -1])
        blend = np.clip((t - off) / max(0.1, back - off), 0, 1)
        self.turns = self.turn + (new_turn - self.turn) * blend
        self.turn = new_turn

    # --- one interval, from the prompt to the next one

    def interval(self, kind: int, seconds: float):
        self.begin(seconds)
        turn_before = self.turn
        self.turns = None
        move = None
        if kind == kdr.OPEN:
            move = self.open_door()
        elif kind == kdr.CLOSE:
            move = self.close_door()
        elif kind == kdr.NOTHING:
            self.nothing()
        elif kind == kdr.KNOCK:
            self.knock()
        elif kind == kdr.OTHER:
            self.other_door()
        elif kind == kdr.TAKE_OFF:
            self.take_off()
        first = self.n // (SIM // kdr.RATE)
        self.events.append((first, kind))
        if move:
            self.truth.append({"kind": kind, "start": first + int(move[0] * kdr.RATE),
                               "end": first + int(move[1] * kdr.RATE)})
        n = len(self.acc)
        up = self.down
        if up is None:
            out = np.sin(self.hinge_lean) * np.cos(self.theta)
            up = np.stack([np.zeros(n), np.sqrt(1 - out ** 2), out], axis=1)
        frame = self.acc + up
        t = (self.n + np.arange(n)) / SIM
        hum = self.hum * self.hum_g * np.sqrt(2) * np.sin(2 * np.pi * self.hum_hz * t)
        frame += np.outer(hum, self.hum_dir)
        turns = self.turns if self.turns is not None else np.full(n, turn_before)
        c, s = np.cos(turns), np.sin(turns)
        x, y, z = frame.T
        board = np.stack([c * x - s * y, s * x + c * y, z], axis=1)
        cl, sl = np.cos(self.lean), np.sin(self.lean)
        board = np.stack([board[:, 0], cl * board[:, 1] - sl * board[:, 2],
                          sl * board[:, 1] + cl * board[:, 2]], axis=1)
        self.chunks.append(board)
        self.angle = max(0.0, float(self.theta[-1]))
        self.n += n

    def recording(self, name: str) -> kdr.Recording:
        x = np.concatenate(self.chunks)
        x = x[:len(x) // 4 * 4].reshape(-1, 4, 3).mean(axis=1)
        x = x + self.bias + self.rng.normal(scale=self.noise, size=x.shape)
        raw = np.clip(np.round(x * kdr.LSB_PER_G), -32768, 32767).astype(np.int16)
        self.events.append((len(raw), kdr.END))
        return kdr.Recording(name, raw, self.events)


def session(seed: int, intervals: int = 60, moves: bool = True) -> tuple[kdr.Recording, dict]:
    """A guided session. Without moves the door stays shut: only things that must not count."""
    door = Door(seed)
    rng = door.rng
    door.interval(kdr.NOTHING, 5.0)
    for _ in range(intervals):
        if door.angle > 0:
            kind = rng.choice([kdr.CLOSE, kdr.NOTHING], p=[0.6, 0.4])
        elif moves:
            kind = rng.choice([kdr.OPEN, kdr.NOTHING, kdr.KNOCK, kdr.OTHER, kdr.TAKE_OFF],
                              p=[0.6, 0.12, 0.11, 0.11, 0.06])
        else:
            kind = rng.choice([kdr.NOTHING, kdr.KNOCK, kdr.OTHER, kdr.TAKE_OFF],
                              p=[0.4, 0.25, 0.25, 0.1])
        seconds = rng.uniform(9, 11) if kind == kdr.TAKE_OFF else rng.uniform(6.5, 7.5)
        door.interval(int(kind), seconds)
    rec = door.recording(f"synth-{seed}")
    return rec, {"synthetic": True, "seed": seed, "radius_m": round(float(door.radius), 3),
                 "moves": door.truth}
