# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "pillow>=11",
#   "pillow-heif>=0.21",
#   "numpy>=2",
# ]
# ///
"""Turn photos into raw RGB565 files for the kitchen board (320x240), and upload them to R2.

    uv run kitchen_photos.py convert ~/Pictures/fridge --out out --preview
    uv run kitchen_photos.py upload out --bucket kitchen-photos --dry-run
    uv run kitchen_photos.py show out/beach.565

A .565 file is 240 rows of 320 pixels, 2 bytes per pixel, high byte first.
The board copies it to the screen as it is. See README.md.
"""

from __future__ import annotations

import argparse
import io
import re
import shlex
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageCms, ImageEnhance, ImageOps

try:
    from pillow_heif import register_heif_opener
    register_heif_opener()
except ImportError:  # only HEIC needs it, and the tests run without it
    pass

WIDTH, HEIGHT = 320, 240
FILE_SIZE = WIDTH * HEIGHT * 2
EXTENSIONS = {".jpg", ".jpeg", ".png", ".heic", ".webp"}
NAME_MAX = 40
NAME_RE = re.compile(r"[a-z0-9-]{1,40}\.565")

# The 8-bit value the panel shows for each 5-bit and 6-bit code (bit replication).
SHOWN5 = np.array([(c << 3) | (c >> 2) for c in range(32)], np.uint8)
SHOWN6 = np.array([(c << 2) | (c >> 4) for c in range(64)], np.uint8)


def nearest_codes(shown: np.ndarray) -> np.ndarray:
    """For each 8-bit value, the code whose shown value is closest."""
    values = np.arange(256)[:, None]
    return np.abs(values - shown.astype(int)).argmin(axis=1).astype(np.uint8)


CHANNELS = [(SHOWN5, nearest_codes(SHOWN5)),
            (SHOWN6, nearest_codes(SHOWN6)),
            (SHOWN5, nearest_codes(SHOWN5))]


# --- Image steps ---

def to_srgb(im: Image.Image) -> Image.Image:
    """Any image -> RGB in sRGB. Transparent parts become black."""
    icc = im.info.get("icc_profile")
    if im.has_transparency_data:
        rgba = im.convert("RGBA")
        im = Image.new("RGB", im.size)
        im.paste(rgba, mask=rgba.getchannel("A"))
    elif im.mode == "P":
        im = im.convert("RGB")
    if icc:
        try:
            return ImageCms.profileToProfile(
                im, ImageCms.ImageCmsProfile(io.BytesIO(icc)),
                ImageCms.createProfile("sRGB"), outputMode="RGB")
        except (ImageCms.PyCMSError, OSError, ValueError):
            pass  # broken or odd profile: use the plain values
    return im.convert("RGB")


def resize(im: Image.Image, fit: str) -> Image.Image:
    """cover: fills the screen, centre crop. contain: fits inside it (no bars yet)."""
    size = (WIDTH, HEIGHT)
    if fit == "contain":
        return ImageOps.contain(im, size, Image.Resampling.LANCZOS)
    return ImageOps.fit(im, size, Image.Resampling.LANCZOS)


def tone(im: Image.Image, saturation: float, contrast: float, gamma: float) -> Image.Image:
    """1.0 changes nothing. A gamma above 1 makes the mid tones brighter."""
    if saturation != 1.0:
        im = ImageEnhance.Color(im).enhance(saturation)
    if contrast != 1.0:
        im = ImageEnhance.Contrast(im).enhance(contrast)
    if gamma != 1.0:
        im = im.point([round(255 * (v / 255) ** (1 / gamma)) for v in range(256)] * 3)
    return im


