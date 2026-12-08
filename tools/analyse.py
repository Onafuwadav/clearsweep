#!/usr/bin/env python3
"""Turn the stamped CSVs of measurements 2 to 5 into the README's tables, plots and claim lines.

Usage:
    python3 tools/analyse.py --results DIR [--reference FILE] [--frames DIR] [--out DIR]
    make analysis RESULTS=DIR             (writes build/analysis/)
    make analysis-test                    (the same, on made-up test CSVs)

What it does, in order (plan: "Measurements"; docs/results-format.md: "What each measurement
needs", "Peak error and final focus error"):

 1. Checks every CSV under --results with tools/check_results.py. If any file fails, it prints
    the problems, writes nothing and exits 1.
 2. Reads every stamped CSV under --results, at any depth, and groups the files by their stamp,
    never by folder names:
      - a RUN is all files with the same config_file, seed and "# config:" lines. Two files of
        one run with identical contents are refused, both named; so are two runs of one
        condition that share a seed or run.repeat (a renamed copy). A run may hold several files
        of one format (camd writes new files after each restart), so that alone is no copy;
      - a CONDITION is all runs whose config settings are the same apart from run.repeat;
      - the MEASUREMENT is read from the config file's first line, which starts "# m2:", "# m3:",
        "# m4:" or "# m5:" (the layout of docs/results-format.md's example config). Runs whose
        first config line does not start that way are listed as not used.
 3. Works out every statistic of the plan's measurement table, rows 2 to 5, per repeat.
 4. Applies each measurement's claim rule to the one named comparison: MET, NOT MET, or REFUSED
    when a condition it needs does not have exactly the plan's number of repeats (3; 5 runs per
    fault kind for m5). Fewer or more is refused (docs/notes/decisions.md).
 5. Writes summary.csv, tables.md and, if matplotlib can be imported, four PNG plots to --out
    (default build/analysis/). It refuses an --out inside the repository's results folder.

Statistics (numpy):
    median  numpy.median: the middle value, or the mean of the two middle values.
    pNN     numpy.percentile(x, NN) with its default "linear" method: sort x into
            x[0] <= ... <= x[n-1], take h = (n - 1) * NN / 100, i = floor(h); the value is
            x[i] + (h - i) * (x[i+1] - x[i]). With one value, every percentile is that value.
    max, mean   as usual.

Reference focus z (docs/results-format.md, "Peak error and final focus error", item 1;
docs/notes/decisions.md, "Reference focus for the analysis"): read from --reference (default
the repository's results/reference-focus.csv, written by task 19). zea/8 and USAF/11 use the
by-eye pick; blood tiles the four C metrics' consensus plane. This tool computes no focus metric.
The same reference is used for every method. It is a plane's z, so it cannot resolve focus better
than the stack's plane spacing (about 0.5 um on a blood tile; plan: "Peak error on blood tiles is
limited by the plane spacing"). If the file does not exist, peak errors and final focus errors
are skipped (shown as "–") and tables.md says so; everything else is still computed.

Reference file, as read here: lines starting with '#' are header lines (one of them
"# git_commit: <40 hex>"); then a column line holding at least stack, tile_x, tile_y, z_um and
rule (other columns are ignored); then one row per stack of index.txt. For zea/8 and USAF/11,
tile_x and tile_y are 0, as in index.txt. Every z_um must be one of that stack's plane z values
in index.txt, and every stack of index.txt must have exactly one row, or the tool stops.

Out of stack (docs/notes/decisions.md, "Out-of-stack tolerance (m24)"): a scored frame counts
as out of stack only if its true z (camd-frame true_z_um) lies more than half the stack's plane
spacing below the first plane or above the last (the planes of the frame's tile in index.txt;
spacing as References.spacing). Up to that point the edge plane is the nearest recorded plane,
so the image shown is exactly right. camd's own out_of_stack flag (any true z beyond the first or
last plane) is not used to count; a frame counted here that camd did NOT flag stops the analysis,
as it means the frames index and the run disagree. This one rule is used everywhere a sweep is
dropped or counted for an out-of-stack frame (measurements 2, 3 and 4) and for measurement 4's
usable frames.

Older scand-tile files (written before task 24 added centre_offset_um) are read as they are; no
statistic here uses that column.

Shift sources (the same section, item 2):
    measurement 2   final focus error = staged-move.true_z_end_um of the final approach
                    (joined on focusd-sweep.final_move_t0_ns) - reference z. No shift needed.
    measurements 3 and 4   peak error = (peak_z_um + shift) - reference z, where the shift is
                    read at peak_z_um from the sweep's in_fit frames: each frame gives the pair
                    (z_est_um, true_z_um from its camd-frame row, joined on the sweep's
                    clock_t0_ns and frame_no) and the shift true_z_um - z_est_um. The shift at
                    peak_z_um is numpy.interp of those shifts over z_est_um (straight-line
                    interpolation between the two neighbouring frames; outside the frames'
                    range, the nearest end frame's shift).
"""
import argparse
import os
import re
import sys
from pathlib import Path

import numpy as np

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import check_results  # noqa: E402  (tools/ is not a package)
import cs_paths  # noqa: E402
import neighbour_check  # noqa: E402

DESCRIPTION = "Turn the stamped CSVs of measurements 2 to 5 into the README's tables, plots and claim lines."

DEFAULT_OUT = REPO / "build" / "analysis"
DEFAULT_FRAMES = cs_paths.frames_dir()
DEFAULT_REFERENCE = REPO / "results" / "reference-focus.csv"    # read only, never written
REFERENCE_COLUMNS = ["stack", "tile_x", "tile_y", "z_um", "rule"]

# Runs per condition the plan asks for ("Repeats"; measurement 5: "5 runs each").
REQUIRED_RUNS = {"m2": 3, "m3": 3, "m4": 3, "m5": 5}

# Config keys each measurement's conditions are named by. A run of that measurement must write
# each of them in its config file: a default inside a process cannot be seen from the stamp.
CONDITION_KEYS = {
    "m2": ["scand.method", "staged.backlash_um"],
    "m3": ["inspectd.load_t", "camd.inheritance"],
    "m4": ["scand.method", "staged.accel_um_s2", "staged.cmd_delay_ms", "camd.ts_offset_ms",
           "camd.ts_jitter_ms"],
    "m5": ["csctl.fault", "csctl.fault_scan_pos", "scand.tiles"],
}
TIMING_KEYS = ["staged.cmd_delay_ms", "camd.ts_offset_ms", "camd.ts_jitter_ms"]
# docs/notes/decisions.md, "Timing knobs", as (cmd_delay_ms, ts_offset_ms, ts_jitter_ms).
TIMING_SETTINGS = {"none": (0.0, 0.0, 0.0), "moderate": (10.0, 10.0, 2.0),
                   "large": (30.0, 30.0, 5.0)}
M3_LOADS = (0.5, 1.0, 2.0, 4.0)  # plan, measurement 3: inspectd at 0.5, 1, 2 and 4 x T
MIN_CAPTURES = 1000            # plan, measurement 3: more sweeps if under 1,000 captures
CLAIM_ACCEL = 100.0            # plan, measurement 4: claims only at 100 um/s^2
LOAD_FOR_HISTOGRAM = 2.0       # task 17: wait histogram at 2 x T
FAULT_KINDS = ["crash", "hang_before", "hang_holding"]
MEASUREMENT_LINE = re.compile(r"^#\s*(m[2-5])\s*:")
# camd names each instance's files by its start time (docs/results-format.md, "Files and names"),
# so one run may hold several of them; every other file name appears once per run.
TIME_NAMED = re.compile(r"^(camd-frame|fault-log-camd)-[0-9]+\.csv$")

PLOT_FILES = ["m3-missed-vs-load.png", "m3-wait-histogram-2T.png", "m4-z-error.png",
              "m5-time-to-resume.png"]
OUT_FILES = ["summary.csv", "tables.md"] + PLOT_FILES


class AnalysisError(Exception):
    """Input that cannot be analysed; main prints it, writes nothing and exits 1."""


# ================================================================ reading the stamped CSVs

def num(text):
    """A CSV field as a float, or None if empty."""
    return None if text == "" else float(text)


def whole(text):
    """A CSV field as an int, or None if empty."""
    return None if text == "" else int(text)


def read_stamped(path):
    """Read one stamped CSV (already passed by check_results). Returns a dict."""
    text = Path(path).read_text(encoding="utf-8")
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    stamp, config, i = {}, [], 0
    for field in check_results.STAMP_FIELDS:
        stamp[field] = lines[i][len(f"# {field}: "):]
        i += 1
    while lines[i] == "# config:" or lines[i].startswith("# config: "):
        config.append(lines[i][len("# config: "):])
        i += 1
    columns = lines[i].split(",")
    rows = [dict(zip(columns, line.split(","))) for line in lines[i + 1:-1]]
    return {"path": str(path), "text": text, "stamp": stamp, "config": config,
            "columns": columns, "rows": rows, "pings": lines[-1][len(check_results.CLOSING):]}


