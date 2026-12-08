#!/usr/bin/env python3
# OpenFlexure zips, read in place -> --out: 832 x 624 8-bit .raw frames, index.txt and index.json.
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

DESCRIPTION = 'Convert the OpenFlexure focal stacks into raw grey frames plus an index.'

WIDTH = 832
HEIGHT = 624
FRAME_BYTES = WIDTH * HEIGHT

# The stacks to convert; --sources replaces it.
DEFAULT_SOURCES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sources.json")
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The keys of a "tiles" entry and of each "single_stacks" entry; every key is required.
TILES_KEYS = {"archive": str, "folder": str, "stack": str, "planes": int, "spacing_steps": int}
SINGLE_KEYS = {"archive": str, "folder": str, "stack": str, "spacing_steps": int}
# Stack names become folders under --out, so only these characters are allowed.
STACK_NAME_RE = re.compile(r"[A-Za-z0-9_./-]+")

INDEX_FIRST_LINE = "# ClearSweep frame index, written by tools/convert.py"

COLUMNS = ["stack", "tile_x", "tile_y", "plane", "z_steps", "z_um", "width", "height", "file"]

TILE_DIR_RE = re.compile(r"^(-?\d+)_(-?\d+)$")
TILE_IMG_RE = re.compile(r"^(-?\d+)\.jpeg$")
SD_IMG_RE = re.compile(r"^(-?\d+)_SD\.jpeg$")
SHA_RE = re.compile(r"^[0-9a-f]{40}$")


# A problem that must stop the conversion.
class ConvertError(Exception):
    pass


# ---------------------------------------------------------------- the sources file

# The path as shown in messages and the index: relative to the repo inside it, else the file
# name alone, so no machine path is ever printed.
def shown_path(path):
    full = os.path.realpath(path)
    if full.startswith(REPO + os.sep):
        return os.path.relpath(full, REPO).replace(os.sep, "/")
    return os.path.basename(full)


# One entry of the file -> the same dict; ConvertError naming where.key if a key is unknown or
# missing, a type is wrong, or a number is not a positive whole number.
def check_entry(where, entry, keys):
    if not isinstance(entry, dict):
        raise ConvertError(f"{where} is not an object")
    unknown = sorted(set(entry) - set(keys))
    if unknown:
        raise ConvertError(f"{where} has unknown key {unknown[0]!r}")
    for key, kind in keys.items():
        if key not in entry:
            raise ConvertError(f"{where}.{key} is missing")
        v = entry[key]
        if kind is int:
            if not is_int(v) or v <= 0:
                raise ConvertError(f"{where}.{key} is {v!r}, not a positive whole number")
        elif not isinstance(v, str) or not v:
            raise ConvertError(f"{where}.{key} is {v!r}, not a non-empty string")
    return entry


# ConvertError unless name stays inside --out as a folder path.
def check_stack_name(where, name):
    if (name.startswith("/") or ".." in name or "\\" in name or not STACK_NAME_RE.fullmatch(name)
            or any(part in ("", ".") for part in name.split("/"))):
        raise ConvertError(f"{where}.stack {name!r} is not a safe folder name (allowed: "
                           "A-Z a-z 0-9 _ . / -, no leading /, no .., no empty or . parts)")


