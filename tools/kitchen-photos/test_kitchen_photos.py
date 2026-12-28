"""Tests for kitchen_photos.py. All the images are made here, in code.

    uv run --with pytest --with pillow --with numpy pytest tools/kitchen-photos
"""

import subprocess

import numpy as np
import pytest
from PIL import Image, ImageCms, ImageFilter

import kitchen_photos as kp

PLAIN = ["--saturation", "1", "--contrast", "1"]
RED, GREEN, BLUE = (255, 0, 0), (0, 255, 0), (0, 0, 255)


@pytest.fixture(autouse=True)
def no_face_detector(monkeypatch):
    """The same on every computer: no test calls the detector of macOS."""
    monkeypatch.setattr(kp, "Vision", None)


def fake_faces(monkeypatch, faces):
    """Makes the tool believe there is a detector that finds these boxes."""
    monkeypatch.setattr(kp, "Vision", object())
    monkeypatch.setattr(kp, "find_faces", lambda im: list(faces))


def convert(tmp_path, im, *options, name="in.png", **save):
    """Runs the convert command on one image and returns the .565 bytes."""
    source = tmp_path / name
    im.save(source, **save)
    out = tmp_path / "out"
    assert kp.main(["convert", str(source), "--out", str(out), *options]) == 0
    return (out / "in.565").read_bytes()


@pytest.mark.parametrize("options", [[], ["--no-dither"]])
@pytest.mark.parametrize("color, pixel", [
    (RED, b"\xf8\x00"), (GREEN, b"\x07\xe0"), (BLUE, b"\x00\x1f")])
def test_size_and_byte_order(tmp_path, color, pixel, options):
    data = convert(tmp_path, Image.new("RGB", (640, 480), color), *options)
    assert len(data) == 153600
    assert data == pixel * (320 * 240)


def test_rows_go_left_to_right_and_top_to_bottom(tmp_path):
    im = Image.new("RGB", (320, 240))
    im.putpixel((1, 0), RED)
    im.putpixel((0, 1), BLUE)
    data = convert(tmp_path, im, "--no-dither", *PLAIN)
    assert data[2:4] == b"\xf8\x00"
    assert data[640:642] == b"\x00\x1f"


def test_names():
    used = set()
    assert kp.output_name("IMG_1234 (Edited)", used) == "img-1234-edited"
    assert kp.output_name("img 1234 edited", used) == "img-1234-edited-2"
    assert kp.output_name("--img--1234--EDITED--", used) == "img-1234-edited-3"
    assert kp.output_name("写真", used) == "photo"
    long = [kp.output_name("a" * 60, used) for _ in range(12)]
    assert long[0] == "a" * 40
    assert long[1] == "a" * 38 + "-2"
    assert long[11] == "a" * 37 + "-12"
    assert kp.output_name("b" * 39 + " c", used) == "b" * 39
    assert len(used) == 17
    assert all(kp.NAME_RE.fullmatch(n + ".565") for n in used)


def test_folder_scan_and_unique_files(tmp_path):
    photos = tmp_path / "photos"
    (photos / "sub").mkdir(parents=True)
    im = Image.new("RGB", (32, 24), RED)
    for name in ["A b.PNG", "a-b.jpg", ".hidden.png", "sub/deep.png"]:
        im.save(photos / name)
    (photos / "notes.txt").write_text("not a photo")
    out = tmp_path / "out"
    assert kp.main(["convert", str(photos), "--out", str(out)]) == 0
    assert sorted(p.name for p in out.iterdir()) == ["a-b-2.565", "a-b.565"]


def test_bad_photo_does_not_stop_the_others(tmp_path):
    (tmp_path / "a.jpg").write_bytes(b"not a jpeg")
    Image.new("RGB", (32, 24)).save(tmp_path / "b.png")
    out = tmp_path / "out"
    assert kp.main(["convert", str(tmp_path), "--out", str(out)]) == 1
    assert [p.name for p in out.iterdir()] == ["b.565"]