def settings_of(config):
    """{'process.key': value} from the "# config:" lines (comments and blanks skipped)."""
    out = {}
    for text in config:
        body = text.split("#", 1)[0].strip()
        if body:
            m = check_results.CONFIG_LINE.match(body)
            out[f"{m.group(1)}.{m.group(2)}"] = m.group(3).strip()
    return out


def measurement_of(config):
    """'m2' .. 'm5' from the config's first line, or None."""
    m = MEASUREMENT_LINE.match(config[0]) if config else None
    return m.group(1) if m else None


class Run:
    """All files of one run: one repeat of one condition."""

    def __init__(self, first):
        self.config_file = first["stamp"]["config_file"]
        self.seed = int(first["stamp"]["seed"])
        self.config = first["config"]
        self.settings = settings_of(self.config)
        self.measurement = measurement_of(self.config)
        self.files = []
        self.tables = {}           # format -> list of row dicts, all files of that format

    def add(self, f):
        self.files.append(f)
        self.tables.setdefault(f["stamp"]["format"], []).extend(f["rows"])

    def rows(self, fmt):
        return self.tables.get(fmt, [])

    def condition_key(self):
        return tuple(sorted((k, v) for k, v in self.settings.items() if k != "run.repeat"))


def load_runs(results_dir):
    """Check, read and group every stamped CSV under results_dir. Returns (runs, files)."""
    results_dir = Path(results_dir)
    if not results_dir.is_dir():
        raise AnalysisError(f"results folder '{results_dir}' does not exist")
    formats = check_results.load_formats()
    n, exempt, problems = check_results.check_folder(results_dir, formats)
    if problems:
        raise AnalysisError(
            f"tools/check_results.py found {len(problems)} problems in {results_dir}; "
            "nothing was written:\n  " + "\n  ".join(problems))
    files = []
    for path in sorted(p for p in results_dir.rglob("*.csv") if p.is_file()):
        if path.relative_to(results_dir).as_posix() in check_results.EXEMPT:
            continue          # host-analysis files with their own header, not run output
        try:
            files.append(read_stamped(path))
        except (ValueError, KeyError, IndexError) as e:
            raise AnalysisError(f"{path}: cannot be read ({type(e).__name__}: {e})") from None
    runs, seen, named, dupes, reruns = {}, {}, {}, [], []
    for f in files:
        key = (f["stamp"]["config_file"], f["stamp"]["seed"], tuple(f["config"]))
        same = key + (f["stamp"]["format"], f["text"])
        if same in seen:
            dupes.append(f"{seen[same]} and {f['path']}")
            continue
        seen[same] = f["path"]
        name = Path(f["path"]).name
        if not TIME_NAMED.match(name):
            nkey = key + (f["stamp"]["format"], name)
            if nkey in named:
                reruns.append(f"{named[nkey]} and {f['path']}")
                continue
            named[nkey] = f["path"]
        if key not in runs:
            runs[key] = Run(f)
        runs[key].add(f)
    problems = []
    if dupes:
        problems.append(f"{len(dupes)} pairs of files of one run (same config and seed) have "
                        "identical contents (a copy?):\n  " + "\n  ".join(dupes))
    if reruns:
        problems.append(f"{len(reruns)} pairs of files of one run (same config and seed) have the "
                        "same format and file name but different contents (a rerun?):\n  "
                        + "\n  ".join(reruns))
    if problems:
        raise AnalysisError("\n".join(problems) + "\nRemove one file of each pair.")
    return list(runs.values()), files


# ================================================================ reference focus

class References:
    """Tile numbering and planes from the frames' index.txt; reference focus z per tile from the
    reference file (see the module docstring).

    ASSUMPTION, to be confirmed against include/clearsweep.h when task 10 writes it: tiles are
    numbered from 0 in this order: the tile_example tiles sorted by tile_y, then tile_x, then
    zea/8, then USAF/11 (task 10: "the tile list sorted by y, then x; zea/8 and USAF/11 each count
    as one tile"). Every camd-frame row's plane_z_um is checked against the planes of its tile
    under this numbering, so a different numbering stops the analysis instead of passing.
    """

    def __init__(self, frames_dir, reference_path):
        self.frames_dir = str(frames_dir)
        self.reference_path = str(reference_path)
        path = os.path.join(self.frames_dir, "index.txt")
        try:
            lines = Path(path).read_text().splitlines()
        except OSError as e:
            raise AnalysisError(f"cannot read {path}: {e}") from None
        stacks = {}
        for line in lines:
            if line.startswith("#") or not line.strip():
                continue
            r = dict(zip(neighbour_check.INDEX_COLUMNS, line.split(" ")))
            r["z_steps"] = int(r["z_steps"])
            r["z_um"] = float(r["z_um"])
            key = (r["stack"], int(r["tile_x"]), int(r["tile_y"]))
            stacks.setdefault(key, []).append(r)
        blood = sorted((k for k in stacks if k[0] == "tile_example"), key=lambda k: (k[2], k[1]))
        others = [k for name in ("zea/8", "USAF/11") for k in stacks if k[0] == name]
        self.order = blood + others
        self.planes = {n: sorted(stacks[k], key=lambda r: r["z_steps"])
                       for n, k in enumerate(self.order)}
        # Out-of-stack bounds per tile: first plane - half a spacing, last plane + half.
        self.bounds = {}
        for n, pl in self.planes.items():
            half = (self.spacing(n) or 0.0) / 2
            self.bounds[n] = (pl[0]["z_um"] - half, pl[-1]["z_um"] + half)
        self.available = os.path.isfile(self.reference_path)
        self.reference_commit = None
        self._ref = self._read_reference() if self.available else {}

    def _read_reference(self):
        """{tile number: (z_um, rule)} from the reference file; stops on any problem."""
        where = self.reference_path
        try:
            lines = Path(where).read_text(encoding="utf-8").splitlines()
        except (OSError, UnicodeDecodeError) as e:
            raise AnalysisError(f"cannot read reference file {where}: {e}") from None
        body = [l for l in lines if l.strip() and not l.startswith("#")]
        for l in lines:
            if l.startswith("# git_commit: "):
                self.reference_commit = l[len("# git_commit: "):].strip()
        if not self.reference_commit or not check_results.COMMIT.match(self.reference_commit):
            raise AnalysisError(f"reference file {where} has no '# git_commit: <40 hex>' line")
        if not body:
            raise AnalysisError(f"reference file {where} has no column line")
        cols = body[0].split(",")
        missing = [c for c in REFERENCE_COLUMNS if c not in cols]
        if missing:
            raise AnalysisError(f"reference file {where}: column line lacks {', '.join(missing)}")
        number = {k: n for n, k in enumerate(self.order)}
        out = {}
        for line in body[1:]:
            f = line.split(",")
            if len(f) != len(cols):
                raise AnalysisError(f"reference file {where}: row has {len(f)} fields, the "
                                    f"column line has {len(cols)}: {line!r}")
            r = dict(zip(cols, f))
            try:
                key = (r["stack"], int(r["tile_x"]), int(r["tile_y"]))
                z = float(r["z_um"])
            except ValueError:
                raise AnalysisError(f"reference file {where}: bad number in {line!r}") from None
            if key not in number:
                raise AnalysisError(f"reference file {where}: {key[0]} {key[1]}_{key[2]} is not "
                                    f"a stack of {self.frames_dir}/index.txt")
            tile = number[key]
            if tile in out:
                raise AnalysisError(f"reference file {where}: {self.name(tile)} has two rows")
            if not any(abs(p["z_um"] - z) < 1e-6 for p in self.planes[tile]):
                raise AnalysisError(f"reference file {where}: z_um {z} is not a plane of "
                                    f"{self.name(tile)}")
            out[tile] = (z, r["rule"])
        absent = [self.name(t) for t in self.planes if t not in out]
        if absent:
            raise AnalysisError(f"reference file {where} has no row for {len(absent)} stacks, "
                                f"first {absent[0]}")
        return out

    def name(self, tile):
        k = self.order[tile]
        return f"{k[0]} {k[1]}_{k[2]}" if k[0] == "tile_example" else k[0]

    def _check(self, tile):
        if tile not in self.planes:
            raise AnalysisError(f"tile {tile} is not in {self.frames_dir}/index.txt "
                                f"({len(self.planes)} tiles)")

    def ref(self, tile):
        """The tile's reference focus z (um), or None if there is no reference file."""
        self._check(tile)
        return self._ref[tile][0] if self.available else None

    def rules(self):
        """{rule text: number of stacks using it}."""
        out = {}
        for _, rule in self._ref.values():
            out[rule] = out.get(rule, 0) + 1
        return out

    def spacing(self, tile):
        """Median spacing (um) between the tile's neighbouring planes."""
        self._check(tile)
        z = [r["z_um"] for r in self.planes[tile]]
        return float(np.median(np.diff(z))) if len(z) > 1 else None

    def out_of_stack(self, tile, true_z):
        """True if true_z lies more than half the plane spacing below the tile's first plane or
        above its last (docs/notes/decisions.md, "Out-of-stack tolerance (m24)"). Exactly half
        a spacing out is not out of stack."""
        self._check(tile)
        lo, hi = self.bounds[tile]
        return true_z < lo or true_z > hi

    def check_plane(self, tile, plane_z, where):
        """Stop if plane_z is not one of the tile's planes (wrong tile numbering)."""
        self._check(tile)
        if not any(abs(r["z_um"] - plane_z) < 1e-6 for r in self.planes[tile]):
            raise AnalysisError(f"{where}: plane_z_um {plane_z} is not a plane of tile {tile} "
                                f"({self.name(tile)}); the tile numbering in tools/analyse.py "
                                "(References) does not match the run")