# path -> {"tiles": dict or None, "single_stacks": [dict]}, every field checked, so no stack
# name can write outside --out. ConvertError naming the bad field.
def load_sources(path):
    name = shown_path(path)
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except OSError as e:
        raise ConvertError(f"sources file {name} cannot be read ({e.strerror})") from None
    except (ValueError, UnicodeDecodeError) as e:
        raise ConvertError(f"sources file {name} is not valid JSON ({e})") from None
    if not isinstance(data, dict):
        raise ConvertError(f"sources file {name}: top level is not an object")
    unknown = sorted(set(data) - {"tiles", "single_stacks"})
    if unknown:
        raise ConvertError(f"sources file {name} has unknown key {unknown[0]!r}")
    tiles = data.get("tiles")
    if tiles is not None:
        tiles = check_entry(f"sources file {name}: tiles", tiles, TILES_KEYS)
    singles = data.get("single_stacks", [])
    if not isinstance(singles, list):
        raise ConvertError(f"sources file {name}: single_stacks is not a list")
    singles = [check_entry(f"sources file {name}: single_stacks[{i}]", s, SINGLE_KEYS)
               for i, s in enumerate(singles)]

    entries = ([("tiles", tiles)] if tiles else []) + \
              [(f"single_stacks[{i}]", s) for i, s in enumerate(singles)]
    if not entries:
        raise ConvertError(f"sources file {name} lists no stacks")
    seen = {}
    for label, e in entries:
        where = f"sources file {name}: {label}"
        check_stack_name(where, e["stack"])
        if e["stack"] in seen:
            raise ConvertError(f"{where}.stack {e['stack']!r} repeats {seen[e['stack']]}.stack")
        seen[e["stack"]] = label
        a = e["archive"]
        if "/" in a or "\\" in a or ".." in a:
            raise ConvertError(f"{where}.archive {a!r} is not a plain file name")
        if "/" in e["folder"]:
            raise ConvertError(f"{where}.folder {e['folder']!r} must be one folder name, no /")
    # One stack's folder inside another's could mix their frames.
    for s in seen:
        for t in seen:
            if t.startswith(s + "/"):
                raise ConvertError(f"sources file {name}: {seen[t]}.stack {t!r} lies inside "
                                   f"{seen[s]}.stack {s!r}")
    return {"tiles": tiles, "single_stacks": singles}


# Names joined as "a", "a and b" or "a, b and c".
def name_list(names):
    return names[0] if len(names) == 1 else ", ".join(names[:-1]) + " and " + names[-1]


# ---------------------------------------------------------------- image work

# grey (2-D uint8) -> out_h x out_w block means, rounded half up; block r covers source rows
# floor(r H / out_h) to floor((r+1) H / out_h), so each pixel counts exactly once.
def box_downscale(grey, out_w=WIDTH, out_h=HEIGHT):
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


# Decode JPEG bytes held in memory and return a 2-D uint8 grey array; Pillow's convert('L') uses
# L = R*299/1000 + G*587/1000 + B*114/1000 (ITU-R 601-2 luma).
def to_grey(jpeg_bytes):
    with Image.open(io.BytesIO(jpeg_bytes)) as im:
        return np.asarray(im.convert("L"), dtype=np.uint8)


# (width, height) of a JPEG inside a zip, read from its header without decoding pixels.
def jpeg_size(zf, member):
    with zf.open(member) as f, Image.open(f) as im:
        return im.size


# Write one frame as raw bytes.
def write_frame(path, grey):
    if grey.shape != (HEIGHT, WIDTH) or grey.dtype != np.uint8:
        raise ConvertError(f"{path}: frame is {grey.shape} {grey.dtype}, expected ({HEIGHT}, {WIDTH}) uint8")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(grey.tobytes())


# ---------------------------------------------------------------- archive scanning

# Stop unless the sorted heights zs are exactly `spacing` steps apart.
def check_spacing(where, zs, spacing):
    gaps = sorted({b - a for a, b in zip(zs, zs[1:])})
    if gaps and gaps != [spacing]:
        raise ConvertError(f"{where}: planes must be {spacing} steps apart, found gaps {gaps} in z {zs}")


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


# where, data.json bytes -> (location, heights of the successful stack).
# ConvertError naming the problem if it is not JSON or has a missing key or wrong type.
def parse_tile_json(where, raw_bytes):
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


# zip, tiles entry -> tiles [(x, y, [(z, member) by z])]; ConvertError unless each has a valid
# data.json whose location matches x_y, `planes` images `spacing_steps` apart, z among its heights.
def scan_tiles(zf, src):
    archive, root = src["archive"], src["folder"]
    # folder -> list of (z, member)
    images = {}
    # folder -> member
    jsons = {}
    for name in zf.namelist():
        parts = name.split("/")
        if len(parts) != 3 or parts[0] != root or not parts[2]:
            continue
        folder, leaf = parts[1], parts[2]
        if not TILE_DIR_RE.match(folder):
            raise ConvertError(f"{archive}: unexpected folder name {folder!r}")
        m = TILE_IMG_RE.match(leaf)
        if m:
            images.setdefault(folder, []).append((int(m.group(1)), name))
        elif leaf == "data.json":
            jsons[folder] = name
        else:
            raise ConvertError(f"{archive}: unexpected file {name!r}")

    if not images:
        raise ConvertError(f"{archive}: no tile images found under {root}/")

    tiles = []
    for folder in sorted(set(images) | set(jsons)):
        where = f"{archive}: tile {folder}"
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
        if len(zs) != src["planes"]:
            raise ConvertError(f"{where}: has {len(zs)} images, expected {src['planes']}")
        if len(set(zs)) != len(zs):
            raise ConvertError(f"{where}: two image files share a z")
        check_spacing(where, zs, src["spacing_steps"])
        missing = [z for z in zs if z not in heights]
        if missing:
            raise ConvertError(f"{where}: file name z {missing} not in data.json heights {heights}")
        tiles.append((x, y, planes))
    tiles.sort(key=lambda t: (t[0], t[1]))
    return tiles