def test_exif_orientation(tmp_path):
    # Stored on its side: left half red, right half blue. Orientation 6 means
    # "turn 90 degrees clockwise to show it", so red ends up on top.
    im = Image.new("RGB", (240, 320), BLUE)
    im.paste(RED, (0, 0, 120, 320))
    exif = Image.Exif()
    exif[0x0112] = 6
    shown = kp.decode(convert(tmp_path, im, exif=exif))
    for x in (10, 310):
        assert shown.getpixel((x, 10)) == RED
        assert shown.getpixel((x, 230)) == BLUE


def test_cover_crops_the_centre(tmp_path):
    # 960x240: the middle third is what fits on the screen.
    im = Image.new("RGB", (960, 240), RED)
    im.paste(GREEN, (320, 0, 640, 240))
    shown = kp.decode(convert(tmp_path, im, "--fit", "cover"))
    for x in (3, 160, 316):
        assert shown.getpixel((x, 120)) == GREEN


def test_crop_place_for_faces():
    # 960x240: the crop is 320 wide and has 640 pixels to move along.
    place = lambda *faces: kp.face_centering(960, 240, list(faces))
    assert place() == (0.5, 0.5)
    assert place((450, 100, 60, 60)) == (0.5, 0.5)  # a face in the middle
    assert place((600, 100, 40, 40)) == (460 / 640, 0.5)
    assert place((20, 100, 40, 40)) == (0.0, 0.5)  # stops at the edge of the photo
    assert place((900, 100, 40, 40)) == (1.0, 0.5)
    # Two faces that fit in the crop: the middle of the pair.
    assert place((400, 100, 40, 40), (600, 90, 60, 60)) == (370 / 640, 0.5)
    # Too far apart: the bigger face wins, in any order.
    far = (100, 100, 40, 40), (700, 90, 60, 60)
    assert place(*far) == place(*reversed(far)) == (570 / 640, 0.5)
    # The middle face fits with the biggest one, the one on the left does not.
    assert place(*far, (560, 100, 50, 50)) == (500 / 640, 0.5)


def test_crop_place_leaves_room_for_hair():
    # 240x960: the crop is 180 high and has 780 pixels to move along.
    # A face from 400 to 500 is a head from 360 to 500.
    assert kp.face_centering(240, 960, [(100, 400, 100, 100)]) == (0.5, 340 / 780)
    assert kp.face_centering(240, 960, [(100, 10, 100, 100)]) == (0.5, 0.0)


def test_faces_move_the_crop(tmp_path, monkeypatch, capsys):
    # The green third is on the left, and so is the face.
    im = Image.new("RGB", (960, 240), RED)
    im.paste(GREEN, (0, 0, 320, 240))
    fake_faces(monkeypatch, [(130, 90, 60, 60)])
    shown = kp.decode(convert(tmp_path, im))
    for x in (3, 160, 316):
        assert shown.getpixel((x, 120)) == GREEN
    assert "1 face)" in capsys.readouterr().out

    shown = kp.decode(convert(tmp_path, im, "--no-faces"))
    assert shown.getpixel((160, 120)) == RED
    assert " s)\n" in capsys.readouterr().out  # no face count on the line


def test_contain_does_not_look_for_faces(tmp_path, monkeypatch):
    monkeypatch.setattr(kp, "Vision", object())
    monkeypatch.setattr(kp, "find_faces", lambda im: 1 / 0)
    convert(tmp_path, Image.new("RGB", (960, 240), GREEN), "--fit", "contain")


def test_no_face_detector_is_said_once(tmp_path, capsys):
    for name in ["a.png", "b.png"]:
        Image.new("RGB", (32, 24), RED).save(tmp_path / name)
    out = tmp_path / "out"
    assert kp.main(["convert", str(tmp_path), "--out", str(out)]) == 0
    assert capsys.readouterr().err.count("No face detector") == 1
    assert kp.main(["convert", str(tmp_path), "--out", str(out), "--no-faces"]) == 0
    assert capsys.readouterr().err == ""


def test_face_detector_error_fails_the_photo(tmp_path, monkeypatch, capsys):
    def broken(im):
        raise RuntimeError("face detector: no")

    monkeypatch.setattr(kp, "Vision", object())
    monkeypatch.setattr(kp, "find_faces", broken)
    Image.new("RGB", (32, 24), RED).save(tmp_path / "a.png")
    out = tmp_path / "out"
    assert kp.main(["convert", str(tmp_path / "a.png"), "--out", str(out)]) == 1
    assert "FAILED: face detector: no" in capsys.readouterr().err
    assert list(out.iterdir()) == []


