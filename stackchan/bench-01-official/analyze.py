#!/usr/bin/env python3
"""bench-01: numbers from the robot's record (GET /track.csv).

    python3 analyze.py track.csv [more.csv ...]

The record has a "bench" line each time the settings change
(POST /face?bench=...). The lines from one "bench" line to the next are one
run. For each run this prints, in Markdown:

- how well the head follows: how far the face is from the center of the
  frame, the head moves, the moves that turn back, the stops;
- how well it looks for people: how many times a face was found, how long
  each wait for a face was, the share of the time with a face, and how many
  turns (toward movement, to a random spot) ended with a face.

Only Python's standard library.
"""
import csv
import statistics
import sys

FOLLOW = {"0": "ours", "1": "official"}
SEARCH = {"0": "watch", "1": "home", "2": "idle"}
# A turn "ended with a face" if a face is seen this soon after it starts.
FOUND_WITHIN_MS = 3000
# Two yaw moves with a gap longer than this between the end of one and the
# start of the next: the head stopped.
STOP_GAP_MS = 60
# A move shorter than this many degrees is not counted as a turn back.
SMALL_DEG = 0.3


def runs_of(rows):
    """Split the rows at each "bench" line. Rows before the first one are a
    run with the settings of a fresh start (ours, watch)."""
    name, start, part = "ours, watch (since the start)", None, []
    for r in rows:
        if r["event"] == "bench":
            if part:
                yield name, start, int(r["ms"]), part
            name = "%s, %s" % (FOLLOW.get(r["faces"], "?"), SEARCH.get(r["cx"], "?"))
            start, part = int(r["ms"]), []
        else:
            part.append(r)
    if part:
        yield name, start, None, part


def pct(values, p):
    if not values:
        return float("nan")
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * p))]


def measure(start, end, rows):
    # A run goes from its "bench" line to the next one. The first and the
    # last run of a record have no such line: their own rows set the time.
    t0 = start if start is not None else int(rows[0]["ms"])
    t1 = end if end is not None else int(rows[-1]["ms"])
    seconds = max((t1 - t0) / 1000.0, 0.001)
    out = {"seconds": seconds}

    finds = [r for r in rows if r["event"] == "find" and int(r["faces"]) > 0]
    ex = [abs(float(r["err_x"])) for r in finds]
    ey = [abs(float(r["err_y"])) for r in finds]
    out["finds"] = len(finds)
    out["ex"] = (statistics.median(ex), pct(ex, 0.9)) if ex else None
    out["ey"] = (statistics.median(ey), pct(ey, 0.9)) if ey else None

    # Yaw moves: how many, how many turn back, how many stops between them.
    yaw = [
        (int(r["ms"]), float(r["from_deg"]), float(r["goal_deg"]), int(r["move_ms"]))
        for r in rows
        if r["event"] == "move" and r["axis"] == "yaw"
    ]
    # A new move often comes before the last one ends (ours: every 83 ms,
    # for moves of 250 ms or more). So the head is followed along each move
    # in a straight line, up to the moment the next one takes over. Only
    # that part counts as travel. The first move starts where the record
    # says; after that, where this model has the head. Both follow rules are
    # measured the same way: ours records where the servo was, M5Stack's
    # rule records its last goal.
    backs = stops = counted = 0
    last_dir = 0
    travel = 0.0
    seg_start = seg_goal = None  # the move that is going on
    seg_ms = seg_dur = 0

    def head_at(ms):
        if seg_dur <= 0 or ms >= seg_ms + seg_dur:
            return seg_goal
        return seg_start + (seg_goal - seg_start) * (ms - seg_ms) / seg_dur

    for i, (ms, frm, goal, dur) in enumerate(yaw):
        here = frm if seg_start is None else head_at(ms)
        if seg_start is not None:
            travel += abs(here - seg_start)
        if i and ms - (yaw[i - 1][0] + yaw[i - 1][3]) > STOP_GAP_MS:
            stops += 1
        seg_start, seg_goal, seg_ms, seg_dur = here, goal, ms, dur
        if abs(goal - here) < SMALL_DEG:
            continue
        direction = 1 if goal > here else -1
        counted += 1
        if last_dir and direction != last_dir:
            backs += 1
        last_dir = direction
    if seg_start is not None:
        travel += abs(head_at(t1) - seg_start)  # the last move, up to the end of the run
    out["yaw_moves"] = len(yaw)
    out["yaw_travel"] = travel
    out["stops"] = stops
    out["backs"] = 100.0 * backs / counted if counted else float("nan")

    # Looking for people: each "seen" ends a wait that began at the last
    # "lost" (or at the start of the run).
    waits, with_face = [], 0.0
    lost_at, seen_at = t0, None
    for r in rows:
        ms = int(r["ms"])
        if r["event"] == "seen":
            if lost_at is not None:
                waits.append((ms - lost_at) / 1000.0)
            seen_at, lost_at = ms, None
        elif r["event"] == "lost" and seen_at is not None:
            with_face += (ms - seen_at) / 1000.0
            seen_at, lost_at = None, ms
    if seen_at is not None:
        with_face += (t1 - seen_at) / 1000.0
    out["seen"] = len(waits)
    out["wait"] = (statistics.median(waits), pct(waits, 0.9)) if waits else None
    out["with_face"] = 100.0 * with_face / seconds

    seen_times = [int(r["ms"]) for r in rows if r["event"] == "seen"]

    def ended_with_face(kind):
        turns = [int(r["ms"]) for r in rows if r["event"] == kind]
        hits = sum(1 for t in turns if any(0 <= s - t <= FOUND_WITHIN_MS for s in seen_times))
        return len(turns), hits

    out["motion"] = ended_with_face("motion")
    out["idle"] = ended_with_face("idle")
    out["home"] = sum(1 for r in rows if r["event"] == "home")
    out["marks"] = sum(1 for r in rows if r["event"] == "mark")
    return out