# zip, folder, spacing -> [(z, member)] of its <z>_SD.jpeg files by z; ConvertError unless
# they are `spacing` apart and WIDTH x HEIGHT (from the JPEG header only).
def scan_sd_stack(zf, archive, folder, spacing):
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

# -> this repository's commit, with -dirty if files are changed; ConvertError if git cannot say.
def git_commit():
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


# Stage height in micrometres, rounded to 4 decimal places.
def z_um(z, um_per_step):
    return round(z * um_per_step, 4)


# The lines of index.txt, without newlines. z stays the absolute stage height in steps from
# the file name (checked against data.json for blood tiles); nothing is renumbered from zero.
def index_lines(header, rows):
    lines = [
        INDEX_FIRST_LINE,
        f"# git_commit: {header['git_commit']}",
        f"# options: {header['options']}",
        f"# um_per_step: {header['um_per_step']}",
        f"# frame_format: {header['frame_format']}",
    ]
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

# Every file under folder, as paths relative to it with / separators.
def files_under(folder):
    found = set()
    for root, _, files in os.walk(folder):
        for f in files:
            found.add(os.path.relpath(os.path.join(root, f), folder).replace(os.sep, "/"))
    return found


# Before the temporary folder replaces --out: exactly the indexed frames and two index files,
# each frame WIDTH*HEIGHT bytes, both index files reading back as written; ConvertError if not.
def verify_output(folder, header, rows):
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


# ConvertError unless --out is missing, empty, or written by this converter before, so the
# final replace never deletes anything else.
def check_replaceable(out):
    if not os.path.lexists(out):
        return
    if os.path.islink(out) or not os.path.isdir(out):
        raise ConvertError(f"--out {os.path.relpath(out)} exists and is not a plain folder; "
                           "refusing to replace it")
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
            f"--out {os.path.relpath(out)} is not empty and does not look like earlier convert.py output "
            f"(index.txt first line {first!r}, other files {sorted(others)[:5]}); refusing to replace it")


# Put the finished folder `new` at `out`. An old `out` is moved aside, then deleted.
def replace_folder(new, out):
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
        # put the previous output back
        os.rename(old, out)
        raise
    shutil.rmtree(holder)


# ---------------------------------------------------------------- main work

# raw folder, out, sources file -> frames written to a fresh temporary folder, checked, then
# swapped in for out, so frames and index always come from one run; on ConvertError out is as it was.
def convert(raw, out, um_per_step, log=print, sources=DEFAULT_SOURCES):
    # The sources file is checked before anything is read or written.
    src = load_sources(sources)
    options = f"--um-per-step {um_per_step}"
    if os.path.realpath(sources) != os.path.realpath(DEFAULT_SOURCES):
        options += f" --sources {shown_path(sources)}"
    raw = os.path.realpath(raw)
    out = os.path.realpath(out)
    if out == raw or out.startswith(raw + os.sep):
        raise ConvertError(f"--out {os.path.relpath(out)} is inside --raw {os.path.relpath(raw)}; "
                           "refusing to write there")
    if not (um_per_step > 0):
        raise ConvertError("--um-per-step must be greater than 0")

    # Everything that can be checked without converting is checked first, so these
    # problems stop the run before anything is written.
    commit = git_commit()
    check_replaceable(out)
    zips = []
    try:
        tiled = None
        if src["tiles"]:
            tile_zf = zipfile.ZipFile(os.path.join(raw, src["tiles"]["archive"]))
            zips.append(tile_zf)
            tiled = (tile_zf, src["tiles"], scan_tiles(tile_zf, src["tiles"]))
        sd = []
        for s in src["single_stacks"]:
            zf = zipfile.ZipFile(os.path.join(raw, s["archive"]))
            zips.append(zf)
            sd.append((zf, s["archive"], s["folder"], s["stack"],
                       scan_sd_stack(zf, s["archive"], s["folder"], s["spacing_steps"])))

        parent, base = os.path.split(out)
        os.makedirs(parent, exist_ok=True)
        tmp = tempfile.mkdtemp(prefix=f".{base}.new-", dir=parent)
        try:
            # mkdtemp makes the folder private (0700); give it the normal permissions.
            umask = os.umask(0)
            os.umask(umask)
            os.chmod(tmp, 0o777 & ~umask)
            header, rows = write_all(tmp, um_per_step, options, commit, tiled, sd, log)
            verify_output(tmp, header, rows)
            replace_folder(tmp, out)
        except BaseException:
            shutil.rmtree(tmp, ignore_errors=True)
            raise
    finally:
        for zf in zips:
            zf.close()
    return header, rows


