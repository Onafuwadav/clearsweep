#!/usr/bin/env python3
"""Neighbouring-tile focus check (host check, not run on QNX).

Answers one question for docs/plan.md, "Data: which stack does which job", condition 2 of
option 1: are neighbouring blood tiles close enough in focus for a short sweep centred on the
last tile's focus? This script only reports numbers. It does not say whether option 1 holds.

What it does, using the frames and index written by tools/convert.py:
  1. Scores every blood-tile plane with Brenner (formula below), here in Python on the host.
  2. Finds each tile's sharpest plane (highest score) and its absolute stage height z from
     index.txt.
  3. Puts the tiles in snake order (the order scand will scan in) and takes the z difference
     between each tile and the one before it, in micrometres.
  4. Counts tiles whose sharpest plane is the lowest-z or highest-z plane of their stack, and
     consecutive pairs more than --threshold-um apart.
  5. Writes <out>/neighbour_check.csv and <out>/neighbour_check.md, each starting with a header
     giving the git commit, the options and the micrometres per step used.

Brenner score of an 8-bit grey frame I with H rows and W columns:
    B = sum over rows r and columns c = 0 .. W-3 of (I[r, c+2] - I[r, c])^2
Horizontal differences two pixels apart, no threshold. Computed with 64-bit integers, so the
result is exact. Source: Brenner et al. 1976, "An automated microscope for cytologic research",
J. Histochem. Cytochem. 24(1); in the form given by Santos et al. 1997 (J. Microscopy 188(3)).

Snake order: tiles are grouped into rows that share one coordinate (y by default, so x varies
along a row). Rows are taken in increasing order of that coordinate; along the first row the
other coordinate increases, along the next it decreases, and so on.

Run:  python3 tools/neighbour_check.py --frames /home/david-onafuwa/clearsweep-data/frames
"""
import argparse
import os
import re
import statistics
import subprocess
import sys

import numpy as np

STACK = "tile_example"
FIRST_LINE_CSV = "# ClearSweep neighbouring-tile focus check, written by tools/neighbour_check.py"
FIRST_LINE_MD = "# Neighbouring-tile focus check"
INDEX_COLUMNS = ["stack", "tile_x", "tile_y", "plane", "z_steps", "z_um", "width", "height", "file"]
SHA_RE = re.compile(r"^[0-9a-f]{40}$")
BRENNER_TEXT = ("sum over every row r and column c = 0..W-3 of (I[r,c+2] - I[r,c])^2, "
                "8-bit grey, 64-bit integers, no threshold (Brenner et al. 1976)")


class CheckError(Exception):
    """A problem with the input or the repository; main prints it and exits with code 1."""


# ---------------------------------------------------------------- reading the index and frames

def read_index(frames_dir):
    """Read frames_dir/index.txt.

    Returns (um_per_step from the header as a float, list of row dicts for the blood tiles).
    """
    path = os.path.join(frames_dir, "index.txt")
    try:
        with open(path) as f:
            lines = f.read().splitlines()
    except OSError as e:
        raise CheckError(f"cannot read {path}: {e}") from None
    um_per_step = None
    rows = []
    for n, line in enumerate(lines, 1):
        if line.startswith("#"):
            if line.startswith("# um_per_step:"):
                um_per_step = float(line.split(":", 1)[1])
            continue
        if not line.strip():
            continue
        parts = line.split(" ")
        if len(parts) != len(INDEX_COLUMNS):
            raise CheckError(f"{path} line {n}: {len(parts)} fields, expected {len(INDEX_COLUMNS)}")
        r = dict(zip(INDEX_COLUMNS, parts))
        if r["stack"] != STACK:
            continue
        try:
            for k in ("tile_x", "tile_y", "plane", "z_steps", "width", "height"):
                r[k] = int(r[k])
        except ValueError:
            raise CheckError(f"{path} line {n}: a number field is not an integer") from None
        rows.append(r)
    if um_per_step is None:
        raise CheckError(f"{path}: no '# um_per_step:' header line")
    if not rows:
        raise CheckError(f"{path}: no {STACK} rows")
    return um_per_step, rows


