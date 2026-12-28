"""Tests for the door network's tools. All the recordings are made here.

    uv run --with pytest --with numpy --with torch pytest tools/door-nn
"""

import json
import shutil
import subprocess
from pathlib import Path

import numpy as np
import pytest

import cloud
import detector as det
import door_nn as dn
import kdr
import synth

MAIN = Path(__file__).resolve().parents[2] / "cores3-lite/evo-07-kitchen/main"
HOST_TEST = Path(__file__).resolve().parents[2] / "tests/host/test_door_nn.c"


def random_model(cfg, seed=0):
    rng = np.random.default_rng(seed)
    return det.Model(cfg, {k: rng.normal(scale=0.3, size=s).astype(np.float32)
                           for k, s in cfg.shapes().items()})


def stream_of(seed, intervals=30):
    rec, _ = synth.session(seed, intervals)
    iv = kdr.label(rec)
    return dn.Stream(rec.name, rec.samples, iv, [dn.TRAIN] * len(iv))


# --- The file format ---

def test_file_round_trip(tmp_path):
    samples = np.array([[1, -2, 3], [32767, -32768, 0], [4096, 0, -1]], np.int16)
    rec = kdr.Recording("a", samples, [(0, kdr.OPEN), (2, kdr.CLOSE), (3, kdr.END)])
    kdr.write(tmp_path / "a.kdr", rec)
    back = kdr.read(tmp_path / "a.kdr")
    assert back.events == rec.events and back.rate == 50 and back.name == "a"
    np.testing.assert_array_equal(back.samples, samples)


def test_file_bytes(tmp_path):
    kdr.write(tmp_path / "a.kdr", kdr.Recording("a", np.array([[1, -2, 256]]), [(1, 7)]))
    assert (tmp_path / "a.kdr").read_bytes() == (
        b"KDR1" b"\x32\x00" b"\x01\x00" b"\x01\x00\x00\x00" b"\x00\x00\x00\x00"
        b"\x01\x00\xfe\xff\x00\x01" b"\x01\x00\x00\x00\x07\x00\x00\x00")


@pytest.mark.parametrize("damage", [
    lambda b: b[:-1], lambda b: b + b"\0", lambda b: b"XXXX" + b[4:], lambda b: b[:10],
    lambda b: b[:4] + b"\x64\x00" + b[6:],              # 100 Hz
    lambda b: b[:-4] + b"\x09\0\0\0"])                  # an unknown prompt
def test_damaged_files_are_refused(tmp_path, damage):
    path = tmp_path / "a.kdr"
    kdr.write(path, kdr.Recording("a", np.zeros((5, 3), np.int16), [(2, 1)]))
    path.write_bytes(damage(path.read_bytes()))
    with pytest.raises(ValueError):
        kdr.read(path)


# --- The moves behind the prompts ---

def test_bursts_match_the_true_moves():
    clear = total = 0
    for seed in range(300, 306):
        rec, truth = synth.session(seed)
        for iv in kdr.label(rec):
            if not iv.label:
                assert iv.move is None
                continue
            true = next(m for m in truth["moves"] if iv.start <= m["start"] < iv.end)
            total += 1
            # The start within 0.3 s. The end can be later: the door still shakes.
            clear += (iv.move is not None and abs(iv.move.start - true["start"]) <= 15
                      and iv.move.end >= true["end"] - 30)
    assert total > 150 and clear / total > 0.93


def test_burst_problems():
    rng = np.random.default_rng(0)
    x = rng.normal(scale=8, size=(1200, 3))
    x[:, 1] += 4096
    x[350:400, 2] += 800            # one move
    x[650:670, 2] += 800            # two moves of the same size
    x[800:820, 2] += 800
    rec = kdr.Recording("a", x.astype(np.int16),
                        [(300, 1), (600, 2), (900, 1), (1100, 3), (1200, 7)])
    one, two, none, rest = kdr.label(rec)
    assert abs(one.move.start - 350) <= 3 and abs(one.move.end - 399) <= 3 and not one.problem
    assert two.move is None and two.problem == "more than one burst" and len(two.bursts) == 2
    assert none.move is None and none.problem == "no burst"
    assert rest.bursts == [] and rest.problem == ""
    t = dn.targets(dn.Stream("a", rec.samples, [one, two, none, rest], [0] * 4))
    assert t[0] == -1 and t[320] == 0 and t[one.move.end + 20] == 1 and t[700] == -1


# --- What is held out stays out ---