# tiled (zip, tiles entry, scanned tiles) or None, sd [(zip, archive, folder, stack, planes)] ->
# every frame and both index files written into the folder tmp; returns (header, rows).
def write_all(tmp, um_per_step, options, commit, tiled, sd, log):
    rows = []
    stacks = []

    # Tiled stack: full-resolution JPEG -> grey -> box filter.
    if tiled:
        tile_zf, src, tiles = tiled
        name = src["stack"]
        stacks.append(name)
        for n, (x, y, planes) in enumerate(tiles):
            for plane, (z, member) in enumerate(planes):
                grey = box_downscale(to_grey(tile_zf.read(member)))
                rel = f"{name}/{x}_{y}/{z}.raw"
                write_frame(os.path.join(tmp, rel), grey)
                rows.append({"stack": name, "tile_x": x, "tile_y": y, "plane": plane,
                             "z_steps": z, "z_um": z_um(z, um_per_step),
                             "width": WIDTH, "height": HEIGHT, "file": rel})
            log(f"{name} tile {n + 1}/{len(tiles)} ({x}_{y}): {len(planes)} planes")

    # Single stacks: OpenFlexure's own _SD copies -> grey. Tile x, y are 0 (one stack).
    for zf, archive, folder, stack, planes in sd:
        stacks.append(stack)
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
        "options": options,
        "um_per_step": um_per_step,
        "frame_format": f"{WIDTH}x{HEIGHT} bytes, 8-bit grey, row by row from the top, no header",
        "tile_xy_note": tile_xy_note([s[3] for s in sd]),
        "counts": {s: sum(1 for r in rows if r["stack"] == s) for s in stacks},
    }
    write_index(tmp, header, rows)
    return header, rows


# The index's note on tile_x and tile_y, from the single stacks' names.
def tile_xy_note(singles):
    if not singles:
        return "there are no single stacks"
    kind = "single stacks" if len(singles) > 1 else "single stack"
    return f"tile_x and tile_y are 0 for {name_list(singles)} ({kind})"


# The --raw help, naming the archives of the default sources file when it can be read.
def raw_help():
    try:
        src = load_sources(DEFAULT_SOURCES)
    except ConvertError:
        return "folder holding the archives named in --sources"
    archives = ([src["tiles"]["archive"]] if src["tiles"] else []) + \
               [s["archive"] for s in src["single_stacks"]]
    return ("folder holding the archives named in --sources (default: "
            + ", ".join(dict.fromkeys(archives)) + ")")


def main(argv=None):
    p = argparse.ArgumentParser(description=DESCRIPTION)
    p.add_argument("--raw", required=True, help=raw_help())
    p.add_argument("--out", required=True, help="folder to create or replace with frames and index")
    p.add_argument("--um-per-step", type=float, default=0.05,
                   help="micrometres per stage step (default 0.05, not yet confirmed)")
    p.add_argument("--sources", default=DEFAULT_SOURCES,
                   help="JSON file listing the stacks to convert (default tools/sources.json)")
    args = p.parse_args(argv)
    try:
        header, rows = convert(args.raw, args.out, args.um_per_step, sources=args.sources)
    except (ConvertError, OSError, zipfile.BadZipFile) as e:
        print(f"convert.py: STOPPED: {e}", file=sys.stderr)
        return 1
    for s, n in header["counts"].items():
        print(f"{s}: {n} planes")
    print(f"total: {len(rows)} planes, index in {os.path.join(args.out, 'index.txt')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