def pair(v):
    return "%.2f / %.2f" % v if v else "-"


def main(paths):
    if not paths:
        sys.exit(__doc__)
    results = []
    for path in paths:
        with open(path, newline="") as f:
            rows = list(csv.DictReader(f))
        for name, start, end, part in runs_of(rows):
            results.append((path, name, measure(start, end, part)))

    print("## Following\n")
    print(
        "| Run | Seconds | Finds with a face | Face error, yaw (median / 90 %) | "
        "Face error, pitch (median / 90 %) | Yaw moves a minute | Yaw stops a minute | "
        "Yaw moves that turn back | Yaw, degrees a minute |"
    )
    print("| --- | --- | --- | --- | --- | --- | --- | --- | --- |")
    for path, name, m in results:
        minutes = m["seconds"] / 60.0
        print(
            "| %s | %.0f | %d | %s | %s | %.0f | %.0f | %.0f %% | %.0f |"
            % (
                name,
                m["seconds"],
                m["finds"],
                pair(m["ex"]),
                pair(m["ey"]),
                m["yaw_moves"] / minutes,
                m["stops"] / minutes,
                m["backs"],
                m["yaw_travel"] / minutes,
            )
        )
    print("\n## Looking for people\n")
    print(
        "| Run | Seconds | Marks | Times a face was found | Wait for a face, s (median / 90 %) | "
        "Time with a face | Turns toward movement (ended with a face) | "
        "Idle looks (ended with a face) | Moves home |"
    )
    print("| --- | --- | --- | --- | --- | --- | --- | --- | --- |")
    for path, name, m in results:
        print(
            "| %s | %.0f | %d | %d | %s | %.0f %% | %d (%d) | %d (%d) | %d |"
            % (
                name,
                m["seconds"],
                m["marks"],
                m["seen"],
                pair(m["wait"]),
                m["with_face"],
                m["motion"][0],
                m["motion"][1],
                m["idle"][0],
                m["idle"][1],
                m["home"],
            )
        )
    print(
        "\nFace error: 0 is the center of the frame, 1 its edge. A turn ended with a face "
        "if a face was seen within %d s of it." % (FOUND_WITHIN_MS // 1000)
    )


if __name__ == "__main__":
    main(sys.argv[1:])