# ================================================================ statistics

def median(x):
    return float(np.median(x)) if len(x) else None


def pct(x, q):
    return float(np.percentile(x, q)) if len(x) else None


def vmax(x):
    return float(max(x)) if len(x) else None


def mean(x):
    return float(np.mean(x)) if len(x) else None


def absl(x):
    return [abs(v) for v in x]


# ================================================================ joins inside one run

class Joined:
    """focusd's sweeps and frames of one run, each frame joined to its camd-frame row."""

    def __init__(self, run, refs):
        self.run = run
        self.refs = refs
        self.sweeps = {}
        for s in run.rows("focusd-sweep"):
            sid = int(s["sweep_id"])
            if sid in self.sweeps:
                raise AnalysisError(f"run {run_label(run)}: sweep_id {sid} appears twice in "
                                    "focusd-sweep (two copies of one run?)")
            self.sweeps[sid] = s
        camd = {}
        for c in run.rows("camd-frame"):
            if c["client"] == "focusd":
                camd[(int(c["clock_t0_ns"]), int(c["frame_no"]))] = c
        self.frames = {sid: [] for sid in self.sweeps}
        for f in run.rows("focusd-frame"):
            sid = int(f["sweep_id"])
            if sid not in self.sweeps:
                raise AnalysisError(f"run {run_label(run)}: focusd-frame sweep_id {sid} has no "
                                    "focusd-sweep row")
            f = dict(f)
            f["camd"] = None
            if f["frame_no"] != "":
                key = (int(self.sweeps[sid]["clock_t0_ns"]), int(f["frame_no"]))
                f["camd"] = camd.get(key)
                if f["camd"] is None and f["status"] == "scored":
                    raise AnalysisError(f"run {run_label(run)}: sweep {sid} frame "
                                        f"{f['frame_no']} has no camd-frame row")
                if f["camd"] is not None:
                    refs.check_plane(int(f["camd"]["tile"]), float(f["camd"]["plane_z_um"]),
                                     f"run {run_label(run)}, camd frame {f['frame_no']}")
            self.frames[sid].append(f)

    def scored(self, sid):
        return [f for f in self.frames[sid] if f["status"] == "scored"]

    def frame_out_of_stack(self, f):
        """True if a frame with a camd-frame row counts as out of stack: its true z more than
        half a plane spacing beyond the tile's first or last plane (References.out_of_stack).
        Stops if such a frame was not flagged by camd, which flags any true z beyond the planes:
        the index and the run would disagree."""
        c = f["camd"]
        oos = self.refs.out_of_stack(int(c["tile"]), float(c["true_z_um"]))
        if oos and c["out_of_stack"] != "1":
            raise AnalysisError(f"run {run_label(self.run)}: camd frame {c['frame_no']} (tile "
                                f"{c['tile']}) has true z {c['true_z_um']}, more than half a "
                                "plane beyond the tile's planes, but camd did not flag it out "
                                "of stack; the frames index does not match the run")
        return oos

    def out_of_stack(self, sid):
        """True if any scored frame of the sweep counts as out of stack (frame_out_of_stack)."""
        return any(self.frame_out_of_stack(f) for f in self.scored(sid))

    def tile(self, sid):
        """The tile of the sweep's frames, from camd-frame; None if no frame matched."""
        tiles = {int(f["camd"]["tile"]) for f in self.frames[sid] if f["camd"] is not None}
        if len(tiles) > 1:
            raise AnalysisError(f"run {run_label(self.run)}: sweep {sid} has frames from tiles "
                                f"{sorted(tiles)}")
        return tiles.pop() if tiles else None

    def peak_error(self, sid, refs):
        """(peak_z_um + shift) - reference z, shift from the in_fit frames; None if not ok."""
        s = self.sweeps[sid]
        if s["status"] != "ok" or not refs.available:
            return None
        fit = [f for f in self.frames[sid] if f["in_fit"] == "1"]
        for f in fit:
            if f["camd"] is None:
                raise AnalysisError(f"run {run_label(self.run)}: sweep {sid} capture {f['seq']} "
                                    f"(frame_no {f['frame_no'] or 'empty'}) has in_fit = 1 but no "
                                    "camd-frame row, so its true z is unknown")
        pairs = sorted((float(f["z_est_um"]), float(f["camd"]["true_z_um"])) for f in fit)
        if not pairs:
            raise AnalysisError(f"run {run_label(self.run)}: sweep {sid} is ok but has no "
                                "in_fit frames")
        z_est = [p[0] for p in pairs]
        shifts = [p[1] - p[0] for p in pairs]
        peak = float(s["peak_z_um"])
        shift = float(np.interp(peak, z_est, shifts))
        return peak + shift - refs.ref(self.tile(sid))


# ================================================================ statistics per repeat and pooled
#
# Each raw_mN(run) returns the run's raw values as lists: one value per frame, per sweep, or (for
# counts) one number per run. summarise_mN(raw) turns such lists into the statistics. The same
# summarise function gives a repeat's statistics (its own lists) and the condition's pooled
# statistics (every repeat's lists joined end to end; counts add up). docs/notes/decisions.md,
# "Analysis rules": statistics are given per repeat and per condition (all repeats pooled).

def raw_m2(run, refs):
    """Measurement 2, one repeat. Time and frames to focus count every sweep, whatever its
    status; final focus error only ok sweeps with no out-of-stack scored frame."""
    j = Joined(run, refs)
    tiles = {}
    for t in run.rows("scand-tile"):
        if t["sweep_id"] != "":
            tiles[int(t["sweep_id"])] = int(t["tile"])
    moves = {int(m["t0_ns"]): m for m in run.rows("staged-move")}
    raw = {"times": [], "frames": [], "errors": [], "not_ok": [0], "dropped": [0]}
    for sid, s in sorted(j.sweeps.items()):
        raw["times"].append((int(s["t_reply_ns"]) - int(s["t_request_ns"])) / 1e6)
        raw["frames"].append(int(s["frames_captured"]))
        if s["status"] != "ok":
            raw["not_ok"][0] += 1
            continue
        if j.out_of_stack(sid):
            raw["dropped"][0] += 1
            continue
        move = moves.get(int(s["final_move_t0_ns"]))
        if move is None:
            raise AnalysisError(f"run {run_label(run)}: sweep {sid}'s final_move_t0_ns "
                                f"{s['final_move_t0_ns']} has no staged-move row")
        if sid not in tiles:
            raise AnalysisError(f"run {run_label(run)}: sweep {sid} has no scand-tile row")
        if int(move["tile"]) != tiles[sid]:
            raise AnalysisError(f"run {run_label(run)}: sweep {sid}: scand-tile says tile "
                                f"{tiles[sid]}, staged-move says {move['tile']}")
        if refs.available:
            raw["errors"].append(float(move["true_z_end_um"]) - refs.ref(tiles[sid]))
    return raw


def summarise_m2(raw):
    times, ae = raw["times"], absl(raw["errors"])
    return {
        "sweeps": (len(times), ""),
        "sweeps_not_ok": (sum(raw["not_ok"]), ""),
        "sweeps_dropped_from_final_error_out_of_stack": (sum(raw["dropped"]), ""),
        "time_to_focus_median_ms": (median(times), "ms"),
        "time_to_focus_p95_ms": (pct(times, 95), "ms"),
        "frames_to_focus_median": (median(raw["frames"]), "frames"),
        "abs_final_focus_error_median_um": (median(ae), "um"),
        "abs_final_focus_error_p95_um": (pct(ae, 95), "um"),
    }