def diffuse(plane: np.ndarray, shown: np.ndarray, nearest: np.ndarray) -> np.ndarray:
    """Floyd-Steinberg on one channel, in serpentine order. Returns the codes."""
    # Each pixel depends on the one before, so numpy cannot do this in one go.
    # Plain Python lists are faster than numpy for access one by one.
    shown, nearest = shown.tolist(), nearest.tolist()
    height, width = plane.shape
    out = []
    below = [0.0] * (width + 2)  # one spare cell at each end
    for y, row in enumerate(plane.tolist()):
        here, below = below, [0.0] * (width + 2)
        codes = [0] * width
        step = -1 if y % 2 else 1
        ahead = 0.0
        for x in (range(width) if step == 1 else range(width - 1, -1, -1)):
            want = min(255.0, max(0.0, row[x] + ahead + here[x + 1]))
            code = codes[x] = nearest[int(want + 0.5)]
            error = (want - shown[code]) / 16
            ahead = error * 7
            below[x + 1 - step] += error * 3
            below[x + 1] += error * 5
            below[x + 1 + step] += error
        out.append(codes)
    return np.array(out, np.uint16)


def encode(im: Image.Image, dither: bool = True) -> bytes:
    """RGB image, at most 320x240 -> the bytes of a .565 file, centred on black."""
    pixels = np.asarray(im)
    r, g, b = (
        diffuse(pixels[..., c], shown, nearest) if dither
        else nearest[pixels[..., c]].astype(np.uint16)
        for c, (shown, nearest) in enumerate(CHANNELS))
    screen = np.zeros((HEIGHT, WIDTH), np.uint16)
    top, left = (HEIGHT - im.height) // 2, (WIDTH - im.width) // 2
    screen[top:top + im.height, left:left + im.width] = (r << 11) | (g << 5) | b
    return screen.astype(">u2").tobytes()


def decode(data: bytes) -> Image.Image:
    """The bytes of a .565 file -> the RGB image the panel shows."""
    if len(data) != FILE_SIZE:
        raise ValueError(f"{len(data)} bytes, expected {FILE_SIZE}")
    px = np.frombuffer(data, ">u2").reshape(HEIGHT, WIDTH)
    return Image.fromarray(np.dstack(
        [SHOWN5[px >> 11], SHOWN6[(px >> 5) & 63], SHOWN5[px & 31]]))


def convert_photo(path: Path, fit: str = "cover", dither: bool = True,
                  saturation: float = 1.10, contrast: float = 1.05,
                  gamma: float = 1.0) -> bytes:
    with Image.open(path) as im:
        im = to_srgb(ImageOps.exif_transpose(im))
    return encode(tone(resize(im, fit), saturation, contrast, gamma), dither)


# --- Files ---

def output_name(stem: str, used: set[str]) -> str:
    """A safe name without extension that is not in `used`. Adds it to `used`."""
    base = re.sub(r"[^a-z0-9]+", "-", stem.lower()).strip("-")[:NAME_MAX].strip("-")
    base = base or "photo"  # nothing left, for example a name in Japanese
    name, n = base, 2
    while name in used:
        suffix = f"-{n}"
        name = base[:NAME_MAX - len(suffix)].rstrip("-") + suffix
        n += 1
    used.add(name)
    return name


def find_photos(inputs: list[Path]) -> list[Path]:
    photos = []
    for path in inputs:
        if path.is_dir():
            photos += sorted(p for p in path.iterdir()
                             if p.is_file() and p.suffix.lower() in EXTENSIONS
                             and not p.name.startswith("."))
        elif not path.is_file():
            raise SystemExit(f"Not found: {path}")
        elif path.suffix.lower() not in EXTENSIONS:
            raise SystemExit(f"Not a supported image type: {path}")
        else:
            photos.append(path)
    # The same photo can come from a folder and from its own path.
    return list({p.resolve(): p for p in photos}.values())


