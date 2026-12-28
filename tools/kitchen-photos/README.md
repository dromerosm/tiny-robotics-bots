# Photos for the kitchen board

This tool gets photos ready for the fridge board, an M5Stack CoreS3 Lite that shows them as a slideshow. The board copies each file straight to its screen, so all the image work happens here, on the computer: crop, resize, colors and dithering.

| | |
| --- | --- |
| **Reads** | JPEG, PNG, HEIC (iPhone) and WebP |
| **Writes** | Raw RGB565 files, 320x240 |
| **Needs** | [uv](https://docs.astral.sh/uv/). It installs the Python packages the first time. To upload, also [wrangler](https://developers.cloudflare.com/workers/wrangler/), logged in to your Cloudflare account |
| **Faces** | On a Mac, it looks for faces and crops around them. On other systems it crops around the center |

## How the pieces fit

```
photos -> this tool -> R2 bucket kitchen-photos -> Worker workers/kitchen -> the board
```

The bucket is private. The board asks the Worker for the list (`GET /photos`) and then for each photo (`GET /photos/<name>`).

## Use

Run these from the root of the repo. Keep your photos outside the repo, or in `tools/kitchen-photos/photos/`: git ignores that folder, and `out/` too.

### 1. Convert

```bash
uv run tools/kitchen-photos/kitchen_photos.py convert ~/Pictures/fridge --out tools/kitchen-photos/out --preview
```

You can give files, folders or both. It does not look inside subfolders. If one photo fails, it goes on with the others and ends with exit code 1.

| Option | Default | What it does |
| --- | --- | --- |
| `--preview` | off | Also writes a PNG made from the `.565` file, with the exact colors sent to the panel. `--out` cannot be a folder with the original photos |
| `--fit` | `cover` | `cover` fills the screen and crops the rest. `contain` shows the whole photo, with black bars |
| `--no-faces` | off | Crops around the center and does not look for faces |
| `--no-dither` | off | Rounds each color to the nearest one, with no dithering |
| `--saturation` | 1.10 | 1.0 changes nothing |
| `--contrast` | 1.05 | 1.0 changes nothing |
| `--gamma` | 1.0 | Above 1 makes the mid tones brighter, below 1 makes them darker |

The default colors are a little stronger than the original, because a small IPS panel looks a bit flat.

### Faces

The screen is 4:3. A photo with another shape, like a 16:9 phone photo, loses its sides with `cover`. A crop around the center can then cut a face that is near the edge.

On a Mac, the tool looks for faces first and moves the crop so that they are in the middle of it. The crop stops at the edge of the photo. It also leaves room above each face for the hair. If the faces are too far apart to fit in one crop, it starts from the biggest one and adds the others that still fit.

Each line says how many faces it found:

```
IMG_1234.jpeg -> tools/kitchen-photos/out/img-1234.565 (0.26 s, 2 faces)
```

With 0 faces the crop stays in the center, the same as with `--no-faces`. Look at the previews before you upload.

The detector is the one that comes with macOS (the Vision framework). It runs on your computer and the photo is not sent anywhere. Linux and Windows have no detector here: the tool says so once and crops around the center.

### 2. Upload

```bash
uv run tools/kitchen-photos/kitchen_photos.py upload tools/kitchen-photos/out --bucket kitchen-photos --dry-run
uv run tools/kitchen-photos/kitchen_photos.py upload tools/kitchen-photos/out --bucket kitchen-photos
```

It runs `wrangler r2 object put` for each `.565` file and prints each command. `--dry-run` only prints them. It skips files with a wrong size or name, and stops at the first upload that fails.

A file with the same name replaces the one in the bucket. Names are only unique inside one `convert` run, so give two different photos different names. The tool never deletes photos from the bucket.

The board keeps the photos in memory and knows them by name. If you replace a photo and keep its name, the board shows the new one after its next restart.

### 3. Check a file

```bash
uv run tools/kitchen-photos/kitchen_photos.py show tools/kitchen-photos/out/beach.565 --out beach.png
```

Without `--out`, the PNG goes next to the `.565` file.

## File format

| | |
| --- | --- |
| **Size** | Exactly 153600 bytes. There is no header |
| **Order** | 240 rows from top to bottom, 320 pixels per row from left to right |
| **Pixel** | 2 bytes, RGB565: 5 bits red, 6 bits green, 5 bits blue |
| **Byte order** | Big-endian, high byte first. This is the order the screen (ILI9342C) takes |
| **Name** | `^[a-z0-9-]{1,40}\.565$` |

Pure red is `F8 00`, pure green is `07 E0` and pure blue is `00 1F`.

The name comes from the photo: `IMG_1234 (Edited).HEIC` gives `img-1234-edited.565`. If two photos in one run get the same name, the second one ends in `-2`. A name with no letters `a-z` or digits becomes `photo`.

## Why dithering

A photo has 256 levels of each color. The panel has 32 levels of red and blue, and 64 of green. With plain rounding, a sky or a wall turns into bands with visible edges.

Dithering mixes pixels of the two nearest levels, and from a normal distance the eye sees the color in between. The tool uses Floyd-Steinberg: it passes the error of each pixel to the pixels next to it. It changes direction on every row, so the pattern does not lean to one side. The error is measured against the color the panel really shows for each code.

## Privacy

Phone photos often carry the GPS position of the place, the date and the phone model. The `.565` file has only pixels, so none of that gets out. The previews have no metadata either. The file name does come from the original name, so do not put private details in it.

The face detector only gives the place of each face. It does not say who it is, and the tool keeps nothing about it.

The photos go to a private bucket. Never add them to this repo, which is public. The `out/` folder is in `.gitignore`.

## Tests

```bash
uv run --with pytest --with pillow --with numpy pytest tools/kitchen-photos
```

The tests make their own images and never call Cloudflare. They give the tool made-up face boxes, so the detector of macOS is not tested here: the repo has no photo with a face.