def sweep_missed(frames):
    """Frames missed in one sweep: camd's missed count summed over the sweep's captures that came
    back with a frame, leaving out the first of them. camd counts the frames this client missed
    since its previous request, so the sweep's first frame carries every frame since focusd's
    last capture, in the previous sweep: the time between sweeps (the XY move, scand's turn),
    not frames missed by this sweep. Captures are taken in seq order."""
    with_frame = sorted((int(f["seq"]), int(f["camd_missed"])) for f in frames
                        if f["camd_missed"] != "")
    return sum(m for _, m in with_frame[1:])


def raw_m3(run, refs):
    """Measurement 3, one repeat: wait per capture, missed frames, peak error, pings. A sweep with
    an out-of-stack scored frame stays in every statistic but peak error, and is counted
    (docs/notes/decisions.md, "Analysis rules": m3 out-of-stack frames)."""
    j = Joined(run, refs)
    raw = {k: [] for k in ("waits", "naive", "est", "missed", "late", "timeouts", "peak_err",
                           "pings", "bursts", "pings_total")}
    raw["dropped"] = [0]
    for sid, s in sorted(j.sweeps.items()):
        frames = j.frames[sid]
        raw["waits"] += [(int(f["t_reply_ns"]) - int(f["t_send_ns"])) / 1e6 for f in frames]
        raw["missed"].append(sweep_missed(frames))
        raw["late"].append(int(s["frames_late"]))
        raw["timeouts"].append(int(s["frames_timeout"]))
        raw["pings"].append(int(s["pings"]))
        for f in j.scored(sid):
            true_z = float(f["camd"]["true_z_um"])
            raw["naive"].append(float(f["z_naive_um"]) - true_z)
            raw["est"].append(float(f["z_est_um"]) - true_z)
        if j.out_of_stack(sid):           # kept for timing; left out of peak error only
            raw["dropped"][0] += 1
            continue
        e = j.peak_error(sid, refs)
        if e is not None:
            raw["peak_err"].append(e)
    raw["bursts"] = [(int(b["t_end_ns"]) - int(b["t_start_ns"])) / 1e6
                     for b in run.rows("inspectd-burst")]
    totals = [int(r["value"]) for r in run.rows("fault-log")
              if r["process"] == "superd" and r["event"] == "pings_total"]
    raw["pings_total"] = totals[-1:]
    return raw


def summarise_m3(raw):
    waits = raw["waits"]
    ape, an, ae = absl(raw["peak_err"]), absl(raw["naive"]), absl(raw["est"])
    return {
        "sweeps": (len(raw["missed"]), ""),
        "sweeps_dropped_from_peak_error_out_of_stack": (sum(raw["dropped"]), ""),
        "captures": (len(waits), ""),
        "wait_median_ms": (median(waits), "ms"),
        "wait_p95_ms": (pct(waits, 95), "ms"),
        "wait_p99_ms": (pct(waits, 99), "ms"),
        "wait_max_ms": (vmax(waits), "ms"),
        "missed_per_sweep_mean": (mean(raw["missed"]), "frames"),
        "late_per_sweep_mean": (mean(raw["late"]), "frames"),
        "timeouts_per_sweep_mean": (mean(raw["timeouts"]), "frames"),
        "abs_peak_error_median_um": (median(ape), "um"),
        "abs_peak_error_p95_um": (pct(ape, 95), "um"),
        "superd_pings_during_sweeps": (sum(raw["pings"]), "pings"),
        "superd_pings_total": (sum(raw["pings_total"]) if raw["pings_total"] else None, "pings"),
        "abs_z_error_camera_timestamp_median_um": (median(ae), "um"),
        "abs_z_error_camera_timestamp_p95_um": (pct(ae, 95), "um"),
        "abs_z_error_naive_median_um": (median(an), "um"),
        "abs_z_error_naive_p95_um": (pct(an, 95), "um"),
        "inspectd_burst_mean_ms": (mean(raw["bursts"]), "ms"),
    }


def raw_m4(run, refs):
    """Measurement 4, one repeat. Per-frame z error keeps every scored frame, out-of-stack ones
    included (it is about position, not the image); a sweep with an out-of-stack scored frame is
    dropped from peak error and counted (docs/notes/decisions.md, "Analysis rules")."""
    j = Joined(run, refs)
    raw = {k: [] for k in ("errors", "shifts", "remainders", "usable", "peak_err")}
    raw["dropped"] = [0]
    for sid in sorted(j.sweeps):
        scored = j.scored(sid)
        e = [float(f["z_est_um"]) - float(f["camd"]["true_z_um"]) for f in scored]
        if e:
            shift = sum(e) / len(e)       # the sweep's constant shift: its mean error
            raw["errors"] += e
            raw["shifts"].append(shift)
            raw["remainders"] += [v - shift for v in e]
        raw["usable"].append(sum(1 for f in scored if not j.frame_out_of_stack(f)))
        if j.out_of_stack(sid):
            raw["dropped"][0] += 1
            continue
        pe = j.peak_error(sid, refs)
        if pe is not None:
            raw["peak_err"].append(pe)
    return raw


def summarise_m4(raw):
    ae, ash = absl(raw["errors"]), absl(raw["shifts"])
    ar, ap = absl(raw["remainders"]), absl(raw["peak_err"])
    return {
        "sweeps": (len(raw["usable"]), ""),
        "scored_frames": (len(ae), ""),
        "abs_z_error_median_um": (median(ae), "um"),
        "abs_z_error_p95_um": (pct(ae, 95), "um"),
        "abs_shift_median_um": (median(ash), "um"),
        "abs_shift_p95_um": (pct(ash, 95), "um"),
        "abs_remainder_median_um": (median(ar), "um"),
        "abs_remainder_p95_um": (pct(ar, 95), "um"),
        "sweeps_dropped_from_peak_error_out_of_stack": (sum(raw["dropped"]), ""),
        "abs_peak_error_median_um": (median(ap), "um"),
        "abs_peak_error_p95_um": (pct(ap, 95), "um"),
        "usable_frames_per_sweep_median": (median(raw["usable"]), "frames"),
    }


def raw_m5(run, refs):
    """Measurement 5, one run: time from fault to resume, tiles lost, fault repeats."""
    events = sorted(run.rows("fault-log"), key=lambda r: int(r["t_ns"]))
    resume_ms, pending, kinds = [], None, []
    for e in events:
        if e["event"] == "fault_start":
            pending = int(e["t_ns"])
            kinds.append(e["detail"])
        elif e["event"] == "scan_resumed" and pending is not None:
            resume_ms.append((int(e["t_ns"]) - pending) / 1e6)
            pending = None
    want = run.settings["csctl.fault"]
    if any(k != want for k in kinds):
        raise AnalysisError(f"run {run_label(run)}: csctl.fault is {want} but fault_start "
                            f"rows say {sorted(set(kinds))}")
    tiles = run.rows("scand-tile")
    seen = set()
    for t in tiles:
        key = (int(t["scan_pos"]), int(t["attempt"]))
        if key in seen:
            raise AnalysisError(f"run {run_label(run)}: scand-tile has scan_pos {key[0]} "
                                f"attempt {key[1]} twice (two copies of one run?)")
        seen.add(key)
    finished = {int(t["scan_pos"]) for t in tiles if t["tile_result"] in ("done", "flagged")}
    n_tiles = int(run.settings["scand.tiles"])
    fault_pos = int(run.settings["csctl.fault_scan_pos"])
    repeats = [int(t["scan_pos"]) for t in tiles if t["reason"] == "fault_repeat"]
    return {
        "resume_ms": resume_ms,
        "faults": [len(kinds)],
        "lost": [sum(1 for p in range(1, n_tiles + 1) if p not in finished)],
        "repeats": [len(repeats)],
        "repeats_elsewhere": [sum(1 for p in repeats if p != fault_pos)],
        "edge": [sum(1 for t in tiles if t["reason"] == "edge_retry")],
    }


def summarise_m5(raw):
    times = raw["resume_ms"]
    return {
        "faults": (sum(raw["faults"]), ""),
        "resumes": (len(times), ""),
        "time_to_resume_median_ms": (median(times), "ms"),
        "time_to_resume_max_ms": (vmax(times), "ms"),
        "tiles_lost": (sum(raw["lost"]), "tiles"),
        "fault_repeats": (sum(raw["repeats"]), "tiles"),
        "fault_repeats_not_at_fault_scan_pos": (sum(raw["repeats_elsewhere"]), "tiles"),
        "edge_retries": (sum(raw["edge"]), "tiles"),
    }


