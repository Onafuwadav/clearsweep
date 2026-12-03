#!/usr/bin/env python3
"""Convert the OpenFlexure focal stacks into raw grey frames plus an index.

Reads three archives in place (never unpacks them to disk):
  tile_example.zip  100 blood-smear tiles, 9 full-resolution JPEGs each
  zea.zip           stack 8, uses the <z>_SD.jpeg copies
  USAF.zip          stack 11, uses the <z>_SD.jpeg copies

Produces the folder --out holding:
  <stack>/.../<z>.raw  one file per plane: 832 x 624 bytes, 8-bit grey, row by row, no header
  index.txt            one line per plane, for C code (plain text, whitespace separated)
  index.json           the same content, for people

Everything is first written into a fresh temporary folder next to --out and checked there.
Only then does that folder replace --out, so the frames and the index always come from the
same run and no frame from an older run survives. Any problem stops the run with
"convert.py: STOPPED: ..." and leaves --out as it was.

Every z is the absolute stage height in steps, taken from the file name and, for blood tiles,
checked against the tile's data.json. Nothing is renumbered from zero.

See docs/notes/dataset-layout.md for the archive layout this relies on.
"""
import argparse
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

import numpy as np
from PIL import Image

WIDTH = 832
HEIGHT = 624
FRAME_BYTES = WIDTH * HEIGHT

TILE_ZIP = "tile_example.zip"
TILE_ROOT = "tile_example"
TILE_STACK = "tile_example"
TILE_PLANES = 9        # every blood tile must have exactly this many images
TILE_SPACING = 10      # steps between neighbouring planes of a blood tile

# (archive file, folder inside the archive, stack name used in the index, steps between planes)
SD_STACKS = [
    ("zea.zip", "8", "zea/8", 20),
    ("USAF.zip", "11", "USAF/11", 50),
]

INDEX_FIRST_LINE = "# ClearSweep frame index, written by tools/convert.py"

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
SHA_RE = re.compile(r"^[0-9a-f]{40}$")


class ConvertError(Exception):
    """A problem that must stop the conversion."""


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


def jpeg_size(zf, member):
    """(width, height) of a JPEG inside a zip, read from its header without decoding pixels."""
    with zf.open(member) as f, Image.open(f) as im:
        return im.size


def write_frame(path, grey):
    """Write one frame as raw bytes."""
    if grey.shape != (HEIGHT, WIDTH) or grey.dtype != np.uint8:
        raise ConvertError(f"{path}: frame is {grey.shape} {grey.dtype}, expected ({HEIGHT}, {WIDTH}) uint8")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(grey.tobytes())


# ---------------------------------------------------------------- archive scanning

def check_spacing(where, zs, spacing):
    """Stop unless the sorted heights zs are exactly `spacing` steps apart."""
    gaps = sorted({b - a for a, b in zip(zs, zs[1:])})
    if gaps and gaps != [spacing]:
        raise ConvertError(f"{where}: planes must be {spacing} steps apart, found gaps {gaps} in z {zs}")


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def parse_tile_json(where, raw_bytes):
    """Read one tile's data.json and return (location, heights of the successful stack).

    Anything malformed (not JSON, a missing key, a wrong type) is a ConvertError naming it.
    """
    try:
        data = json.loads(raw_bytes)
    except (ValueError, UnicodeDecodeError) as e:
        raise ConvertError(f"{where}: data.json is not valid JSON ({e})") from None
    if not isinstance(data, dict):
        raise ConvertError(f"{where}: data.json top level is not an object")

    overall = data.get("overall")
    if not isinstance(overall, dict):
        raise ConvertError(f"{where}: data.json has no 'overall' object")
    location = overall.get("location")
    if not (isinstance(location, list) and len(location) == 2 and all(is_int(v) for v in location)):
        raise ConvertError(f"{where}: data.json overall.location is {location!r}, expected [x, y] integers")

    stacks = [k for k in data if k.startswith("stack_")]
    if not stacks:
        raise ConvertError(f"{where}: data.json has no stack_N objects")
    good = []
    for k in stacks:
        s = data[k]
        if not isinstance(s, dict):
            raise ConvertError(f"{where}: data.json {k} is not an object")
        if not isinstance(s.get("result"), str):
            raise ConvertError(f"{where}: data.json {k}.result is missing or not a string")
        if s["result"] == "success":
            good.append(k)
    if len(good) != 1:
        raise ConvertError(f"{where}: expected one stack with result 'success' in data.json, found {len(good)}")
    heights = data[good[0]].get("heights")
    if not (isinstance(heights, list) and all(is_int(v) for v in heights)):
        raise ConvertError(f"{where}: data.json {good[0]}.heights is not a list of integers")
    return location, heights