def test_contain_adds_black_bars(tmp_path):
    # 960x240 becomes 320x80, with 80 black rows above and below.
    data = convert(tmp_path, Image.new("RGB", (960, 240), GREEN), "--fit", "contain")
    px = np.asarray(kp.decode(data))
    assert (px[:80] == 0).all() and (px[160:] == 0).all()
    assert (px[80:160] == GREEN).all()


def test_dither_beats_rounding_on_a_gradient():
    x = np.linspace(40, 90, 320)
    y = np.linspace(0, 20, 240)[:, None]
    grey = np.round(x + y).astype(np.uint8)
    source = Image.fromarray(np.dstack([grey, grey, grey]))

    def error(dither):
        shown = kp.decode(kp.encode(source, dither))
        blur = ImageFilter.GaussianBlur(2)
        a, b = (np.asarray(i.filter(blur), float) for i in (shown, source))
        return np.abs(a - b).mean()

    assert error(True) < error(False) / 2


def test_embedded_profile_is_used(tmp_path):
    # An sRGB profile with the red and green primaries swapped: a photo with
    # this profile and a red pixel value must come out green.
    srgb = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    swapped = (srgb.replace(b"rXYZ", b"tmp!").replace(b"gXYZ", b"rXYZ")
               .replace(b"tmp!", b"gXYZ"))
    im = Image.new("RGB", (320, 240), RED)
    r, g, b = kp.decode(convert(tmp_path, im, icc_profile=swapped)).getpixel((160, 120))
    assert g > 240 and r < 16 and b < 16


def test_broken_profile_is_ignored(tmp_path):
    im = Image.new("RGB", (320, 240), (200, 100, 50))
    assert convert(tmp_path, im, icc_profile=b"broken") == convert(tmp_path, im)


def test_transparent_becomes_black(tmp_path):
    im = Image.new("RGBA", (320, 240), (255, 255, 255, 0))
    assert convert(tmp_path, im) == bytes(153600)


def test_show_round_trip(tmp_path):
    noise = np.random.default_rng(1).integers(0, 256, (240, 320, 3), np.uint8)
    data = convert(tmp_path, Image.fromarray(noise), "--preview")
    png = tmp_path / "shown.png"
    assert kp.main(["show", str(tmp_path / "out" / "in.565"), "--out", str(png)]) == 0
    with Image.open(png) as shown, Image.open(tmp_path / "out" / "in.png") as preview:
        assert shown.size == (320, 240)
        assert shown.tobytes() == preview.tobytes()
        # The PNG holds exact panel colors, so encoding it again gives the same file.
        assert kp.encode(shown, dither=True) == data
        assert kp.encode(shown, dither=False) == data


def test_preview_never_replaces_an_original(tmp_path):
    source = tmp_path / "a.png"
    Image.new("RGB", (32, 24), RED).save(source)
    before = source.read_bytes()
    with pytest.raises(SystemExit):
        kp.main(["convert", str(source), "--out", str(tmp_path), "--preview"])
    assert source.read_bytes() == before


def test_upload(tmp_path, monkeypatch, capsys):
    for name in ["a.565", "b.565", "c.565", "Bad_Name.565"]:
        (tmp_path / name).write_bytes(bytes(153600))
    (tmp_path / "short.565").write_bytes(b"123")
    calls = []

    def fake_run(cmd, **_):
        calls.append(cmd)
        return subprocess.CompletedProcess(cmd, 1 if "b.565" in cmd[4] else 0)

    monkeypatch.setattr(kp.subprocess, "run", fake_run)
    upload = ["upload", str(tmp_path), "--bucket", "kitchen-photos"]
    assert kp.main([*upload, "--dry-run"]) == 0
    assert calls == []
    assert capsys.readouterr().out.count("wrangler r2 object put") == 3

    assert kp.main(upload) == 1  # b fails, so c is never sent
    assert [c[4] for c in calls] == ["kitchen-photos/a.565", "kitchen-photos/b.565"]
    assert calls[0] == [
        "wrangler", "r2", "object", "put", "kitchen-photos/a.565",
        "--file", str(tmp_path / "a.565"), "--remote",
        "--content-type", "application/octet-stream"]