RAW = {"m2": raw_m2, "m3": raw_m3, "m4": raw_m4, "m5": raw_m5}
SUMMARISE = {"m2": summarise_m2, "m3": summarise_m3, "m4": summarise_m4, "m5": summarise_m5}


def pool(raws):
    """Every repeat's raw lists joined end to end, key by key."""
    out = {}
    for raw in raws:
        for k, v in raw.items():
            out.setdefault(k, []).extend(v)
    return out


# ================================================================ conditions

def run_label(run):
    return f"{run.config_file} (seed {run.seed})"


class Condition:
    """The runs of one measurement that share every setting but run.repeat."""

    def __init__(self, measurement, settings):
        self.measurement = measurement
        self.settings = {k: v for k, v in settings.items() if k != "run.repeat"}
        self.runs = []          # sorted by seed
        self.stats = []         # per run: {name: (value, unit)}
        self.lists = []         # per run: raw lists
        self.pooled = {}        # all runs pooled: {name: (value, unit)}

    def get(self, key):
        return self.settings[key]

    def fnum(self, key):
        return float(self.settings[key])

    def label(self):
        s = self.settings
        if self.measurement == "m2":
            bl = "on" if float(s["staged.backlash_um"]) > 0 else "off"
            return f"{s['scand.method']}, backlash {bl} ({s['staged.backlash_um']} um)"
        if self.measurement == "m3":
            if float(s["inspectd.load_t"]) == 0:
                return f"no inspectd, inheritance {s['camd.inheritance']}"
            return f"inspectd {s['inspectd.load_t']} x T, inheritance {s['camd.inheritance']}"
        if self.measurement == "m4":
            t = ", ".join(s[k] for k in TIMING_KEYS)
            return (f"{s['scand.method']}, {s['staged.accel_um_s2']} um/s2, timing "
                    f"{timing_name(self)} (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = ({t})")
        return f"fault {s['csctl.fault']}"

    def repeats_ok(self):
        return len(self.runs) == REQUIRED_RUNS[self.measurement]

    def values(self, stat):
        """The statistic's value for each run, in seed order."""
        return [st[stat][0] for st in self.stats]


def build_conditions(runs, refs):
    """Group runs into conditions and compute each run's and each condition's statistics.

    Stops if two runs of one condition share a seed or run.repeat (a renamed copy of a run).
    Returns ({measurement: [Condition]}, [runs not used, with the reason]).
    """
    groups, unused = {}, []
    for run in runs:
        m = run.measurement
        if m is None:
            unused.append((run, "config's first line does not start '# m2:' .. '# m5:'"))
            continue
        missing = [k for k in CONDITION_KEYS[m] if k not in run.settings]
        if missing:
            raise AnalysisError(f"run {run_label(run)} ({m}) does not set "
                                f"{', '.join(missing)} in its config")
        groups.setdefault((m, run.condition_key()), []).append(run)
    clashes = []
    for rs in groups.values():
        for i, a in enumerate(rs):
            for b in rs[i + 1:]:
                if a.seed == b.seed or a.settings["run.repeat"] == b.settings["run.repeat"]:
                    clashes.append(f"{a.config_file} and {b.config_file} (seed {a.seed} and "
                                   f"{b.seed}, run.repeat {a.settings['run.repeat']} and "
                                   f"{b.settings['run.repeat']})")
    if clashes:
        raise AnalysisError(f"{len(clashes)} pairs of runs in one condition share a seed or "
                            "run.repeat (a renamed copy of a run?); remove one of each pair:\n  "
                            + "\n  ".join(clashes))
    out = {m: [] for m in REQUIRED_RUNS}
    for (m, _), rs in sorted(groups.items(), key=lambda kv: kv[0]):
        c = Condition(m, rs[0].settings)
        for run in sorted(rs, key=lambda r: r.seed):
            try:
                raw = RAW[m](run, refs)
            except (ValueError, KeyError, IndexError) as e:
                raise AnalysisError(
                    f"run {run_label(run)} ({m}): a field could not be read "
                    f"({type(e).__name__}: {e}); its files: "
                    + ", ".join(f["path"] for f in run.files)) from None
            c.runs.append(run)
            c.lists.append(raw)
            c.stats.append(SUMMARISE[m](raw))
        c.pooled = SUMMARISE[m](pool(c.lists))
        out[m].append(c)
    return out, unused


# ================================================================ claim rules

class Claim:
    """One claim rule's outcome: MET, NOT MET or REFUSED, with the numbers it compared."""

    def __init__(self, measurement, rule, outcome, numbers, note=""):
        self.measurement, self.rule, self.outcome = measurement, rule, outcome
        self.numbers, self.note = numbers, note

    def line(self):
        word = {"MET": "MET", "NOT MET": "NOT MET, reported as measured",
                "REFUSED": "REFUSED, no claim"}[self.outcome]
        text = f"**Claim ({self.measurement}): {word}.** {self.rule} Compared: {self.numbers}"
        return text + (f" {self.note}" if self.note else "")


def fmt3(v):
    if v is None:
        return "–"
    if isinstance(v, float):
        return f"{v:.3f}"
    return str(v)


def fmt_list(vals):
    return "[" + ", ".join(fmt3(v) for v in vals) + "]"


def pick(conds, **want):
    """The conditions whose settings match every key=value given (numbers compared as floats)."""
    out = []
    for c in conds:
        ok = True
        for k, v in want.items():
            key = k.replace("__", ".")
            have = c.settings.get(key)
            if isinstance(v, float):
                ok = ok and have is not None and float(have) == v
            elif callable(v):
                ok = ok and have is not None and v(have)
            else:
                ok = ok and have == v
        if ok:
            out.append(c)
    return out


def need_one(m, rule, name, found):
    """Exactly one condition with the plan's repeat count, or a REFUSED claim saying why."""
    if len(found) != 1:
        return None, Claim(m, rule, "REFUSED", "–",
                           f"Found {len(found)} conditions for {name}, need exactly 1.")
    c = found[0]
    if not c.repeats_ok():
        return None, Claim(m, rule, "REFUSED", "–",
                           f"{c.label()} has {len(c.runs)} repeats; the plan needs "
                           f"{REQUIRED_RUNS[m]}.")
    return c, None


def claim_m2(conds):
    """Time to focus, ClearSweep vs stop-and-go, backlash on: the 3 repeats' p95s do not overlap.
    Every sweep counts, whatever its status; the text gives each side's not-ok sweeps."""
    rule = ("Time to focus (every sweep, EDGE and fault sweeps included), ClearSweep vs "
            "stop-and-go, backlash on: the p95s of the 3 repeats do not overlap.")
    on = lambda v: float(v) > 0
    cs, refusal = need_one("m2", rule, "ClearSweep with backlash on",
                           pick(conds, scand__method="clearsweep", staged__backlash_um=on))
    if refusal:
        return refusal
    sg, refusal = need_one("m2", rule, "stop-and-go with backlash on",
                           pick(conds, scand__method="stopgo", staged__backlash_um=on))
    if refusal:
        return refusal
    a, b = cs.values("time_to_focus_p95_ms"), sg.values("time_to_focus_p95_ms")
    nums = (f"ClearSweep p95s {fmt_list(a)} ms; stop-and-go p95s {fmt_list(b)} ms. Sweeps not "
            f"ending ok, per repeat: ClearSweep {fmt_list(cs.values('sweeps_not_ok'))}, "
            f"stop-and-go {fmt_list(sg.values('sweeps_not_ok'))}.")
    if None in a or None in b:
        return Claim("m2", rule, "REFUSED", nums, "A repeat has no sweep.")
    if max(a) < min(b):
        return Claim("m2", rule, "MET", nums, "ClearSweep's are lower.")
    if max(b) < min(a):
        return Claim("m2", rule, "MET", nums, "Stop-and-go's are lower.")
    return Claim("m2", rule, "NOT MET", nums)


def claim_m3(conds):
    """p95 wait, inheritance off vs on: at 2 or more load levels, the 3 off p95s all sit above the
    3 on p95s. Judged only when every load level of the plan has an off and an on condition."""
    rule = ("p95 wait per capture, inheritance off vs on: at 2 or more load levels, the 3 off "
            "p95s all sit above the 3 on p95s.")
    parts, above = [], 0
    pairs = []
    for load in M3_LOADS:                  # check every level before judging any
        here = pick(conds, inspectd__load_t=load)
        off, refusal = need_one("m3", rule, f"load {fmt3(load)} x T, inheritance off",
                                pick(here, camd__inheritance="off"))
        if refusal:
            return refusal
        on, refusal = need_one("m3", rule, f"load {fmt3(load)} x T, inheritance on",
                               pick(here, camd__inheritance="on"))
        if refusal:
            return refusal
        pairs.append((load, off, on))
    for load, off, on in pairs:
        a, b = off.values("wait_p95_ms"), on.values("wait_p95_ms")
        if None in a or None in b:
            return Claim("m3", rule, "REFUSED", "–",
                         f"A repeat at load {fmt3(load)} x T has no captures.")
        yes = min(a) > max(b)
        above += yes
        parts.append(f"{fmt3(load)} x T: off {fmt_list(a)} vs on {fmt_list(b)} ms "
                     f"({'off all above' if yes else 'overlap or on above'})")
    nums = "; ".join(parts) + f". Load levels with off all above on: {above} of {len(pairs)}."
    return Claim("m3", rule, "MET" if above >= 2 else "NOT MET", nums)