def read_frame(frames_dir, row):
    """The frame of one index row, as a 2-D uint8 array (height x width)."""
    path = os.path.join(frames_dir, row["file"])
    try:
        data = np.fromfile(path, dtype=np.uint8)
    except OSError as e:
        raise CheckError(f"cannot read {path}: {e}") from None
    expected = row["width"] * row["height"]
    if data.size != expected:
        raise CheckError(f"{path}: {data.size} bytes, expected {expected}")
    return data.reshape(row["height"], row["width"])


# ---------------------------------------------------------------- the calculations

def brenner(frame):
    """Brenner score of a 2-D 8-bit grey frame (see the module docstring for the formula)."""
    f = frame.astype(np.int64)
    d = f[:, 2:] - f[:, :-2]
    return int((d * d).sum())


def tiles_from_rows(rows):
    """Group index rows by tile. Returns {(x, y): [rows sorted by z_steps]}."""
    tiles = {}
    for r in rows:
        tiles.setdefault((r["tile_x"], r["tile_y"]), []).append(r)
    for key, planes in tiles.items():
        planes.sort(key=lambda r: r["z_steps"])
        zs = [r["z_steps"] for r in planes]
        if len(set(zs)) != len(zs):
            raise CheckError(f"tile {key[0]}_{key[1]}: two planes with the same z")
    return tiles


def sharpest(scores):
    """Index of the highest score, and how many planes share that highest score.

    With a tie, the lowest index (lowest z) is returned.
    """
    best = max(scores)
    return scores.index(best), scores.count(best)


def snake_order(keys, row_axis="y"):
    """Tiles (x, y) in snake order. row_axis 'y': a row is the tiles sharing one y."""
    if row_axis not in ("x", "y"):
        raise CheckError(f"row axis must be x or y, not {row_axis!r}")
    row_of = (lambda k: k[1]) if row_axis == "y" else (lambda k: k[0])
    along = (lambda k: k[0]) if row_axis == "y" else (lambda k: k[1])
    rows = {}
    for k in keys:
        rows.setdefault(row_of(k), []).append(k)
    order = []
    for i, r in enumerate(sorted(rows)):
        order.extend(sorted(rows[r], key=along, reverse=(i % 2 == 1)))
    return order


def um(steps, um_per_step):
    """Steps to micrometres, rounded to 6 decimal places.

    The rounding keeps, for example, 40 steps x 0.05 at exactly 2.0, so a pair exactly at the
    threshold is not counted as over it because of floating-point error.
    """
    return round(steps * um_per_step, 6)


def analyse(tiles, scores_of, um_per_step, row_axis="y", threshold_um=2.0):
    """Build the per-tile records and the counts.

    tiles:     {(x, y): [rows sorted by z]}
    scores_of: {(x, y): [Brenner score per plane, same order]}
    Returns (records in snake order, counts dict).
    """
    records = []
    prev_z = None
    for k, key in enumerate(snake_order(tiles.keys(), row_axis)):
        planes = tiles[key]
        scores = scores_of[key]
        best, ties = sharpest(scores)
        z = planes[best]["z_steps"]
        if best == 0:
            edge = "lowest"
        elif best == len(planes) - 1:
            edge = "highest"
        else:
            edge = ""
        rec = {
            "order": k,
            "tile_x": key[0],
            "tile_y": key[1],
            "planes": len(planes),
            "sharpest_plane": best,
            "tied_planes": ties,
            "sharpest_z_steps": z,
            "sharpest_z_um": um(z, um_per_step),
            "edge": edge,
            "dz_steps": None if prev_z is None else z - prev_z,
            "dz_um": None if prev_z is None else um(z - prev_z, um_per_step),
            "scores": scores,
        }
        rec["over_threshold"] = (None if rec["dz_um"] is None
                                 else int(abs(rec["dz_um"]) > threshold_um))
        records.append(rec)
        prev_z = z

    abs_dz = [abs(r["dz_um"]) for r in records if r["dz_um"] is not None]
    counts = {
        "tiles": len(records),
        "pairs": len(abs_dz),
        "sharpest_at_lowest_z": sum(r["edge"] == "lowest" for r in records),
        "sharpest_at_highest_z": sum(r["edge"] == "highest" for r in records),
        "tiles_with_tied_maximum": sum(r["tied_planes"] > 1 for r in records),
        "pairs_over_threshold": sum(r["over_threshold"] == 1 for r in records),
        "abs_dz_um_median": statistics.median(abs_dz) if abs_dz else None,
        "abs_dz_um_max": max(abs_dz) if abs_dz else None,
    }
    counts["sharpest_at_lowest_or_highest_z"] = (counts["sharpest_at_lowest_z"]
                                                 + counts["sharpest_at_highest_z"])
    return records, counts


