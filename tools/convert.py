#!/usr/bin/env python3
"""Convert the OpenFlexure focal stacks into raw grey frames plus an index.

Reads three archives in place (never unpacks them to disk):
  tile_example.zip  100 blood-smear tiles, 9 full-resolution JPEGs each
  zea.zip           stack 8, uses the <z>_SD.jpeg copies
  USAF.zip          stack 11, uses the <z>_SD.jpeg copies

Writes into --out:
  <stack>/.../<z>.raw  one file per plane: 832 x 624 bytes, 8-bit grey, row by row, no header
  index.txt            one line per plane, for C code (plain text, whitespace separated)
  index.json           the same content, for people

Every z is the absolute stage height in steps, taken from the file name and, for blood tiles,
checked against the tile's data.json. Nothing is renumbered from zero.

See docs/notes/dataset-layout.md for the archive layout this relies on.
"""
import argparse
import io
import json
import os
import re
import subprocess
import sys
import zipfile

import numpy as np
from PIL import Image

WIDTH = 832
HEIGHT = 624

TILE_ZIP = "tile_example.zip"
TILE_ROOT = "tile_example"
TILE_STACK = "tile_example"

# (archive file, folder inside the archive, stack name used in the index)
SD_STACKS = [
    ("zea.zip", "8", "zea/8"),
    ("USAF.zip", "11", "USAF/11"),
]

GREY_METHOD = "Pillow convert('L'): L = R*299/1000 + G*587/1000 + B*114/1000 (ITU-R 601-2 luma)"
METHOD_TILE = (
    "full-resolution JPEG -> grey (" + GREY_METHOD + ") -> box filter to 832x624: each output "
    "pixel is the mean of the block of source pixels whose row is in "
    "[floor(r*H/624), floor((r+1)*H/624)) and column in [floor(c*W/832), floor((c+1)*W/832)), "
    "rounded half up"
)
METHOD_SD = "OpenFlexure's own <z>_SD.jpeg (checked 832x624) -> grey (" + GREY_METHOD + "), no resize"

COLUMNS = ["stack", "tile_x", "tile_y", "plane", "z_steps", "z_um", "width", "height", "file"]

TILE_DIR_RE = re.compile(r"^(-?\d+)_(-?\d+)$")
TILE_IMG_RE = re.compile(r"^(-?\d+)\.jpeg$")
SD_IMG_RE = re.compile(r"^(-?\d+)_SD\.jpeg$")


class ConvertError(Exception):
    """A problem in the data that must stop the conversion."""


# ---------------------------------------------------------------- image work

def box_downscale(grey, out_w=WIDTH, out_h=HEIGHT):
    """Shrink a 2-D uint8 array to out_h x out_w by averaging blocks of pixels.

    Output row r covers source rows floor(r*H/out_h) up to (not including)
    floor((r+1)*H/out_h); columns the same way. Every source pixel falls in exactly one
    block and counts once. The block mean is rounded half up to an integer.
    """
    h, w = grey.shape
    if h < out_h or w < out_w:
        raise ConvertError(f"image {w}x{h} is smaller than {out_w}x{out_h}")
    row_edges = (np.arange(out_h + 1) * h) // out_h
    col_edges = (np.arange(out_w + 1) * w) // out_w
    a = grey.astype(np.int64)
    # Sum each band of rows, then each band of columns inside it.
    sums = np.add.reduceat(a, row_edges[:-1], axis=0)
    sums = np.add.reduceat(sums, col_edges[:-1], axis=1)
    counts = np.outer(np.diff(row_edges), np.diff(col_edges))
    # Round half up with integers only: floor((2*sum + count) / (2*count)).
    out = (2 * sums + counts) // (2 * counts)
    return out.astype(np.uint8)


def to_grey(jpeg_bytes):
    """Decode JPEG bytes held in memory and return a 2-D uint8 grey array."""
    with Image.open(io.BytesIO(jpeg_bytes)) as im:
        return np.asarray(im.convert("L"), dtype=np.uint8)


def write_frame(path, grey):
    """Write one frame as raw bytes. Written to a .tmp file first, then renamed."""
    if grey.shape != (HEIGHT, WIDTH) or grey.dtype != np.uint8:
        raise ConvertError(f"{path}: frame is {grey.shape} {grey.dtype}, expected ({HEIGHT}, {WIDTH}) uint8")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(grey.tobytes())
    os.replace(tmp, path)


# ---------------------------------------------------------------- archive scanning