def m3_costs(conds):
    """The cost with inheritance on, per load level (docs/notes/decisions.md, "Analysis rules"):
    the median over the 3 repeats of (p95 wait with inheritance on - p95 wait with no inspectd),
    repeats paired by run.repeat. Returns [(load, cost ms or None, note)]."""
    none = [c for c in conds if c.fnum("inspectd.load_t") == 0]
    out = []
    for load in M3_LOADS:
        on = pick(conds, inspectd__load_t=load, camd__inheritance="on")
        if len(none) != 1 or len(on) != 1:
            out.append((load, None, f"needs 1 no-inspectd and 1 inheritance-on condition, found "
                                    f"{len(none)} and {len(on)}"))
            continue
        a, b = on[0], none[0]
        if not (a.repeats_ok() and b.repeats_ok()):
            out.append((load, None, "a condition does not have 3 repeats"))
            continue
        pa = {r.settings["run.repeat"]: st["wait_p95_ms"][0] for r, st in zip(a.runs, a.stats)}
        pb = {r.settings["run.repeat"]: st["wait_p95_ms"][0] for r, st in zip(b.runs, b.stats)}
        if set(pa) != set(pb) or None in pa.values() or None in pb.values():
            out.append((load, None, "the two conditions' run.repeat values or captures differ"))
            continue
        out.append((load, median([pa[r] - pb[r] for r in pa]), ""))
    return out


def m3_low_captures(conds):
    """Repeats with fewer than MIN_CAPTURES captures (plan, measurement 3)."""
    return [(c, run, st["captures"][0]) for c in conds for run, st in zip(c.runs, c.stats)
            if st["captures"][0] < MIN_CAPTURES]


def timing_name(c):
    """The name of an m4 condition's timing setting (docs/notes/decisions.md, "Timing knobs"),
    or 'not a decided setting'."""
    t = tuple(c.fnum(k) for k in TIMING_KEYS)
    for name, value in TIMING_SETTINGS.items():
        if t == value:
            return name
    return "not a decided setting"


def claim_m4(conds):
    """At the moderate timing setting (10 / +-2 / 10, checked against those values) and
    100 um/s^2: the p95 of the total absolute per-frame z error, ClearSweep's 3 all below plain
    Flow B's; usable frames per sweep medians, ClearSweep's 3 all above ramps-dropped's.
    Returns two claims."""
    rule_z = ("z error at the moderate timing setting and 100 um/s2, ClearSweep vs plain Flow B, "
              "on the p95 of the total absolute per-frame z error (shift plus remainder): "
              "ClearSweep's 3 p95s all sit below Flow B's.")
    rule_u = ("Usable frames per sweep at the moderate timing setting and 100 um/s2, ClearSweep "
              "vs ramps-dropped: ClearSweep's 3 medians all sit above.")
    odd = [c.label() for c in conds if timing_name(c) == "not a decided setting"]
    if odd:
        note = ("These conditions' timing settings are none of docs/notes/decisions.md's none, "
                "moderate (10 / 10 / 2) or large (30 / 30 / 5): " + "; ".join(odd) + ".")
        return [Claim("m4", rule_z, "REFUSED", "–", note), Claim("m4", rule_u, "REFUSED", "–", note)]
    here = [c for c in conds if timing_name(c) == "moderate"
            and c.fnum("staged.accel_um_s2") == CLAIM_ACCEL]
    out = []
    for rule, other, other_name, stat, below in (
            (rule_z, "flowb", "plain Flow B", "abs_z_error_p95_um", True),
            (rule_u, "flowb_ramps", "ramps-dropped", "usable_frames_per_sweep_median", False)):
        cs, refusal = need_one("m4", rule, "ClearSweep at moderate timing and 100 um/s2",
                               pick(here, scand__method="clearsweep"))
        if refusal is None:
            ob, refusal = need_one("m4", rule, f"{other_name} at moderate timing and 100 um/s2",
                                   pick(here, scand__method=other))
        if refusal:
            out.append(refusal)
            continue
        a, b = cs.values(stat), ob.values(stat)
        nums = f"ClearSweep {fmt_list(a)}; {other_name} {fmt_list(b)}."
        if None in a or None in b:
            out.append(Claim("m4", rule, "REFUSED", nums, "A repeat has no scored frame."))
            continue
        met = max(a) < min(b) if below else min(a) > max(b)
        out.append(Claim("m4", rule, "MET" if met else "NOT MET", nums))
    return out


def run_passes_m5(st):
    """0 lost tiles, at least 1 fault, one resume per fault, one fault repeat per fault, all at
    csctl.fault_scan_pos."""
    faults = st["faults"][0]
    return (st["tiles_lost"][0] == 0 and faults >= 1 and st["resumes"][0] == faults
            and st["fault_repeats"][0] == faults
            and st["fault_repeats_not_at_fault_scan_pos"][0] == 0)


def claim_m5(conds):
    """Every run finishes with 0 lost tiles and exactly 1 fault repeat per fault."""
    rule = ("Every run finishes with 0 lost tiles, one resume and exactly 1 fault repeat per "
            "fault, at the faulted scan position, for each of crash, hang before receive and hang while "
            "holding a request.")
    parts, failed = [], 0
    for kind in FAULT_KINDS:
        c, refusal = need_one("m5", rule, f"fault {kind}", pick(conds, csctl__fault=kind))
        if refusal:
            return refusal
        bad = sum(1 for st in c.stats if not run_passes_m5(st))
        failed += bad
        parts.append(f"{kind}: lost {fmt_list(c.values('tiles_lost'))}, faults "
                     f"{fmt_list(c.values('faults'))}, resumes {fmt_list(c.values('resumes'))}, "
                     f"fault repeats "
                     f"{fmt_list(c.values('fault_repeats'))}, of them not at the faulted "
                     f"position {fmt_list(c.values('fault_repeats_not_at_fault_scan_pos'))} "
                     f"({bad} runs fail)")
    return Claim("m5", rule, "MET" if failed == 0 else "NOT MET", "; ".join(parts) + ".")


def all_claims(conditions):
    return ([claim_m2(conditions["m2"]), claim_m3(conditions["m3"])]
            + claim_m4(conditions["m4"]) + [claim_m5(conditions["m5"])])


# ================================================================ output

TEST_LABEL = "TEST DATA"


# Returns a path for the outputs: relative to the repo if inside it, else to the current folder,
# so no output carries the machine's folder names.
def shown(path):
    path = str(path)
    if not os.path.isabs(path):
        return path
    if Path(path).resolve().is_relative_to(REPO):
        return os.path.relpath(path, REPO)
    return os.path.relpath(path)


def header_lines(commit, files, results_dir, frames_dir, reference_path):
    """The lines every output starts with (without a comment marker)."""
    test = sum(1 for f in files if any(TEST_LABEL in c for c in f["config"]))
    lines = [f"git_commit: {commit}",
             "written by: tools/analyse.py"]
    if test:
        lines.append(f"WARNING: {test} of {len(files)} input files are labelled '{TEST_LABEL}' "
                     "in their config: these numbers are not measurements")
    lines += [f"results folder: {shown(results_dir)}",
              f"frames folder: {shown(frames_dir)}",
              f"reference file: {shown(reference_path)}"
              + ("" if os.path.isfile(reference_path) else " (not found)"),
              f"input files: {len(files)}"]
    for f in files:
        lines.append(f"input: {os.path.relpath(f['path'], results_dir)} (format {f['stamp']['format']}, git_commit "
                     f"{f['stamp']['git_commit']})")
    return lines


def reference_text(refs):
    """The tables.md paragraph on the reference focus."""
    spacings = sorted({s for s in (refs.spacing(t) for t in refs.planes) if s is not None})
    gap = ", ".join(fmt3(s) for s in spacings)
    if not refs.available:
        return (f"Peak errors and final focus errors SKIPPED: reference file "
                f"{refs.reference_path} not found (task 19 writes it). They are shown as '–'.")
    rules = "; ".join(f"{n} stacks: {r}" for r, n in sorted(refs.rules().items()))
    return (f"Reference focus from {refs.reference_path} (git_commit {refs.reference_commit}); "
            f"{rules}. The same reference is used for every method. It is a plane's z, so it is "
            f"limited to the stack's plane spacing ({gap} µm in the frames used here).")