# ---------------------------------------------------------------- writing the results

def git_commit():
    """Commit of the repository this script lives in, with -dirty if files are changed."""
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        sha = subprocess.run(["git", "-C", here, "rev-parse", "HEAD"], capture_output=True,
                             text=True, check=True).stdout.strip()
        # --no-optional-locks: do not let git refresh (write) its own index file.
        dirty = subprocess.run(["git", "--no-optional-locks", "-C", here, "status", "--porcelain"],
                               capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError) as e:
        raise CheckError(f"git cannot report the commit of {here}: {e}") from None
    if not SHA_RE.match(sha):
        raise CheckError(f"git rev-parse HEAD printed {sha!r}, not a commit id")
    return sha + ("-dirty" if dirty else "")


def fmt(v, places=4):
    """A number for the output files; None becomes an empty field."""
    if v is None:
        return ""
    if isinstance(v, float):
        return f"{v:.{places}f}"
    return str(v)


def header_lines(header):
    """The '# key: value' lines shared by both output files."""
    return [
        f"# git_commit: {header['git_commit']}",
        f"# options: {header['options']}",
        f"# um_per_step: {header['um_per_step']}",
        f"# um_per_step_source: {header['um_per_step_source']}",
        f"# frames_index_git_commit: {header['index_commit']}",
        "# kind: host check (Python on the host, not the QNX focus library)",
        f"# brenner: {BRENNER_TEXT}",
        f"# order: snake, rows share one {header['row_axis']}, rows in increasing "
        f"{header['row_axis']}, first row in increasing {header['along_axis']}, "
        "then alternating",
        f"# threshold_um: {header['threshold_um']}",
    ]


def csv_lines(header, records):
    """Lines of neighbour_check.csv, without newlines."""
    n = max(r["planes"] for r in records)
    cols = ["order", "tile_x", "tile_y", "sharpest_plane", "tied_planes", "sharpest_z_steps",
            "sharpest_z_um", "edge", "dz_steps", "dz_um", "over_threshold"]
    cols += [f"brenner_plane{i}" for i in range(n)]
    lines = [FIRST_LINE_CSV] + header_lines(header)
    lines.append("# plane i is the i-th lowest z of the tile; edge says whether the sharpest "
                 "plane is the tile's lowest or highest z; dz is this tile's sharpest z minus "
                 "the previous tile's")
    lines.append(",".join(cols))
    for r in records:
        vals = [r["order"], r["tile_x"], r["tile_y"], r["sharpest_plane"], r["tied_planes"],
                r["sharpest_z_steps"], r["sharpest_z_um"], r["edge"], r["dz_steps"], r["dz_um"],
                r["over_threshold"]]
        vals += r["scores"] + [None] * (n - len(r["scores"]))
        lines.append(",".join(fmt(v) for v in vals))
    return lines