def scan_tiles(zf):
    """Return a list of tiles: (x, y, [(z, member name), ...] sorted by z).

    Checks, stopping with ConvertError on any mismatch:
      - folder name x_y equals data.json overall.location
      - exactly one stack_N in data.json has result "success"
      - every image file's z is in that stack's heights list
    """
    images = {}   # folder -> list of (z, member)
    jsons = {}    # folder -> member
    for name in zf.namelist():
        parts = name.split("/")
        if len(parts) != 3 or parts[0] != TILE_ROOT or not parts[2]:
            continue
        folder, leaf = parts[1], parts[2]
        if not TILE_DIR_RE.match(folder):
            raise ConvertError(f"{TILE_ZIP}: unexpected folder name {folder!r}")
        m = TILE_IMG_RE.match(leaf)
        if m:
            images.setdefault(folder, []).append((int(m.group(1)), name))
        elif leaf == "data.json":
            jsons[folder] = name
        else:
            raise ConvertError(f"{TILE_ZIP}: unexpected file {name!r}")

    if not images:
        raise ConvertError(f"{TILE_ZIP}: no tile images found under {TILE_ROOT}/")

    tiles = []
    for folder in sorted(set(images) | set(jsons)):
        if folder not in images:
            raise ConvertError(f"{TILE_ZIP}: tile {folder} has data.json but no images")
        if folder not in jsons:
            raise ConvertError(f"{TILE_ZIP}: tile {folder} has no data.json")
        m = TILE_DIR_RE.match(folder)
        x, y = int(m.group(1)), int(m.group(2))
        data = json.loads(zf.read(jsons[folder]))

        location = data.get("overall", {}).get("location")
        if not isinstance(location, list) or list(location) != [x, y]:
            raise ConvertError(
                f"{TILE_ZIP}: tile {folder}: folder name says x={x}, y={y} "
                f"but data.json overall.location is {location!r}")

        good = [k for k in data if k.startswith("stack_") and data[k].get("result") == "success"]
        if len(good) != 1:
            raise ConvertError(
                f"{TILE_ZIP}: tile {folder}: expected one stack with result 'success' "
                f"in data.json, found {len(good)}")
        heights = data[good[0]].get("heights")
        if not isinstance(heights, list):
            raise ConvertError(f"{TILE_ZIP}: tile {folder}: {good[0]}.heights is not a list")

        planes = sorted(images[folder])
        zs = [z for z, _ in planes]
        if len(set(zs)) != len(zs):
            raise ConvertError(f"{TILE_ZIP}: tile {folder}: two image files share a z")
        missing = [z for z in zs if z not in heights]
        if missing:
            raise ConvertError(
                f"{TILE_ZIP}: tile {folder}: file name z {missing} not in data.json "
                f"{good[0]}.heights {heights}")
        tiles.append((x, y, planes))
    tiles.sort(key=lambda t: (t[0], t[1]))
    return tiles


def scan_sd_stack(zf, archive, folder):
    """Return [(z, member name), ...] of the <z>_SD.jpeg files in folder, sorted by z."""
    planes = []
    for name in zf.namelist():
        parts = name.split("/")
        if len(parts) == 2 and parts[0] == folder:
            m = SD_IMG_RE.match(parts[1])
            if m:
                planes.append((int(m.group(1)), name))
    if not planes:
        raise ConvertError(f"{archive}: no {folder}/<z>_SD.jpeg files found")
    planes.sort()
    zs = [z for z, _ in planes]
    if len(set(zs)) != len(zs):
        raise ConvertError(f"{archive}: two _SD files share a z")
    return planes


# ---------------------------------------------------------------- index