def summary_lines(head, conditions):
    """summary.csv: one row per measurement, condition, repeat (seed, or 'all' for the
    condition's pooled statistics) and statistic; then m3's cost with inheritance on."""
    lines = [f"# {h}" for h in head]
    lines.append("measurement,condition,repeat_seed,statistic,value,unit")

    def row(m, label, seed, name, v, unit):
        lines.append(f"{m},{label.replace(',', ';')},{seed},{name},"
                     f"{'' if v is None else fmt3(v)},{unit}")

    for m, conds in conditions.items():
        for c in conds:
            for run, st in zip(c.runs, c.stats):
                for name, (v, unit) in st.items():
                    row(m, c.label(), run.seed, name, v, unit)
            for name, (v, unit) in c.pooled.items():
                row(m, c.label(), "all", name, v, unit)
        if m == "m3" and conds:
            for load, cost, _ in m3_costs(conds):
                row(m, f"inspectd {fmt3(load)} x T", "all", "cost_with_inheritance_on_p95_ms",
                    cost, "ms")
    return lines


def md_table(conds, cols):
    """A markdown table: one row per repeat of each condition, then the condition's pooled row
    (all repeats' values together). cols: [(title, statistic)]."""
    lines = ["| Condition | Seed | " + " | ".join(t for t, _ in cols) + " |",
             "| --- | --- | " + " | ".join("---" for _ in cols) + " |"]
    for c in conds:
        for run, st in zip(c.runs, c.stats):
            lines.append(f"| {c.label()} | {run.seed} | "
                         + " | ".join(fmt3(st[s][0]) for _, s in cols) + " |")
        lines.append(f"| {c.label()} | **all {len(c.runs)} pooled** | "
                     + " | ".join(fmt3(c.pooled[s][0]) for _, s in cols) + " |")
        if not c.repeats_ok():
            lines.append(f"| {c.label()} | – | {len(c.runs)} repeats; the plan needs "
                         f"{REQUIRED_RUNS[c.measurement]} |" + " |" * (len(cols) - 1))
    return lines


def m3_extra_lines(conds):
    """tables.md lines for m3's cost with inheritance on and repeats under 1,000 captures."""
    out = ["Cost with inheritance on, per load level: the median over the 3 repeats of (p95 wait "
           "with inheritance on - p95 wait with no inspectd), repeats paired by run.repeat.", "",
           "| Load | Cost (ms) | Note |", "| --- | --- | --- |"]
    for load, cost, note in m3_costs(conds):
        out.append(f"| {fmt3(load)} x T | {fmt3(cost)} | {note or '–'} |")
    out.append("")
    low = m3_low_captures(conds)
    if low:
        out.append(f"FLAG: {len(low)} repeats have fewer than {MIN_CAPTURES:,} captures (the plan "
                   "asks for more sweeps per repeat then):")
        out += [f"- {c.label()}, {run_label(run)}: {n} captures" for c, run, n in low]
    else:
        out.append(f"Every repeat has at least {MIN_CAPTURES:,} captures.")
    return out + [""]


OUT_OF_STACK_TEXT = (
    "Out of stack: a scored frame counts as out of stack only if its true z (camd's log) lies "
    "more than half the stack's plane spacing beyond its first or last plane; up to that point "
    "the edge plane is the nearest recorded plane, so the image is exactly right "
    "(docs/notes/decisions.md, \"Out-of-stack tolerance (m24)\"). Every out-of-stack count "
    "below, and measurement 4's usable frames, use this rule.")


def tables_lines(head, conditions, claims, unused, refs, plots_note):
    by = {}
    for cl in claims:
        by.setdefault(cl.measurement, []).append(cl)
    out = [head[0], "", "```"] + head[1:] + ["```", "", "# ClearSweep results tables", ""]
    out += ["Every number below was computed by `tools/analyse.py` from the input files listed "
            "above. Statistics: median; pNN is numpy.percentile's linear method. Times in ms, "
            "z in µm. Each condition has one row per repeat, then a pooled row computed from all "
            "its repeats' values together.", ""]
    out += [reference_text(refs), ""]
    out += [OUT_OF_STACK_TEXT, ""]
    if unused:
        out += ["Runs not used:", ""] + [f"- {run_label(r)}: {why}" for r, why in unused] + [""]
    out += [plots_note, ""]

    sections = [
        ("m2", "Measurement 2: time to focus and final focus error (blood tiles)",
         [("sweeps", "sweeps"), ("not ok", "sweeps_not_ok"),
          ("dropped from final error, out of stack", "sweeps_dropped_from_final_error_out_of_stack"),
          ("median time (ms)", "time_to_focus_median_ms"),
          ("p95 time (ms)", "time_to_focus_p95_ms"),
          ("median frames", "frames_to_focus_median"),
          ("median abs final error (µm)", "abs_final_focus_error_median_um"),
          ("p95 abs final error (µm)", "abs_final_focus_error_p95_um")],
         "Time and frames to focus count every sweep, EDGE and fault sweeps included. Final focus "
         "error = staged-move true_z_end_um of the final approach - reference z, for ok sweeps "
         "with no out-of-stack scored frame. It is limited by the plane spacing and reported, "
         "not compared."),
        ("m3", "Measurement 3: focusd's wait per capture under inspectd load",
         [("sweeps", "sweeps"),
          ("dropped from peak error, out of stack", "sweeps_dropped_from_peak_error_out_of_stack"),
          ("captures", "captures"), ("median wait", "wait_median_ms"),
          ("p95 wait", "wait_p95_ms"), ("p99 wait", "wait_p99_ms"), ("max wait", "wait_max_ms"),
          ("mean missed / sweep", "missed_per_sweep_mean"),
          ("mean late / sweep", "late_per_sweep_mean"),
          ("mean timeouts / sweep", "timeouts_per_sweep_mean"),
          ("median abs peak error (µm)", "abs_peak_error_median_um"),
          ("p95 abs peak error (µm)", "abs_peak_error_p95_um"),
          ("superd pings in sweeps", "superd_pings_during_sweeps"),
          ("superd pings total", "superd_pings_total"),
          ("p95 abs z error, camera timestamp (µm)", "abs_z_error_camera_timestamp_p95_um"),
          ("p95 abs z error, naive tagging (µm)", "abs_z_error_naive_p95_um"),
          ("mean inspectd burst (ms)", "inspectd_burst_mean_ms")],
         "Missed = sum of camd's missed count over the sweep's frames after its first frame "
         "(the first carries the frames since the previous sweep); late frames and timeouts "
         "apart. Sweeps with an out-of-stack scored frame stay in wait, missed-frame and ping "
         "statistics, are left out of peak error, and are counted. Peak error's shift comes "
         "from the matched camd-frame rows."),
        ("m4", "Measurement 4: z error and usable frames (zea)",
         [("scored frames", "scored_frames"),
          ("median abs z error", "abs_z_error_median_um"), ("p95 abs z error", "abs_z_error_p95_um"),
          ("median abs shift", "abs_shift_median_um"), ("p95 abs shift", "abs_shift_p95_um"),
          ("median abs remainder", "abs_remainder_median_um"),
          ("p95 abs remainder", "abs_remainder_p95_um"),
          ("dropped from peak error, out of stack", "sweeps_dropped_from_peak_error_out_of_stack"),
          ("median abs peak error", "abs_peak_error_median_um"),
          ("p95 abs peak error", "abs_peak_error_p95_um"),
          ("median usable frames / sweep", "usable_frames_per_sweep_median")],
         "z error per scored frame = z_est_um - camd-frame true_z_um, out-of-stack frames "
         "included. Shift = the sweep's mean error; remainder = each frame's error minus the "
         "shift. All in µm. Sweeps with an out-of-stack scored frame are left out of peak error "
         "and counted. Usable frames = scored frames not out of stack. Peak error's shift comes "
         "from the matched camd-frame rows."),
        ("m5", "Measurement 5: recovery from camera faults",
         [("faults", "faults"), ("resumes", "resumes"),
          ("median time to resume (ms)", "time_to_resume_median_ms"),
          ("max time to resume (ms)", "time_to_resume_max_ms"), ("tiles lost", "tiles_lost"),
          ("fault repeats", "fault_repeats"),
          ("fault repeats not at the faulted position", "fault_repeats_not_at_fault_scan_pos"),
          ("EDGE retries", "edge_retries")],
         "Time to resume = scan_resumed - the fault_start before it."),
    ]
    for m, title, cols, note in sections:
        out += [f"## {title}", "", note, ""]
        if m == "m4":
            for n, t in TIMING_SETTINGS.items():
                out.append(f"Timing setting '{n}' (docs/notes/decisions.md): (cmd_delay_ms, "
                           f"ts_offset_ms, ts_jitter_ms) = ({', '.join(fmt3(v) for v in t)}).")
            out.append("")
        if conditions[m]:
            out += md_table(conditions[m], cols) + [""]
            if m == "m3":
                out += m3_extra_lines(conditions[m])
        else:
            out += ["No runs of this measurement in the input.", ""]
        for cl in by.get(m, []):
            out += [cl.line(), ""]
    return out