@pytest.mark.parametrize("sessions", [2, 8])
def test_splits_never_share_an_event(sessions):
    recs = [synth.session(400 + i, 40)[0] for i in range(sessions)]
    labelled = [kdr.label(r) for r in recs]
    splits = dn.assign_splits(labelled, 1)
    assert {s for one in splits for s in one} == {dn.TRAIN, dn.VAL, dn.TEST}
    if sessions >= 6:
        assert all(len(set(one)) == 1 for one in splits)
    for rec, iv, sp in zip(recs, labelled, splits):
        stream = dn.Stream(rec.name, rec.samples, iv, sp)
        used = np.full(len(rec.samples), -1)            # the split that uses each sample
        for split in (dn.TRAIN, dn.VAL, dn.TEST):
            ends, _ = dn.window_ends(stream, split, 1)
            mine = np.zeros(len(used), bool)
            for e in ends:
                mine[e - det.RING + 1:e + 1] = True
            assert not np.any(mine & (used >= 0))
            used[mine] = split


def test_quick_pairs_stay_in_their_split():
    rec, _ = synth.session(500, 80)
    iv = kdr.label(rec)
    stream = dn.Stream(rec.name, rec.samples, iv, dn.assign_splits([iv], 3)[0])
    pairs = dn.splice_pairs(stream, np.random.default_rng(0))
    assert pairs
    peaks = {(i.move.energy, i.move.peak): s for i, s in zip(iv, stream.splits) if i.move}
    for p in pairs:
        a, b = p.intervals
        assert {a.label, b.label} == {1, 2} and 0 < b.move.start - a.move.end <= 80
        assert [peaks[(i.move.energy, i.move.peak)] for i in (a, b)] == p.splits


# --- The detector ---

def test_one_event_for_each_move():
    n = 60
    g = det.Gate(np.ones(n * 8, bool), np.ones(n * 8, bool))
    runs = np.arange(n) * 8 + 7
    p = np.zeros((n, 3))
    p[5:9, 1] = 0.9                 # an opening
    p[10, 1] = 0.9                  # one run alone is not enough
    p[12:15, 1] = 0.9               # the door bounces: not a second opening
    p[17:20, 2] = 0.9               # the closing after it counts
    p[25:28, 1] = 0.9               # and so does a new opening after that
    assert [(e[0], e[1]) for e in det.decide(g, runs, p, 0.7)] == [
        (runs[6], 1), (runs[18], 2), (runs[26], 1)]


def test_score_counts():
    move = kdr.Burst(350, 400, 1, 1)
    iv = [kdr.Interval(300, 600, 1, [move], move), kdr.Interval(600, 900, 4, []),
          kdr.Interval(900, 1200, 2, [], None, "no burst")]
    stream = dn.Stream("a", np.zeros((1200, 3), np.int16), iv, [dn.TEST] * 3)
    s = dn.score(stream, [(415, 1, 1.0), (560, 1, 1.0), (700, 2, 1.0)])
    assert s.confusion.tolist() == [[0, 0, 1], [0, 1, 0], [1, 0, 0]]
    assert (s.found, s.moves, s.false, s.extra, s.no_burst) == (1, 2, 2, 1, 1)
    assert s.seconds == 18 and s.false_by_kind["knock"] == 1
    assert s.per_class()["opening"] == {"precision": 0.5, "recall": 1.0, "events": 1}


def test_still_and_flat_boards():
    rng = np.random.default_rng(0)
    noise = rng.normal(scale=8, size=(1000, 3))
    up = det.gate((noise + [0, -4096, 0]).astype(np.int16))
    assert not up.awake.any() and up.upright[200:].all() and len(up.runs()) == 0
    flat = det.gate((noise + [0, 0, 4096]).astype(np.int16))
    assert not flat.upright.any()


# --- Export ---

@pytest.mark.parametrize("cfg", dn.CANDIDATES, ids=lambda c: c.name)
def test_header_gives_the_same_model_back(cfg):
    model = random_model(cfg)
    back = det.from_header(det.to_header(model, ["a note"]))
    assert back.config == cfg
    for name, w in model.weights.items():
        np.testing.assert_array_equal(back.weights[name], w)


def test_numpy_and_torch_agree():
    torch = pytest.importorskip("torch")
    cfg = dn.CANDIDATES[3]
    model = random_model(cfg)
    x = np.random.default_rng(0).normal(size=(4, 3, cfg.n_in)).astype(np.float32)
    v = torch.from_numpy(x)
    for i, s in enumerate(cfg.strides, 1):
        w, b = (torch.from_numpy(model.weights[f"{k}{i}"]) for k in "wb")
        v = torch.nn.functional.conv1d(v, w, b, stride=s).relu()
    v = v.flatten(1) @ torch.from_numpy(model.weights["wo"]).T + torch.from_numpy(
        model.weights["bo"])
    np.testing.assert_allclose(model.logits(x), v.numpy(), atol=1e-4)