def md_lines(header, counts):
    """Lines of neighbour_check.md, without newlines. Numbers only; no verdict."""
    lines = [FIRST_LINE_MD, "", "```"] + [l[2:] for l in header_lines(header)] + ["```", ""]
    lines += [
        "Numbers from `tools/neighbour_check.py`. Per-tile values are in `neighbour_check.csv`.",
        "",
        "| Count | Value |",
        "| --- | --- |",
        f"| Tiles | {counts['tiles']} |",
        f"| Consecutive pairs in snake order | {counts['pairs']} |",
        f"| Tiles whose sharpest plane is their lowest-z plane | {counts['sharpest_at_lowest_z']} |",
        f"| Tiles whose sharpest plane is their highest-z plane | "
        f"{counts['sharpest_at_highest_z']} |",
        f"| Tiles whose sharpest plane is their lowest-z or highest-z plane | "
        f"{counts['sharpest_at_lowest_or_highest_z']} |",
        f"| Tiles where more than one plane shares the highest score | "
        f"{counts['tiles_with_tied_maximum']} |",
        f"| Consecutive pairs more than {header['threshold_um']} µm apart | "
        f"{counts['pairs_over_threshold']} |",
        f"| Median absolute z difference between consecutive tiles (µm) | "
        f"{fmt(counts['abs_dz_um_median'])} |",
        f"| Largest absolute z difference between consecutive tiles (µm) | "
        f"{fmt(counts['abs_dz_um_max'])} |",
    ]
    return lines


def write_lines(path, lines):
    """Write lines to path via a temporary name, so a half-written file never stays."""
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(tmp, path)


def index_commit(frames_dir):
    """The git_commit line of the converter's index header, as written."""
    with open(os.path.join(frames_dir, "index.txt")) as f:
        for line in f:
            if line.startswith("# git_commit:"):
                return line.split(":", 1)[1].strip()
            if not line.startswith("#"):
                break
    return "not in index header"


def run(frames_dir, out_dir, row_axis="y", threshold_um=2.0, um_per_step=None, commit=None):
    """Do the whole check and write both files. Returns (records, counts)."""
    index_um, rows = read_index(frames_dir)
    if um_per_step is None:
        um_per_step, source = index_um, "index.txt header"
    else:
        source = "--um-per-step"
    tiles = tiles_from_rows(rows)
    scores_of = {key: [brenner(read_frame(frames_dir, r)) for r in planes]
                 for key, planes in tiles.items()}
    records, counts = analyse(tiles, scores_of, um_per_step, row_axis, threshold_um)
    options = f"--frames {frames_dir} --out {out_dir} --row-axis {row_axis} " \
              f"--threshold-um {threshold_um}"
    if source == "--um-per-step":
        options += f" --um-per-step {um_per_step}"
    header = {
        "git_commit": commit if commit is not None else git_commit(),
        "options": options,
        "um_per_step": um_per_step,
        "um_per_step_source": source,
        "index_commit": index_commit(frames_dir),
        "row_axis": row_axis,
        "along_axis": "x" if row_axis == "y" else "y",
        "threshold_um": threshold_um,
    }
    os.makedirs(out_dir, exist_ok=True)
    write_lines(os.path.join(out_dir, "neighbour_check.csv"), csv_lines(header, records))
    write_lines(os.path.join(out_dir, "neighbour_check.md"), md_lines(header, counts))
    return records, counts


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--frames", required=True, help="folder written by tools/convert.py")
    p.add_argument("--out", default=os.path.join(os.path.dirname(here), "results"),
                   help="folder for neighbour_check.csv and .md (default: results/)")
    p.add_argument("--row-axis", choices=["x", "y"], default="y",
                   help="tiles sharing this coordinate form one snake row (default y)")
    p.add_argument("--threshold-um", type=float, default=2.0,
                   help="count consecutive pairs further apart than this (default 2.0)")
    p.add_argument("--um-per-step", type=float, default=None,
                   help="override the value in index.txt's header")
    a = p.parse_args(argv)
    try:
        records, counts = run(a.frames, a.out, a.row_axis, a.threshold_um, a.um_per_step)
    except CheckError as e:
        print(f"neighbour_check.py: STOPPED: {e}", file=sys.stderr)
        return 1
    print(f"tiles: {counts['tiles']}, pairs: {counts['pairs']}, "
          f"pairs over {a.threshold_um} um: {counts['pairs_over_threshold']}, "
          f"sharpest at lowest/highest z: {counts['sharpest_at_lowest_z']}/"
          f"{counts['sharpest_at_highest_z']}")
    print(f"wrote {os.path.join(a.out, 'neighbour_check.csv')} and neighbour_check.md")
    return 0


if __name__ == "__main__":
    sys.exit(main())