# ================================================================ plots

def make_plots(conditions, out_dir, commit):
    """Write the four plots that have data. Returns a note for tables.md."""
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        msg = ("Plots skipped: matplotlib cannot be imported on this host "
               "(install it with: sudo apt install python3-matplotlib).")
        print(f"analyse.py: {msg}", file=sys.stderr)
        return msg
    meta = {"Description": f"tools/analyse.py, git_commit {commit}"}
    colours = {"on": "#2a6fb0", "off": "#d0612b"}
    written = []

    def save(fig, name):
        fig.tight_layout()
        fig.savefig(os.path.join(out_dir, name), dpi=120, metadata=meta)
        plt.close(fig)
        written.append(name)

    m3 = [c for c in conditions["m3"] if c.fnum("inspectd.load_t") > 0]
    if m3:
        fig, ax = plt.subplots(figsize=(6, 4))
        for inh in ("off", "on"):
            xs, ys = [], []
            for c in pick(m3, camd__inheritance=inh):
                for v in c.values("missed_per_sweep_mean"):
                    xs.append(c.fnum("inspectd.load_t"))
                    ys.append(v)
            if xs:
                dx = -0.03 if inh == "off" else 0.03     # side by side, not on top
                ax.plot([x + dx for x in xs], ys, "o", color=colours[inh], label=f"inheritance {inh}")
        ax.set_xlabel("inspectd compute per frame (× T)")
        ax.set_ylabel("mean missed frames per sweep")
        ax.set_title("Measurement 3: missed frames against load\n(one dot per repeat)")
        ax.legend(frameon=False)
        save(fig, "m3-missed-vs-load.png")

        at2 = pick(m3, inspectd__load_t=LOAD_FOR_HISTOGRAM)
        if at2:
            fig, ax = plt.subplots(figsize=(6, 4))
            for inh in ("off", "on"):
                waits = [w for c in pick(at2, camd__inheritance=inh)
                         for lists in c.lists for w in lists["waits"]]
                if waits:
                    ax.hist(waits, bins=30, alpha=0.6, color=colours[inh],
                            label=f"inheritance {inh}")
            ax.set_xlabel("focusd's wait per capture (ms)")
            ax.set_ylabel("captures")
            ax.set_title("Measurement 3: wait per capture at 2 × T, all repeats")
            ax.legend(frameon=False)
            save(fig, "m3-wait-histogram-2T.png")

    if conditions["m4"]:
        conds = conditions["m4"]
        fig, ax = plt.subplots(figsize=(max(6, 0.6 * len(conds) + 2), 4.5))
        x = np.arange(len(conds))
        sh = [c.pooled["abs_shift_median_um"][0] or 0 for c in conds]
        rm = [c.pooled["abs_remainder_median_um"][0] or 0 for c in conds]
        ax.bar(x - 0.2, sh, 0.4, color="#2a6fb0", label="shift")
        ax.bar(x + 0.2, rm, 0.4, color="#d0612b", label="remainder")
        ax.set_xticks(x)
        ax.set_xticklabels([f"{c.get('scand.method')}\n{c.get('staged.accel_um_s2')} um/s2\n"
                            f"{timing_name(c)}" for c in conds], fontsize=7)
        ax.set_ylabel("median abs z error (µm), all repeats pooled")
        ax.set_title("Measurement 4: z error by method, shift and remainder")
        ax.legend(frameon=False)
        save(fig, "m4-z-error.png")

    if conditions["m5"]:
        fig, ax = plt.subplots(figsize=(6, 4))
        for i, c in enumerate(conditions["m5"]):
            ts = [t for lists in c.lists for t in lists["resume_ms"]]
            ax.plot([i] * len(ts), ts, "o", color="#2a6fb0")
        ax.set_xticks(range(len(conditions["m5"])))
        ax.set_xticklabels([c.get("csctl.fault") for c in conditions["m5"]])
        ax.set_ylabel("time from fault to resume (ms)")
        ax.set_title("Measurement 5: time to resume by fault kind\n(one dot per fault)")
        save(fig, "m5-time-to-resume.png")

    return "Plots written: " + (", ".join(written) if written else "none (no data for any plot)") \
        + "."


def write_text(path, lines):
    tmp = str(path) + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(tmp, path)


def under_repo_results(path):
    """True if path is the repository's results folder or inside it."""
    p, r = Path(path).resolve(), (REPO / "results").resolve()
    return p == r or r in p.parents


def run(results_dir, out_dir=DEFAULT_OUT, frames_dir=DEFAULT_FRAMES, commit=None,
        reference=DEFAULT_REFERENCE):
    """Do the whole analysis. Nothing is written unless every step before writing succeeds.

    Returns (conditions, claims).
    """
    if under_repo_results(out_dir):
        raise AnalysisError(f"--out {out_dir} is inside the repository's results folder; "
                            "this tool never writes there")
    try:
        try:
            return analyse_and_write(results_dir, out_dir, frames_dir, commit, reference)
        except (ValueError, KeyError, IndexError) as e:
            # Anything not already caught and named above: index.txt, the reference file or a
            # bug. Named by type and message; the old output is removed below all the same.
            raise AnalysisError(f"stopped on {type(e).__name__}: {e} (input under {results_dir}, "
                                f"{frames_dir}/index.txt or {reference})") from None
    except AnalysisError as e:
        removed = remove_outputs(out_dir)
        if removed:
            raise AnalysisError(f"{e}\nRemoved {len(removed)} output files of an earlier run "
                                f"from {out_dir} ({', '.join(removed)}), so none is left to be "
                                "read as current.") from None
        raise


def remove_outputs(out_dir):
    """Delete the files this tool writes (OUT_FILES) from out_dir; returns their names."""
    removed = []
    for name in OUT_FILES:
        p = os.path.join(out_dir, name)
        if os.path.exists(p):
            os.remove(p)
            removed.append(name)
    return removed


def analyse_and_write(results_dir, out_dir, frames_dir, commit, reference):
    runs, files = load_runs(results_dir)
    refs = References(frames_dir, reference)
    if not refs.available:
        print(f"analyse.py: reference file {reference} not found: peak errors and final focus "
              "errors are skipped", file=sys.stderr)
    conditions, unused = build_conditions(runs, refs)
    claims = all_claims(conditions)
    if commit is None:
        try:
            commit = neighbour_check.git_commit()
        except neighbour_check.CheckError as e:
            raise AnalysisError(str(e)) from None
    head = header_lines(commit, files, results_dir, frames_dir, str(reference))
    summary = summary_lines(head, conditions)

    os.makedirs(out_dir, exist_ok=True)
    remove_outputs(out_dir)                      # no stale output from an earlier run
    plots_note = make_plots(conditions, out_dir, commit)
    write_text(os.path.join(out_dir, "summary.csv"), summary)
    write_text(os.path.join(out_dir, "tables.md"),
               tables_lines(head, conditions, claims, unused, refs, plots_note))
    return conditions, claims


def main(argv=None):
    p = argparse.ArgumentParser(description=DESCRIPTION)
    p.add_argument("--results", required=True, help="folder of stamped CSVs, read at any depth")
    p.add_argument("--frames", default=DEFAULT_FRAMES,
                   help="folder written by tools/convert.py (only its index.txt is read)")
    p.add_argument("--reference", default=str(DEFAULT_REFERENCE),
                   help="reference focus table (default: the repository's "
                        "results/reference-focus.csv, from task 19)")
    p.add_argument("--out", default=str(DEFAULT_OUT), help="output folder (default build/analysis)")
    a = p.parse_args(argv)
    try:
        conditions, claims = run(a.results, a.out, a.frames, reference=a.reference)
    except AnalysisError as e:
        print(f"analyse.py: STOPPED: {e}", file=sys.stderr)
        return 1
    for cl in claims:
        print(f"{cl.measurement}: {cl.outcome}")
    print(f"analyse.py: wrote {a.out}/summary.csv and tables.md")
    return 0


if __name__ == "__main__":
    sys.exit(main())