def cmd_convert(args: argparse.Namespace) -> int:
    photos = find_photos(args.inputs)
    if not photos:
        print("No photos found.", file=sys.stderr)
        return 1
    if args.preview and args.out.resolve() in {p.resolve().parent for p in photos}:
        raise SystemExit("With --preview, --out must not be a folder with the original "
                         "photos: a preview could replace a PNG original.")
    args.out.mkdir(parents=True, exist_ok=True)
    used: set[str] = set()
    failed = 0
    start = time.perf_counter()
    for photo in photos:
        t = time.perf_counter()
        name = output_name(photo.stem, used)
        try:
            data = convert_photo(photo, args.fit, args.dither,
                                 args.saturation, args.contrast, args.gamma)
        except Exception as e:  # one bad photo must not stop the others
            print(f"{photo}: FAILED: {e}", file=sys.stderr)
            failed += 1
            continue
        target = args.out / f"{name}.565"
        target.write_bytes(data)
        if args.preview:
            decode(data).save(target.with_suffix(".png"))
        print(f"{photo.name} -> {target} ({time.perf_counter() - t:.2f} s)")
    print(f"{len(photos) - failed} converted, {failed} failed, "
          f"{time.perf_counter() - start:.1f} s")
    return 1 if failed else 0


def cmd_upload(args: argparse.Namespace) -> int:
    if not args.dir.is_dir():
        raise SystemExit(f"Not a folder: {args.dir}")
    files = []
    for path in sorted(args.dir.glob("*.565")):
        if path.stat().st_size != FILE_SIZE:
            print(f"Skipped {path.name}: not {FILE_SIZE} bytes", file=sys.stderr)
        elif not NAME_RE.fullmatch(path.name):
            print(f"Skipped {path.name}: name not allowed", file=sys.stderr)
        else:
            files.append(path)
    if not files:
        print("No .565 files to upload.", file=sys.stderr)
        return 1
    for done, path in enumerate(files):
        cmd = ["wrangler", "r2", "object", "put", f"{args.bucket}/{path.name}",
               "--file", str(path), "--remote",
               "--content-type", "application/octet-stream"]
        print(shlex.join(cmd), flush=True)
        if args.dry_run:
            continue
        try:
            # wrangler writes straight to the terminal, so its errors are visible.
            code = subprocess.run(cmd).returncode
        except FileNotFoundError:
            raise SystemExit("wrangler not found. Install it: npm install -g wrangler")
        if code:
            print(f"Upload of {path.name} failed (exit {code}). "
                  f"{done} of {len(files)} uploaded.", file=sys.stderr)
            return 1
    print(f"Dry run: {len(files)} to upload, nothing sent." if args.dry_run
          else f"{len(files)} uploaded.")
    return 0


def cmd_show(args: argparse.Namespace) -> int:
    out = args.out or args.file.with_suffix(".png")
    try:
        decode(args.file.read_bytes()).save(out)
    except (OSError, ValueError) as e:
        raise SystemExit(f"{args.file}: {e}")
    print(out)
    return 0


def positive(text: str) -> float:
    value = float(text)
    if not 0 < value < 100:
        raise argparse.ArgumentTypeError("must be more than 0 and less than 100")
    return value


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Photos for the kitchen board.")
    sub = parser.add_subparsers(required=True)

    p = sub.add_parser("convert", help="photos to .565 files")
    p.add_argument("inputs", nargs="+", type=Path, metavar="file-or-folder")
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--preview", action="store_true",
                   help="also write a PNG with what the panel will show")
    p.add_argument("--fit", choices=["cover", "contain"], default="cover")
    p.add_argument("--no-dither", dest="dither", action="store_false")
    p.add_argument("--saturation", type=positive, default=1.10)
    p.add_argument("--contrast", type=positive, default=1.05)
    p.add_argument("--gamma", type=positive, default=1.0,
                   help="above 1 makes the mid tones brighter")
    p.set_defaults(run=cmd_convert)

    p = sub.add_parser("upload", help="put the .565 files in R2 with wrangler")
    p.add_argument("dir", type=Path)
    p.add_argument("--bucket", required=True)
    p.add_argument("--dry-run", action="store_true", help="only print the commands")
    p.set_defaults(run=cmd_upload)

    p = sub.add_parser("show", help="a .565 file to PNG")
    p.add_argument("file", type=Path)
    p.add_argument("--out", type=Path, help="default: next to the file")
    p.set_defaults(run=cmd_show)

    args = parser.parse_args(argv)
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