@pytest.mark.skipif(not shutil.which("cc"), reason="needs a C compiler")
@pytest.mark.parametrize("cfg", dn.CANDIDATES, ids=lambda c: c.name)
def test_c_code_agrees_for_every_shape(tmp_path, cfg):
    """The C code runs any candidate, not only the one in the evo."""
    model = random_model(cfg, 2)
    main = tmp_path / "cores3-lite/evo-07-kitchen/main"
    host = tmp_path / "tests/host"
    main.mkdir(parents=True)
    host.mkdir(parents=True)
    for name in ("door_nn.c", "door_nn.h"):
        text = (MAIN / name).read_text()
        # The candidates at 50 Hz need larger buffers than the ones we ship.
        (main / name).write_text(text.replace("#define DOOR_NN_WORK 368",
                                              "#define DOOR_NN_WORK 768"))
    (main / "door_model.h").write_text(det.to_header(model, []))
    s = stream_of(7, 12)
    (host / "door_nn_vectors.h").write_text(
        dn.vectors_header([("a session", s.samples)], model, "test"))
    # The test program wants both classes; random weights do not promise that.
    source = HOST_TEST.read_text().replace(
        "CHECK(n > 0 && seen[DOOR_NN_OPENING] > 0 && seen[DOOR_NN_CLOSING] > 0);", "(void)seen;")
    assert "(void)seen;" in source
    source = source.replace("door_nn_last_score(&d) > 0.5f", "door_nn_last_score(&d) > 0")
    (host / "test_door_nn.c").write_text(source)
    subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-O2",
                    str(host / "test_door_nn.c"), str(main / "door_nn.c"), "-lm",
                    "-o", str(tmp_path / "t")], check=True)
    done = subprocess.run([tmp_path / "t"], capture_output=True, text=True)
    assert done.returncode == 0, done.stdout


def test_commands_end_to_end(tmp_path, capsys):
    pytest.importorskip("torch")
    data, out = tmp_path / "data", tmp_path / "model"
    assert dn.main(["synth", "--out", str(data), "--sessions", "3", "--intervals", "40"]) == 0
    files = sorted(map(str, data.glob("*.kdr")))
    assert json.loads(Path(files[0]).with_suffix(".json").read_text())["synthetic"]
    train = ["train", *files, "--epochs", "2", "--only", "level-25hz-2.6s", "--out"]
    assert dn.main([*train, str(out)]) == 0
    header = (out / "door_model.h").read_text()
    assert header.startswith("// clang-format off\n") and "SYNTHETIC" in header
    assert "synth-1" in header
    assert dn.main([*train, str(tmp_path / "again")]) == 0
    assert (tmp_path / "again/door_model.h").read_text() == header      # the same every time
    assert dn.main(["eval", files[0], "--model", str(out / "door_model.h")]) == 0
    assert "the training used 1 of these files" in capsys.readouterr().out
    assert dn.main(["inspect", files[0]]) == 0
    assert "moves are clear" in capsys.readouterr().out
    assert dn.main(["inspect", str(out / "door_model.h")]) == 1


def test_cloud_list_is_read_strictly():
    text = ("kitchen 1 recordings\n"
            "r 0123456789abcdef 632 2026-12-28T10:01:00Z\n"
            "r 00000000000000aa 324 2026-12-28T10:02:07Z\n"
            "end\n")
    got = cloud.parse_list(text)
    assert [(r.id, r.size, r.name) for r in got] == [
        ("0123456789abcdef", 632, "rec-20261228-100100-01234567.kdr"),
        ("00000000000000aa", 324, "rec-20261228-100207-00000000.kdr")]
    assert cloud.parse_list("kitchen 1 recordings\nend\n") == []
    for bad in ["", "kitchen 1 photos\nend\n", "kitchen 1 recordings\n",
                text.replace("0123456789abcdef", "../../etc/passwd"),
                text.replace("0123456789abcdef", "0123456789ABCDEF"),
                text.replace(" 632 ", " 632 x "),
                text.replace("2026-12-28T10:01:00Z", "2026-12-28T10:01:00Z/../x"),
                text.replace("end\n", "end\nmore\n")]:
        with pytest.raises(ValueError):
            cloud.parse_list(bad)


def test_cloud_settings(tmp_path, monkeypatch):
    monkeypatch.delenv("KITCHEN_URL", raising=False)
    monkeypatch.delenv("KITCHEN_TOKEN", raising=False)
    env = tmp_path / "kitchen.env"
    env.write_text("# the board\nKITCHEN_URL=https://kitchen.example.com/\nKITCHEN_TOKEN='abcdef0123456789'\n")
    assert cloud.settings(env) == ("https://kitchen.example.com", "abcdef0123456789")
    for bad in ["KITCHEN_URL=http://kitchen.example.com\nKITCHEN_TOKEN=abcdef0123456789\n",
                "KITCHEN_URL=https://kitchen.example.com/x\nKITCHEN_TOKEN=abcdef0123456789\n",
                "KITCHEN_URL=https://kitchen.example.com\n",
                'KITCHEN_URL=https://kitchen.example.com\nKITCHEN_TOKEN=abc"\nurl = "http://x\n']:
        env.write_text(bad)
        with pytest.raises(ValueError):
            cloud.settings(env)