def scan_tiles(zf):
    """Return a list of tiles: (x, y, [(z, member name), ...] sorted by z).

    Stops with ConvertError unless, for every tile:
      - it has a data.json that parses (see parse_tile_json)
      - folder name x_y equals data.json overall.location
      - it has exactly TILE_PLANES images, TILE_SPACING steps apart
      - every image file's z is in the successful stack's heights list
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
        where = f"{TILE_ZIP}: tile {folder}"
        if folder not in images:
            raise ConvertError(f"{where} has data.json but no images")
        if folder not in jsons:
            raise ConvertError(f"{where} has no data.json")
        m = TILE_DIR_RE.match(folder)
        x, y = int(m.group(1)), int(m.group(2))
        location, heights = parse_tile_json(where, zf.read(jsons[folder]))
        if location != [x, y]:
            raise ConvertError(
                f"{where}: folder name says x={x}, y={y} but data.json overall.location is {location!r}")

        planes = sorted(images[folder])
        zs = [z for z, _ in planes]
        if len(zs) != TILE_PLANES:
            raise ConvertError(f"{where}: has {len(zs)} images, expected {TILE_PLANES}")
        if len(set(zs)) != len(zs):
            raise ConvertError(f"{where}: two image files share a z")
        check_spacing(where, zs, TILE_SPACING)
        missing = [z for z in zs if z not in heights]
        if missing:
            raise ConvertError(f"{where}: file name z {missing} not in data.json heights {heights}")
        tiles.append((x, y, planes))
    tiles.sort(key=lambda t: (t[0], t[1]))
    return tiles


def scan_sd_stack(zf, archive, folder, spacing):
    """Return [(z, member name), ...] of the <z>_SD.jpeg files in folder, sorted by z.

    Stops unless the planes are `spacing` steps apart and every image is WIDTH x HEIGHT
    (read from the JPEG header only).
    """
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
    check_spacing(f"{archive} {folder}/", zs, spacing)
    for _, member in planes:
        w, h = jpeg_size(zf, member)
        if (w, h) != (WIDTH, HEIGHT):
            raise ConvertError(f"{archive}: {member} is {w}x{h}, expected {WIDTH}x{HEIGHT}")
    return planes


# ---------------------------------------------------------------- index and git

def git_commit():
    """Commit of the repository this script lives in, with -dirty if files are changed.

    Stops with ConvertError if git cannot report it.
    """
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        sha = subprocess.run(["git", "-C", here, "rev-parse", "HEAD"], capture_output=True,
                             text=True, check=True).stdout.strip()
        # --no-optional-locks: do not let git refresh (write) its own index file.
        dirty = subprocess.run(["git", "--no-optional-locks", "-C", here, "status", "--porcelain"],
                               capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError) as e:
        raise ConvertError(f"git cannot report the commit of {here}: {e}") from None
    if not SHA_RE.match(sha):
        raise ConvertError(f"git rev-parse HEAD printed {sha!r}, not a commit id")
    return sha + ("-dirty" if dirty else "")


def z_um(z, um_per_step):
    """Stage height in micrometres, rounded to 4 decimal places."""
    return round(z * um_per_step, 4)


def index_lines(header, rows):
    """The lines of index.txt, without newlines."""
    lines = [
        INDEX_FIRST_LINE,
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
    return lines


def write_index(folder, header, rows):
    with open(os.path.join(folder, "index.txt"), "w") as f:
        f.write("\n".join(index_lines(header, rows)) + "\n")
    with open(os.path.join(folder, "index.json"), "w") as f:
        json.dump({"header": header, "planes": rows}, f, indent=1)
        f.write("\n")


# ---------------------------------------------------------------- output folder handling

def files_under(folder):
    """Every file under folder, as paths relative to it with / separators."""
    found = set()
    for root, _, files in os.walk(folder):
        for f in files:
            found.add(os.path.relpath(os.path.join(root, f), folder).replace(os.sep, "/"))
    return found


def verify_output(folder, header, rows):
    """Check the finished temporary folder before it replaces --out.

    The files on disk must be exactly the indexed frames plus index.txt and index.json;
    every frame must be WIDTH*HEIGHT bytes; both index files must read back as written.
    """
    want = {r["file"] for r in rows}
    if len(want) != len(rows):
        raise ConvertError("two index rows name the same frame file")
    have = files_under(folder)
    extra = have - want - {"index.txt", "index.json"}
    missing = (want | {"index.txt", "index.json"}) - have
    if extra or missing:
        raise ConvertError(f"output check: unexpected files {sorted(extra)[:5]}, "
                           f"missing files {sorted(missing)[:5]}")
    for r in rows:
        size = os.path.getsize(os.path.join(folder, r["file"]))
        if size != FRAME_BYTES or (r["width"], r["height"]) != (WIDTH, HEIGHT):
            raise ConvertError(f"output check: {r['file']} is {size} bytes, expected {FRAME_BYTES}")
    with open(os.path.join(folder, "index.txt")) as f:
        if f.read().splitlines() != index_lines(header, rows):
            raise ConvertError("output check: index.txt does not read back as written")
    with open(os.path.join(folder, "index.json")) as f:
        if json.load(f) != {"header": header, "planes": rows}:
            raise ConvertError("output check: index.json does not read back as written")


def check_replaceable(out):
    """Stop unless --out is missing, empty, or a folder this converter wrote before.

    This keeps the final replace step from ever deleting a folder of something else.
    """
    if not os.path.lexists(out):
        return
    if os.path.islink(out) or not os.path.isdir(out):
        raise ConvertError(f"--out {out} exists and is not a plain folder; refusing to replace it")
    have = files_under(out)
    if not have and not os.listdir(out):
        return
    first = ""
    if "index.txt" in have:
        with open(os.path.join(out, "index.txt")) as f:
            first = f.readline().rstrip("\n")
    others = [p for p in have if p not in ("index.txt", "index.json") and not p.endswith(".raw")]
    if first != INDEX_FIRST_LINE or others:
        raise ConvertError(
            f"--out {out} is not empty and does not look like earlier convert.py output "
            f"(index.txt first line {first!r}, other files {sorted(others)[:5]}); refusing to replace it")


def replace_folder(new, out):
    """Put the finished folder `new` at `out`. An old `out` is moved aside, then deleted."""
    parent, base = os.path.split(out)
    if not os.path.lexists(out):
        os.rename(new, out)
        return
    holder = tempfile.mkdtemp(prefix=f".{base}.old-", dir=parent)
    old = os.path.join(holder, base)
    os.rename(out, old)
    try:
        os.rename(new, out)
    except OSError:
        os.rename(old, out)   # put the previous output back
        raise
    shutil.rmtree(holder)


# ---------------------------------------------------------------- main work

def convert(raw, out, um_per_step, log=print):
    raw = os.path.realpath(raw)
    out = os.path.realpath(out)
    if out == raw or out.startswith(raw + os.sep):
        raise ConvertError(f"--out {out} is inside --raw {raw}; refusing to write there")
    if not (um_per_step > 0):
        raise ConvertError("--um-per-step must be greater than 0")

    # Everything that can be checked without converting is checked first, so these
    # problems stop the run before anything is written.
    commit = git_commit()
    check_replaceable(out)
    zips = []
    try:
        tile_zf = zipfile.ZipFile(os.path.join(raw, TILE_ZIP))
        zips.append(tile_zf)
        tiles = scan_tiles(tile_zf)
        sd = []
        for archive, folder, stack, spacing in SD_STACKS:
            zf = zipfile.ZipFile(os.path.join(raw, archive))
            zips.append(zf)
            sd.append((zf, archive, folder, stack, scan_sd_stack(zf, archive, folder, spacing)))

        parent, base = os.path.split(out)
        os.makedirs(parent, exist_ok=True)
        tmp = tempfile.mkdtemp(prefix=f".{base}.new-", dir=parent)
        try:
            # mkdtemp makes the folder private (0700); give it the normal permissions.
            umask = os.umask(0)
            os.umask(umask)
            os.chmod(tmp, 0o777 & ~umask)
            header, rows = write_all(tmp, out, raw, um_per_step, commit, tile_zf, tiles, sd, log)
            verify_output(tmp, header, rows)
            replace_folder(tmp, out)
        except BaseException:
            shutil.rmtree(tmp, ignore_errors=True)
            raise
    finally:
        for zf in zips:
            zf.close()
    return header, rows


def write_all(tmp, out, raw, um_per_step, commit, tile_zf, tiles, sd, log):
    """Write every frame and both index files into the folder tmp."""
    rows = []
    stacks = {}

    # Blood tiles: full-resolution JPEG -> grey -> box filter.
    stacks[TILE_STACK] = {"method": METHOD_TILE, "source": f"{TILE_ZIP} {TILE_ROOT}/<x>_<y>/<z>.jpeg"}
    for n, (x, y, planes) in enumerate(tiles):
        for plane, (z, member) in enumerate(planes):
            grey = box_downscale(to_grey(tile_zf.read(member)))
            rel = f"{TILE_STACK}/{x}_{y}/{z}.raw"
            write_frame(os.path.join(tmp, rel), grey)
            rows.append({"stack": TILE_STACK, "tile_x": x, "tile_y": y, "plane": plane,
                         "z_steps": z, "z_um": z_um(z, um_per_step),
                         "width": WIDTH, "height": HEIGHT, "file": rel})
        log(f"{TILE_STACK} tile {n + 1}/{len(tiles)} ({x}_{y}): {len(planes)} planes")

    # zea/8 and USAF/11: OpenFlexure's own _SD copies -> grey. Tile x, y are 0 (one stack).
    for zf, archive, folder, stack, planes in sd:
        stacks[stack] = {"method": METHOD_SD, "source": f"{archive} {folder}/<z>_SD.jpeg"}
        for plane, (z, member) in enumerate(planes):
            grey = to_grey(zf.read(member))
            if grey.shape != (HEIGHT, WIDTH):
                raise ConvertError(
                    f"{archive}: {member} is {grey.shape[1]}x{grey.shape[0]}, expected {WIDTH}x{HEIGHT}")
            rel = f"{stack}/{z}.raw"
            write_frame(os.path.join(tmp, rel), grey)
            rows.append({"stack": stack, "tile_x": 0, "tile_y": 0, "plane": plane,
                         "z_steps": z, "z_um": z_um(z, um_per_step),
                         "width": WIDTH, "height": HEIGHT, "file": rel})
        log(f"{stack}: {len(planes)} planes")

    header = {
        "git_commit": commit,
        "options": f"--raw {raw} --out {out} --um-per-step {um_per_step}",
        "um_per_step": um_per_step,
        "frame_format": f"{WIDTH}x{HEIGHT} bytes, 8-bit grey, row by row from the top, no header",
        "tile_xy_note": "tile_x and tile_y are 0 for zea/8 and USAF/11 (single stacks)",
        "stacks": stacks,
        "counts": {s: sum(1 for r in rows if r["stack"] == s) for s in stacks},
    }
    write_index(tmp, header, rows)
    return header, rows


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--raw", required=True, help="folder holding tile_example.zip, zea.zip, USAF.zip")
    p.add_argument("--out", required=True, help="folder to create or replace with frames and index")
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