def git_commit():
    """Commit of the repository this script lives in, with -dirty if files are changed."""
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        sha = subprocess.run(["git", "-C", here, "rev-parse", "HEAD"], capture_output=True,
                             text=True, check=True).stdout.strip()
        # --no-optional-locks: do not let git refresh (write) its own index file.
        dirty = subprocess.run(["git", "--no-optional-locks", "-C", here, "status", "--porcelain"],
                               capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"
    return sha + ("-dirty" if dirty else "")


def z_um(z, um_per_step):
    """Stage height in micrometres, rounded to 4 decimal places."""
    return round(z * um_per_step, 4)


def write_index(out, header, rows):
    """Write index.txt and index.json (each via a .tmp file and rename)."""
    lines = [
        "# ClearSweep frame index, written by tools/convert.py",
        f"# git_commit: {header['git_commit']}",
        f"# options: {header['options']}",
        f"# um_per_step: {header['um_per_step']}",
        f"# frame_format: {header['frame_format']}",
    ]
    for stack, info in header["stacks"].items():
        lines.append(f"# method {stack}: {info['method']}")
        lines.append(f"# source {stack}: {info['source']}")
    lines.append(f"# planes: {len(rows)}")
    lines.append("# columns: " + " ".join(COLUMNS))
    for r in rows:
        lines.append(" ".join(f"{r[c]:.4f}" if c == "z_um" else str(r[c]) for c in COLUMNS))
    txt = os.path.join(out, "index.txt")
    with open(txt + ".tmp", "w") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(txt + ".tmp", txt)

    js = os.path.join(out, "index.json")
    with open(js + ".tmp", "w") as f:
        json.dump({"header": header, "planes": rows}, f, indent=1)
        f.write("\n")
    os.replace(js + ".tmp", js)


# ---------------------------------------------------------------- main work

def convert(raw, out, um_per_step, log=print):
    raw = os.path.realpath(raw)
    out = os.path.realpath(out)
    if out == raw or out.startswith(raw + os.sep):
        raise ConvertError(f"--out {out} is inside --raw {raw}; refusing to write there")
    if not (um_per_step > 0):
        raise ConvertError("--um-per-step must be greater than 0")

    rows = []
    stacks = {}

    # Open every archive and scan all names first, so a data problem stops the run
    # before any frame is written.
    tile_zf = zipfile.ZipFile(os.path.join(raw, TILE_ZIP))
    tiles = scan_tiles(tile_zf)
    sd = []
    for archive, folder, stack in SD_STACKS:
        zf = zipfile.ZipFile(os.path.join(raw, archive))
        sd.append((zf, archive, folder, stack, scan_sd_stack(zf, archive, folder)))

    os.makedirs(out, exist_ok=True)

    # Blood tiles: full-resolution JPEG -> grey -> box filter.
    stacks[TILE_STACK] = {"method": METHOD_TILE, "source": f"{TILE_ZIP} {TILE_ROOT}/<x>_<y>/<z>.jpeg"}
    for n, (x, y, planes) in enumerate(tiles):
        for plane, (z, member) in enumerate(planes):
            grey = box_downscale(to_grey(tile_zf.read(member)))
            rel = f"{TILE_STACK}/{x}_{y}/{z}.raw"
            write_frame(os.path.join(out, rel), grey)
            rows.append({"stack": TILE_STACK, "tile_x": x, "tile_y": y, "plane": plane,
                         "z_steps": z, "z_um": z_um(z, um_per_step),
                         "width": WIDTH, "height": HEIGHT, "file": rel})
        log(f"{TILE_STACK} tile {n + 1}/{len(tiles)} ({x}_{y}): {len(planes)} planes")
    tile_zf.close()

    # zea/8 and USAF/11: OpenFlexure's own _SD copies -> grey. Tile x, y are 0 (one stack).
    for zf, archive, folder, stack, planes in sd:
        stacks[stack] = {"method": METHOD_SD, "source": f"{archive} {folder}/<z>_SD.jpeg"}
        for plane, (z, member) in enumerate(planes):
            grey = to_grey(zf.read(member))
            if grey.shape != (HEIGHT, WIDTH):
                raise ConvertError(
                    f"{archive}: {member} is {grey.shape[1]}x{grey.shape[0]}, expected {WIDTH}x{HEIGHT}")
            rel = f"{stack}/{z}.raw"
            write_frame(os.path.join(out, rel), grey)
            rows.append({"stack": stack, "tile_x": 0, "tile_y": 0, "plane": plane,
                         "z_steps": z, "z_um": z_um(z, um_per_step),
                         "width": WIDTH, "height": HEIGHT, "file": rel})
        log(f"{stack}: {len(planes)} planes")
        zf.close()

    header = {
        "git_commit": git_commit(),
        "options": f"--raw {raw} --out {out} --um-per-step {um_per_step}",
        "um_per_step": um_per_step,
        "frame_format": f"{WIDTH}x{HEIGHT} bytes, 8-bit grey, row by row from the top, no header",
        "tile_xy_note": "tile_x and tile_y are 0 for zea/8 and USAF/11 (single stacks)",
        "stacks": stacks,
        "counts": {s: sum(1 for r in rows if r["stack"] == s) for s in stacks},
    }
    write_index(out, header, rows)
    return header, rows


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--raw", required=True, help="folder holding tile_example.zip, zea.zip, USAF.zip")
    p.add_argument("--out", required=True, help="folder to write frames and index into")
    p.add_argument("--um-per-step", type=float, default=0.05,
                   help="micrometres per stage step (default 0.05, not yet confirmed)")
    args = p.parse_args(argv)
    try:
        header, rows = convert(args.raw, args.out, args.um_per_step)
    except (ConvertError, OSError, zipfile.BadZipFile) as e:
        print(f"convert.py: STOPPED: {e}", file=sys.stderr)
        return 1
    for s, n in header["counts"].items():
        print(f"{s}: {n} planes")
    print(f"total: {len(rows)} planes, index in {os.path.join(args.out, 'index.txt')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
