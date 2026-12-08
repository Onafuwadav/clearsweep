#!/usr/bin/env python3
"""Measurement 6, offline half: the five-metric test (task 19). Host only, never QNX.

    python3 tools/m6_offline.py --frames DIR [--picks FILE] [--out DIR] [--results]

What it does, in order (agents/tasks/19-metric-test-offline.md):
  1. Reads the frames' index.txt and picks the 20 test stacks: zea/8, USAF/11 and 18 blood tiles
     drawn with the fixed seed STACK_SEED (the same list tools/m6_sheet.py shows the picker).
  2. Reads the by-eye picks (docs/notes/by-eye-picks.csv). It refuses to run, and writes
     nothing, if the file is missing, lacks any of the 20 stacks, or names a z that is not a
     plane of that stack.
  3. Scores every plane of the 20 stacks with the five metrics: the four C metrics of
     lib/focus/focus.c, called through build/libfocus.so (tools/focuslib.py; not rewritten in
     Python), and JPEG size (JPEG_LABEL below).
  4. Works out Sun et al.'s five criteria for each stack, metric and condition: the real stack
     ("original") and three SYNTHETIC changes of it ("dimmed", "noisy", "dark_frame").
  5. Times each C metric on the host over every frame of index.txt (at least 1,000).
  6. Applies the rule of docs/notes/decisions.md ("The loop's metric is chosen by the offline
     test") and prints "Loop metric by the rule: <name>".
  7. Runs the dark-frame guard on every plane of index.txt, and the peak fit on the 20 stacks.
  8. Writes the reference focus table that tools/analyse.py reads.

Outputs, all in --out (default build/m6/): m6-offline.csv, m6-offline.md, m6-rule.md,
m6-guard.csv, m6-fit.csv, reference-focus.csv. Each starts with the same header: git commit,
seeds, JPEG quality and its source, the JPEG-size label, the picks file's git hash, and the
Python, numpy, Pillow and libjpeg versions.
Nothing is written if any of the program's own checks fails (CLAUDE.md rule 8); it then prints
how many failed and exits with code 1. --results (used by make m6-results) also refuses unless the
worktree is clean and the picks file is committed, so the stamped commit really made the files.

Lines of the .md files that hold a host timing number carry TIMING_MARK, so make m6-check can
leave them out when it compares a rerun with the committed files (timing differs run to run).
m6-rule.md also stores the four timings the rule used, at full precision, on one line starting
RULE_TIMINGS_PREFIX. make m6-check passes the committed m6-rule.md with --rule-timings-from, so
the rerun applies the rule's time test to those stored timings, not to its own; everything
else is then compared exactly (docs/notes/decisions.md, "make m6-check and the rule's time
test"). The program still times every frame on that rerun and reports it, marked as above.

---------------------------------------------------------------------------------------------
Sun et al.'s criteria. The task names Y. Sun, S. Duthaler, B. J. Nelson, Microscopy Research and
Technique 65(3), 139-149, 2004. The publisher's page could not be read (HTTP 403). The text used
here is the authors' own copy on Yu Sun's lab page, https://amnl.mie.utoronto.ca/data/J7.pdf,
read on 2026-12-05. Its printed title is "Autofocusing Algorithm Selection in Computer
Microscopy" (the journal paper's is "Autofocusing in computer microscopy: selecting the optimal
focus algorithm") and it prints no journal name, so it may be a different version of the paper.
Section V, "Ranking Methodology", says (quoted):
  - "these focus curves were normalized and the curves inverted with their peak as the global
    minimum."
  - "1) Accuracy: This criterion measures the distance between the best focus position, manually
    determined by proficient microscope technicians, and the maximum of the focus curve."
  - "2) Range: The range criterion describes the distance between two neighboring local minima
    around the global maximum."
  - "3) Number of false maxima: This criterion describes the number of maxima appearing in a
    focus curve, excluding the global maximum."
  - "4) Width: ... The width of a curve at 50% of its height is computed as the width of the
    focus curve."
  - "5) Noise level: ... the squares of the second derivatives are summed. The derivatives are
    obtained by convolving the focus curve with the Laplacian operator [-1, 2, -1]. The value at
    the peak is left out in order not to penalize algorithms with a small width."
  - Section V.6 also defines an overall score (a Euclidean distance over normalised criterion
    distances); it does not say how the distances are normalised, so it is not computed here.
How each is computed here (the function criteria() below):
  - z positions are in planes: z_steps / the stack's plane spacing in steps, so 1.0 = one plane.
  - The sharpest frame ("the maximum of the focus curve") is the highest score; on a tie, the
    lowest z (as tools/neighbour_check.py).
  - Accuracy = |z of the sharpest frame - z of the by-eye pick|, in planes and in um.
  - Range = z of the right-hand local minimum - z of the left-hand one. ASSUMPTION (the paper
    gives no rule for flat stretches or curve ends): from the sharpest frame, step outwards while
    the next frame's score is not higher than the current one; the frame where that stops is the
    local minimum on that side (the stack's end frame if the score never rises again).
  - False maxima: ASSUMPTION on what counts as one maximum. Runs of equal neighbouring scores are
    merged into one point; a point higher than every neighbour it has (an end point has one) is a
    maximum. The count excludes the one maximum holding the sharpest frame.
  - Width: ASSUMPTION (the paper does not say what "normalized" or "its height" is measured
    from): the curve is scaled to n = (s - min) / (max - min), so its height runs 0 to 1. From the
    sharpest frame, on each side, the first frame with n < 0.5 is found and the 0.5 crossing is
    placed by straight-line interpolation between it and the frame before it; if n never drops
    below 0.5 on a side, that side's end frame is used. Width = right crossing - left crossing.
    A flat curve (max = min) has n = 0 everywhere and width = the whole stack.
  - Noise level: on the same scaled curve n, the sum over the inner frames i (1 .. N-2, frames in
    z order, the sharpest frame left out) of (-n[i-1] + 2 n[i] - n[i+1])^2. ASSUMPTION: the
    scaling is the one used for width; the paper's frames are evenly spaced, and so are these
    except in the "dark_frame" condition, where the inserted frame halves one gap (the
    convolution is still taken over the frames in order).
  - Inverting the curve (the paper's normalised form has its peak as the minimum) does not change
    any of these numbers, so it is not done.

---------------------------------------------------------------------------------------------
The synthetic conditions (SYNTHETIC, labelled in every output; all seeded, so reruns are exact):
  - dimmed: every pixel times DIM_FACTOR, rounded half up.                         ASSUMPTION
  - noisy: every pixel plus Gaussian noise of sigma NOISE_SIGMA grey levels, rounded half up,
    clipped to 0..255; seeded per stack and plane.                                 ASSUMPTION
  - dark_frame: one near-black frame inserted into the stack: a copy of one of the stack's planes
    (drawn with the seed) scaled to a mean of DARK_MEAN grey levels (half the guard's 20), plus
    Gaussian noise of sigma DARK_SIGMA, rounded half up and clipped. It goes into a gap between
    two neighbouring planes (drawn with the seed), at the midpoint of their z.      ASSUMPTION
"Fooled" (used by the rule's second test): ASSUMPTION for dimmed and noisy, where the task does
not define it: the metric's sharpest frame on the changed stack is not the one it picks on the
original stack. For dark_frame: the metric picks the inserted near-black frame as sharpest (the
task's own wording).
"""
import argparse
import ctypes
import io
import os
import platform
import random
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import focuslib  # noqa: E402

DESCRIPTION = 'Measurement 6, offline half: the five-metric test. Host only, never QNX.'

REPO = Path(__file__).resolve().parent.parent
DEFAULT_PICKS = REPO / "docs" / "notes" / "by-eye-picks.csv"
DEFAULT_OUT = REPO / "build" / "m6"

INDEX_COLUMNS = ["stack", "tile_x", "tile_y", "plane", "z_steps", "z_um", "width", "height", "file"]
BLOOD = "tile_example"
FIXED_STACKS = ["zea/8", "USAF/11"]
N_BLOOD = 18
N_STACKS = len(FIXED_STACKS) + N_BLOOD

# Seeds. Fixed numbers, chosen once for this task and written in every output.
STACK_SEED = 19       # which 18 blood tiles
NOISE_SEED = 1902     # the noisy condition
DARK_SEED = 1903      # the dark_frame condition

DIM_FACTOR = 0.5      # ASSUMPTION
NOISE_SIGMA = 5.0     # grey levels; ASSUMPTION
DARK_MEAN = 10.0      # grey levels, half the guard's dark_mean_min default (20); ASSUMPTION
DARK_SIGMA = 2.0      # grey levels; ASSUMPTION

JPEG_QUALITY = 75
JPEG_QUALITY_SOURCE = (
    "OpenFlexure server v2.10.1, openflexure_microscope/camera/pi.py line 96 "
    "(self.mjpeg_quality: int = 75) used for the MJPEG stream at line 419, with bitrate control "
    "off (line 97: mjpeg_bitrate = -1; line 420); read only, not copied. The v3.0.0-beta1 server "
    "states no quality: its low-resolution stream uses MJPEGEncoder(100000000), a bitrate of "
    "100 Mbit/s (things/camera/picamera.py line 510)")
JPEG_LABEL = ("jpeg_size: an approximation of OpenFlexure's colour hardware encoder; computed on "
              "grey frames (Pillow, in memory, quality %d)" % JPEG_QUALITY)
SYNTHETIC_LABEL = ("SYNTHETIC: the conditions dimmed, noisy and dark_frame are made-up changes of "
                   "the real stacks (seeded), not real frames")
TIMING_MARK = "[host timing, not QNX]"
RULE_TIMINGS_PREFIX = "Rule timings, ms per frame, full precision:"

C_METRICS = list(focuslib.METRICS)                  # brenner, tenengrad, laplacian, normvar
METRICS = C_METRICS + ["jpeg_size"]
CONDITIONS = ["original", "dimmed", "noisy", "dark_frame"]
MIN_TIMED_FRAMES = 1000
RULE_TIME_FACTOR = 3.0

CRITERIA_SOURCE = ("Sun, Duthaler, Nelson; authors' copy https://amnl.mie.utoronto.ca/data/J7.pdf "
                   "(title printed: \"Autofocusing Algorithm Selection in Computer Microscopy\"), "
                   "section V \"Ranking Methodology\"; see tools/m6_offline.py for each definition "
                   "and its ASSUMPTIONs")


class M6Error(Exception):
    """A problem that stops the program before anything is written (exit code 1)."""


class PicksError(M6Error):
    """The picks file is missing or incomplete: refuse, write nothing."""


# ================================================================ index and stacks

def stack_id(row):
    """The name used for a stack everywhere in measurement 6: zea/8, USAF/11 or
    tile_example/<x>_<y>."""
    if row["stack"] == BLOOD:
        return f"{BLOOD}/{row['tile_x']}_{row['tile_y']}"
    return row["stack"]


def read_index(frames_dir):
    """frames_dir/index.txt -> (um_per_step, {stack id: [rows sorted by z_steps]})."""
    path = Path(frames_dir) / "index.txt"
    try:
        lines = path.read_text().splitlines()
    except OSError as e:
        raise M6Error(f"cannot read {path}: {e}") from None
    um_per_step = None
    stacks = {}
    for n, line in enumerate(lines, 1):
        if line.startswith("#"):
            if line.startswith("# um_per_step:"):
                um_per_step = float(line.split(":", 1)[1])
            continue
        if not line.strip():
            continue
        parts = line.split(" ")
        if len(parts) != len(INDEX_COLUMNS):
            raise M6Error(f"{path} line {n}: {len(parts)} fields, expected {len(INDEX_COLUMNS)}")
        r = dict(zip(INDEX_COLUMNS, parts))
        try:
            for k in ("tile_x", "tile_y", "plane", "z_steps", "width", "height"):
                r[k] = int(r[k])
        except ValueError:
            raise M6Error(f"{path} line {n}: a number field is not an integer") from None
        r["z_um_text"] = r["z_um"]
        r["z_um"] = float(r["z_um"])
        stacks.setdefault(stack_id(r), []).append(r)
    if um_per_step is None:
        raise M6Error(f"{path}: no '# um_per_step:' header line")
    for sid, rows in stacks.items():
        rows.sort(key=lambda r: r["z_steps"])
        zs = [r["z_steps"] for r in rows]
        if len(set(zs)) != len(zs):
            raise M6Error(f"{path}: stack {sid} has two planes with the same z")
        if len(zs) < 3:
            raise M6Error(f"{path}: stack {sid} has {len(zs)} planes, fewer than 3")
    return um_per_step, stacks


def spacing_steps(rows):
    """The stack's plane spacing in steps; every gap must be the same."""
    gaps = {b["z_steps"] - a["z_steps"] for a, b in zip(rows, rows[1:])}
    if len(gaps) != 1:
        raise M6Error(f"stack {stack_id(rows[0])}: planes are not evenly spaced ({sorted(gaps)})")
    return gaps.pop()


def choose_stacks(stacks, seed=STACK_SEED):
    """The 20 test stacks: zea/8, USAF/11, then 18 blood tiles drawn with the seed.

    The blood tiles are sorted by name, then random.Random(seed).sample draws 18 of them; the
    drawn ones are listed in name order."""
    for s in FIXED_STACKS:
        if s not in stacks:
            raise M6Error(f"index.txt has no stack {s}")
    blood = sorted(s for s in stacks if s.startswith(BLOOD + "/"))
    if len(blood) < N_BLOOD:
        raise M6Error(f"index.txt has {len(blood)} blood tiles, fewer than {N_BLOOD}")
    return FIXED_STACKS + sorted(random.Random(seed).sample(blood, N_BLOOD))


def read_frame(frames_dir, row):
    """One plane as a 2-D uint8 array."""
    path = Path(frames_dir) / row["file"]
    try:
        data = np.fromfile(path, dtype=np.uint8)
    except OSError as e:
        raise M6Error(f"cannot read {path}: {e}") from None
    if data.size != row["width"] * row["height"]:
        raise M6Error(f"{path}: {data.size} bytes, expected {row['width'] * row['height']}")
    return data.reshape(row["height"], row["width"])


# ================================================================ picks

PICKS_COLUMNS = ["stack", "sharpest_plane_z_steps", "notes"]


def read_picks(path, chosen, stacks):
    """{stack id: z_steps} from the by-eye picks file. Raises PicksError (nothing written) if the file
    is missing, has fewer than the 20 chosen stacks, or names a z that is not a plane of that
    stack; also for unknown or repeated stacks and bad lines."""
    path = Path(path)
    if not path.is_file():
        raise PicksError(f"picks file {path} is missing; it is committed as "
                         f"docs/notes/by-eye-picks.csv (template: make m6-sheets)")
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as e:
        raise PicksError(f"cannot read picks file {path}: {e}") from None
    body = [l for l in lines if l.strip() and not l.startswith("#")]
    if not body or [c.strip() for c in body[0].split(",")][:2] != PICKS_COLUMNS[:2]:
        raise PicksError(f"picks file {path}: the first line must be the columns "
                         f"{','.join(PICKS_COLUMNS)}")
    picks = {}
    for line in body[1:]:
        f = [c.strip() for c in line.split(",", 2)]
        if len(f) < 2:
            raise PicksError(f"picks file {path}: line {line!r} has fewer than 2 fields")
        sid, ztext = f[0], f[1]
        if sid not in chosen:
            raise PicksError(f"picks file {path}: {sid!r} is not one of the 20 test stacks")
        if sid in picks:
            raise PicksError(f"picks file {path}: {sid} has two rows")
        if ztext == "":
            continue          # an empty row from the template counts as missing
        try:
            z = int(ztext)
        except ValueError:
            raise PicksError(f"picks file {path}: {sid}: z {ztext!r} is not a whole number "
                             f"of steps") from None
        if z not in {r["z_steps"] for r in stacks[sid]}:
            raise PicksError(f"picks file {path}: {sid}: z {z} is not a plane of that stack")
        picks[sid] = z
    missing = [s for s in chosen if s not in picks]
    if missing:
        raise PicksError(f"picks file {path} has {len(picks)} of the {len(chosen)} stacks; "
                         f"missing {len(missing)}, first {missing[0]}")
    return picks


# ================================================================ metrics

def jpeg_size(frame, quality=JPEG_QUALITY):
    """Size in bytes of the grey frame encoded as a JPEG by Pillow, in memory (JPEG_LABEL)."""
    buf = io.BytesIO()
    Image.fromarray(np.ascontiguousarray(frame, dtype=np.uint8), mode="L").save(
        buf, "JPEG", quality=quality)
    return float(buf.tell())


def score_all(lib, frame):
    """{metric: score} for the five metrics."""
    out = {m: lib.score(m, frame) for m in C_METRICS}
    out["jpeg_size"] = jpeg_size(frame)
    return out


def sharpest_index(scores):
    """Index of the highest score; on a tie the lowest index (lowest z)."""
    best = max(scores)
    return scores.index(best)


# ================================================================ Sun et al.'s criteria

def scaled(scores):
    """n = (s - min) / (max - min); all zeros for a flat curve (see the module docstring)."""
    lo, hi = min(scores), max(scores)
    if hi == lo:
        return [0.0] * len(scores)
    return [(s - lo) / (hi - lo) for s in scores]


def local_minima_around(scores, best):
    """(left index, right index) of the local minima either side of the sharpest frame."""
    i = best
    while i > 0 and scores[i - 1] <= scores[i]:
        i -= 1
    j = best
    while j < len(scores) - 1 and scores[j + 1] <= scores[j]:
        j += 1
    return i, j


def count_false_maxima(scores, best):
    """Maxima other than the one holding the sharpest frame (runs of equal scores merged)."""
    runs = []                     # (value, first index, last index)
    for i, s in enumerate(scores):
        if runs and runs[-1][0] == s:
            runs[-1] = (s, runs[-1][1], i)
        else:
            runs.append((s, i, i))
    if len(runs) < 2:
        return 0
    n = 0
    for k, (v, a, b) in enumerate(runs):
        left_ok = k == 0 or runs[k - 1][0] < v
        right_ok = k == len(runs) - 1 or runs[k + 1][0] < v
        if left_ok and right_ok and not (a <= best <= b):
            n += 1
    return n


def half_width(pos, n, best):
    """Width of the scaled curve n at 0.5 around the sharpest frame (positions pos)."""
    if n[best] == 0.0:            # a flat curve: n is 0 everywhere
        return pos[-1] - pos[0]
    left = pos[0]
    for i in range(best - 1, -1, -1):
        if n[i] < 0.5:
            left = pos[i] + (0.5 - n[i]) / (n[i + 1] - n[i]) * (pos[i + 1] - pos[i])
            break
    right = pos[-1]
    for i in range(best + 1, len(n)):
        if n[i] < 0.5:
            right = pos[i - 1] + (n[i - 1] - 0.5) / (n[i - 1] - n[i]) * (pos[i] - pos[i - 1])
            break
    return right - left


def noise_level(n, best):
    """Sum of squared [-1, 2, -1] second differences of n over inner frames, peak left out."""
    total = 0.0
    for i in range(1, len(n) - 1):
        if i == best:
            continue
        d = -n[i - 1] + 2.0 * n[i] - n[i + 1]
        total += d * d
    return total


def criteria(pos, scores, pick_pos):
    """Sun et al.'s five criteria for one focus curve.

    pos: each frame's z in planes (increasing); scores: the metric's scores, same order;
    pick_pos: the by-eye pick in planes. Returns a dict (all distances in planes)."""
    if len(pos) != len(scores) or len(pos) < 3:
        raise M6Error("criteria: need at least 3 frames, one score each")
    best = sharpest_index(list(scores))
    lo, hi = local_minima_around(scores, best)
    n = scaled(scores)
    return {
        "best": best,
        "accuracy": abs(pos[best] - pick_pos),
        "range": pos[hi] - pos[lo],
        "false_maxima": count_false_maxima(list(scores), best),
        "width": half_width(pos, n, best),
        "noise_level": noise_level(n, best),
    }


# ================================================================ synthetic conditions

def round_half_up(x):
    return np.floor(np.asarray(x, dtype=np.float64) + 0.5)


def dimmed(frame):
    return np.clip(round_half_up(frame.astype(np.float64) * DIM_FACTOR), 0, 255).astype(np.uint8)


def noisy(frame, stack_no, plane_no):
    rng = np.random.default_rng([NOISE_SEED, stack_no, plane_no])
    v = frame.astype(np.float64) + rng.normal(0.0, NOISE_SIGMA, frame.shape)
    return np.clip(round_half_up(v), 0, 255).astype(np.uint8)


def dark_frame_plan(stack_no, n_planes):
    """(source plane index, gap index g: inserted between planes g and g+1) for one stack."""
    rng = np.random.default_rng([DARK_SEED, stack_no])
    src = int(rng.integers(n_planes))
    gap = int(rng.integers(n_planes - 1))
    return src, gap


def dark_frame(frame, stack_no):
    """A near-black copy of frame: scaled to mean DARK_MEAN, plus noise of sigma DARK_SIGMA."""
    rng = np.random.default_rng([DARK_SEED, stack_no, 1])
    f = frame.astype(np.float64)
    m = f.mean()
    scale = DARK_MEAN / m if m > 0 else 0.0
    v = f * scale + rng.normal(0.0, DARK_SIGMA, frame.shape)
    if m == 0:
        v = v + DARK_MEAN
    return np.clip(round_half_up(v), 0, 255).astype(np.uint8)


# ================================================================ the rule

def read_rule_timings(path):
    """The four timings stored in an m6-rule.md (the RULE_TIMINGS_PREFIX line), as
    {C metric: ms}. Raises M6Error if the file or the line is missing or incomplete."""
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError as e:
        raise M6Error(f"cannot read the rule timings file {path}: {e}") from e
    for line in text.splitlines():
        if line.startswith(RULE_TIMINGS_PREFIX):
            got = dict(re.findall(r"(\w+)=([0-9.eE+-]+)", line[len(RULE_TIMINGS_PREFIX):]))
            try:
                ms = {m: float(got[m]) for m in C_METRICS}
            except (KeyError, ValueError) as e:
                raise M6Error(f"{path}: the rule timings line lacks a valid {e}") from e
            if any(not np.isfinite(v) or v <= 0 for v in ms.values()):
                raise M6Error(f"{path}: a rule timing is not a positive number")
            return ms
    raise M6Error(f"{path} has no line starting \"{RULE_TIMINGS_PREFIX}\"")


def apply_rule(errors, fooled, time_ms, n_stacks):
    """The rule of docs/notes/decisions.md ("The loop's metric is chosen by the offline test").

    errors:  {C metric: [accuracy in planes per stack, same stack order for every metric]}
    fooled:  {C metric: number of times fooled over all stacks and synthetic conditions}
    time_ms: {C metric: median host ms per frame}
    Returns (rows, winner, note): rows is a list of dicts, one per challenger, with each test's
    numbers and pass/fail; winner the loop metric's name; note says how it was reached.
    Test 1: closer to the pick on more stacks than Brenner is, ties counting for Brenner:
            closer > n_stacks - closer.
    Test 2: fooled no more often than Brenner.
    Test 3: host time per frame at most RULE_TIME_FACTOR x Brenner's."""
    rows = []
    for m in C_METRICS:
        if m == "brenner":
            continue
        closer = sum(1 for e, b in zip(errors[m], errors["brenner"]) if e < b)
        not_closer = n_stacks - closer
        t1 = closer > not_closer
        t2 = fooled[m] <= fooled["brenner"]
        ratio = time_ms[m] / time_ms["brenner"] if time_ms["brenner"] > 0 else float("inf")
        t3 = ratio <= RULE_TIME_FACTOR
        rows.append({"metric": m, "closer": closer, "brenner_or_tie": not_closer, "test1": t1,
                     "fooled": fooled[m], "fooled_brenner": fooled["brenner"], "test2": t2,
                     "time_ms": time_ms[m], "time_brenner": time_ms["brenner"],
                     "time_ratio": ratio, "test3": t3, "passes": t1 and t2 and t3})
    passing = [r for r in rows if r["passes"]]
    if not passing:
        return rows, "brenner", "no other C metric passes all three tests, so Brenner stays"
    top = max(r["closer"] for r in passing)
    best = [r["metric"] for r in passing if r["closer"] == top]
    if len(best) == 1:
        if len(passing) == 1:
            return rows, best[0], f"{best[0]} is the only metric that passes all three tests"
        return rows, best[0], (f"{len(passing)} metrics pass; {best[0]} is closer to the pick "
                               f"on more stacks ({top})")
    return rows, "undecided", ("tie: " + " and ".join(best) + f" pass and are each closer on "
                               f"{top} stacks; the rule does not settle it; it is left to a decision")


# ================================================================ reference focus

def nearest_plane(z_steps_list, target):
    """The plane z nearest target; on a tie the lower one."""
    return min(sorted(z_steps_list), key=lambda z: (abs(z - target), z))


def consensus_z(best_z):
    """Median of the four C metrics' sharpest-plane z values (steps)."""
    return statistics.median(best_z)


# ================================================================ helpers

def git(*args):
    r = subprocess.run(["git", *args], cwd=REPO, capture_output=True, text=True)
    return r.returncode, r.stdout.strip()


def head_commit():
    rc, sha = git("rev-parse", "HEAD")
    if rc != 0 or not re.fullmatch(r"[0-9a-f]{40}", sha):
        raise M6Error("cannot read the git commit (git rev-parse HEAD)")
    rc, st = git("status", "--porcelain")
    return sha, (rc == 0 and st == "")


def picks_hash(path):
    rc, h = git("hash-object", str(path))
    return h if rc == 0 else "unknown"


def picks_committed(path):
    """True if the picks file is tracked by git and unchanged from HEAD."""
    rc, _ = git("ls-files", "--error-unmatch", str(path))
    if rc != 0:
        return False
    rc, _ = git("diff", "--quiet", "HEAD", "--", str(path))
    return rc == 0


def cpu_model():
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return "unknown"


def fmt(x, nd=4):
    return f"{x:.{nd}f}"


def library_versions():
    """Python, numpy, Pillow and Pillow's libjpeg versions: the JPEG sizes and the seeded noise
    (numpy's Generator.normal) can change between versions, so every output records them."""
    import PIL
    try:
        from PIL import features
        jpeg = features.version("jpg") or "unknown"
    except Exception:              # older Pillow without features.version
        jpeg = "unknown"
    return (f"versions: python {platform.python_version()}, numpy {np.__version__}, "
            f"Pillow {PIL.__version__}, Pillow libjpeg {jpeg}")


def header_lines(info):
    """The shared header (without comment markers)."""
    return [
        f"git_commit: {info['commit']}",
        f"seeds: stacks={STACK_SEED} noise={NOISE_SEED} dark_frame={DARK_SEED}",
        f"jpeg_quality: {JPEG_QUALITY} (source: {JPEG_QUALITY_SOURCE})",
        JPEG_LABEL,
        f"picks_file: {info['picks_path']} git_hash {info['picks_hash']}",
        f"frames: {info['frames']}",
        f"libfocus: build/libfocus.so built from lib/focus/focus.c",
        library_versions(),
        f"synthetic: dimmed x{DIM_FACTOR} (ASSUMPTION); noisy sigma {NOISE_SIGMA} (ASSUMPTION); "
        f"dark_frame mean {DARK_MEAN} sigma {DARK_SIGMA} (ASSUMPTION). " + SYNTHETIC_LABEL,
    ]


def csv_text(title, info, columns, rows, extra=()):
    out = [f"# {title}"] + [f"# {l}" for l in header_lines(info)] + [f"# {l}" for l in extra]
    out.append(",".join(columns))
    for r in rows:
        out.append(",".join(str(r[c]) for c in columns))
    return "\n".join(out) + "\n"


def md_header(title, info):
    return [f"# {title}", ""] + [f"- {l}" for l in header_lines(info)] + [""]


# ================================================================ the measurement

def run(frames, picks_path, results_mode=False, lib=None, log=print, rule_timings_from=None):
    """Does the whole measurement in memory. Returns ({file name: text}, [failed checks], rule
    line). Raises PicksError or M6Error before any work if the input is unusable.
    rule_timings_from: an m6-rule.md whose stored timings the rule's time test uses instead of
    this run's (make m6-check); never with results_mode."""
    if rule_timings_from is not None and results_mode:
        raise M6Error("--rule-timings-from is for checking a rerun only, not with --results")
    stored_ms = read_rule_timings(rule_timings_from) if rule_timings_from is not None else None
    um_per_step, stacks = read_index(frames)
    chosen = choose_stacks(stacks)
    picks = read_picks(picks_path, chosen, stacks)        # refuses before any scoring
    lib = lib or focuslib.FocusLib()
    params = lib.default_params()
    sha, clean = head_commit()
    failed = []
    if results_mode:
        if not clean:
            failed.append("the worktree is not clean (results must come from a commit)")
        if not picks_committed(picks_path):
            failed.append(f"{picks_path} is not committed unchanged")
    pp = Path(picks_path).resolve()
    shown = pp.relative_to(REPO).as_posix() if pp.is_relative_to(REPO) else str(pp)
    info = {"commit": sha if clean else sha + "-dirty", "picks_path": shown,
            "picks_hash": picks_hash(picks_path), "frames": "index.txt of the --frames folder"}

    # ---- scoring, criteria, robustness on the 20 stacks
    offline_rows = []
    fooled = {m: 0 for m in METRICS}
    fooled_by_cond = {(m, c): 0 for m in METRICS for c in CONDITIONS[1:]}
    acc_err = {m: [] for m in METRICS}
    original = {}                     # stack -> {metric: [scores]}
    fit_rows = []
    for k, sid in enumerate(chosen):
        rows = stacks[sid]
        sp = spacing_steps(rows)
        um_plane = sp * um_per_step
        pos = [r["z_steps"] / sp for r in rows]
        pick_pos = picks[sid] / sp
        frames_list = [read_frame(frames, r) for r in rows]
        log(f"m6: stack {k + 1}/{len(chosen)} {sid} ({len(rows)} planes)")
        src, gap = dark_frame_plan(k, len(rows))
        dark = dark_frame(frames_list[src], k)
        dmean, _, dacc = lib.guard(dark, params)
        if dacc or dmean >= params.dark_mean_min:
            failed.append(f"{sid}: the inserted dark frame (mean {dmean:.2f}) passes the guard")
        cond_scores = {}
        cond_pos = {}
        for cond in CONDITIONS:
            if cond == "original":
                fl, ps = frames_list, pos
            elif cond == "dimmed":
                fl, ps = [dimmed(f) for f in frames_list], pos
            elif cond == "noisy":
                fl, ps = [noisy(f, k, i) for i, f in enumerate(frames_list)], pos
            else:
                fl = frames_list[:gap + 1] + [dark] + frames_list[gap + 1:]
                ps = pos[:gap + 1] + [(pos[gap] + pos[gap + 1]) / 2.0] + pos[gap + 1:]
            sc = {m: [] for m in METRICS}
            for f in fl:
                for m, v in score_all(lib, f).items():
                    if not np.isfinite(v) or v < 0:
                        failed.append(f"{sid} {cond}: {m} gave {v}")
                    sc[m].append(v)
            cond_scores[cond], cond_pos[cond] = sc, ps
        original[sid] = cond_scores["original"]
        for m in METRICS:
            orig_best = sharpest_index(cond_scores["original"][m])
            for cond in CONDITIONS:
                ps, sc = cond_pos[cond], cond_scores[cond][m]
                c = criteria(ps, sc, pick_pos)
                if cond == "original":
                    fool = ""
                    acc_err[m].append(c["accuracy"])
                elif cond == "dark_frame":
                    fool = 1 if c["best"] == gap + 1 else 0
                else:
                    fool = 1 if c["best"] != orig_best else 0
                if fool == 1:
                    fooled[m] += 1
                    fooled_by_cond[(m, cond)] += 1
                offline_rows.append({
                    "stack": sid, "metric": m, "condition": cond,
                    "synthetic": "no" if cond == "original" else "SYNTHETIC",
                    "frames": len(ps), "sharpest_z_steps": fmt(ps[c["best"]] * sp, 1),
                    "pick_z_steps": picks[sid],
                    "accuracy_planes": fmt(c["accuracy"]),
                    "accuracy_um": fmt(c["accuracy"] * um_plane),
                    "range_planes": fmt(c["range"]), "range_um": fmt(c["range"] * um_plane),
                    "false_maxima": c["false_maxima"],
                    "width_planes": fmt(c["width"]), "width_um": fmt(c["width"] * um_plane),
                    "noise_level": f"{c['noise_level']:.6g}", "fooled": fool,
                })
        # ---- peak fit on the real stack, each C metric
        acc = [lib.guard(f, params)[2] for f in frames_list]
        z_um = [r["z_steps"] * um_per_step for r in rows]
        pick_um = picks[sid] * um_per_step
        pick_at_end = picks[sid] in (rows[0]["z_steps"], rows[-1]["z_steps"])
        for m in C_METRICS:
            res = lib.fit(z_um, cond_scores["original"][m], acc, params)
            ok = res["status"] == "ok"
            fit_rows.append({
                "stack": sid, "metric": m, "status": res["status"], "reason": res["reason"],
                "rejected": res["n_rejected"], "n_fit": res["n_fit"],
                "best_z_steps": rows[res["best"]]["z_steps"] if res["best"] >= 0 else "",
                "peak_z_um": fmt(res["peak_z"]) if ok else "",
                "pick_z_um": fmt(pick_um),
                "peak_minus_pick_planes": fmt((res["peak_z"] - pick_um) / um_plane) if ok else "",
                "pick_at_end": "yes" if pick_at_end else "no",
                "for_review": "yes" if (not ok and not pick_at_end) else "no",
            })

    # ---- guard on every plane of index.txt, host timing, consensus for blood tiles
    guard_rows = []
    timings = {m: [] for m in C_METRICS}
    blood_best = {}
    out_d = ctypes.c_double()
    n_timed = 0
    for sid in sorted(stacks):
        rows = stacks[sid]
        rejected = []
        best_scores = {m: [] for m in C_METRICS}
        for r in rows:
            f = np.ascontiguousarray(read_frame(frames, r))
            mean, bright, accepted = lib.guard(f, params)
            if not accepted:
                rejected.append((r, mean, bright))
            for i, m in enumerate(C_METRICS):
                t0 = time.perf_counter_ns()
                rc = lib.score_ptr(i, f, out_d)
                t1 = time.perf_counter_ns()
                if rc != focuslib.FOCUS_OK:
                    failed.append(f"{sid} plane {r['plane']}: {m} returned {rc}")
                timings[m].append((t1 - t0) / 1e6)
                best_scores[m].append(out_d.value)
            n_timed += 1
        r0 = rows[0]
        guard_rows.append({"row": "stack", "stack": r0["stack"], "tile_x": r0["tile_x"],
                           "tile_y": r0["tile_y"], "plane": "", "z_steps": "",
                           "planes": len(rows), "rejected": len(rejected), "mean": "",
                           "bright_level": ""})
        for r, mean, bright in rejected:
            guard_rows.append({"row": "rejected", "stack": r["stack"], "tile_x": r["tile_x"],
                               "tile_y": r["tile_y"], "plane": r["plane"],
                               "z_steps": r["z_steps"], "planes": "", "rejected": "",
                               "mean": fmt(mean, 2), "bright_level": bright})
        if sid.startswith(BLOOD + "/"):
            blood_best[sid] = [rows[sharpest_index(best_scores[m])]["z_steps"] for m in C_METRICS]
    if n_timed < MIN_TIMED_FRAMES:
        failed.append(f"host timing over {n_timed} frames, fewer than {MIN_TIMED_FRAMES}")
    time_ms = {m: statistics.median(timings[m]) for m in C_METRICS}

    # ---- reference focus, one row per stack of index.txt
    ref_rows = []
    for sid in sorted(stacks, key=lambda s: (s not in FIXED_STACKS, s)):
        rows = stacks[sid]
        zs = [r["z_steps"] for r in rows]
        if sid in FIXED_STACKS:
            z, rule = picks[sid], "by_eye_pick"
        else:
            z, rule = nearest_plane(zs, consensus_z(blood_best[sid])), "four_metric_consensus"
        row = next((r for r in rows if r["z_steps"] == z), None)
        if row is None:
            failed.append(f"reference focus for {sid}: z {z} is not a plane")
            continue
        ref_rows.append({"stack": row["stack"], "tile_x": row["tile_x"], "tile_y": row["tile_y"],
                         "z_um": row["z_um_text"], "rule": rule})
    if len(ref_rows) != len(stacks):
        failed.append(f"reference focus has {len(ref_rows)} rows for {len(stacks)} stacks")

    # ---- the rule
    rule_ms = stored_ms if stored_ms is not None else time_ms
    rule_rows, winner, note = apply_rule(acc_err, fooled, rule_ms, len(chosen))
    rule_line = f"Loop metric by the rule: {winner}"
    rule_ms_source = (f"read from {rule_timings_from}" if stored_ms is not None
                      else "measured on this run")

    files = render(info, chosen, offline_rows, fooled_by_cond, fooled, time_ms, n_timed,
                   rule_rows, rule_line, note, guard_rows, fit_rows, ref_rows,
                   rule_ms, rule_ms_source)
    return files, failed, rule_line


def render(info, chosen, offline_rows, fooled_by_cond, fooled, time_ms, n_timed, rule_rows,
           rule_line, note, guard_rows, fit_rows, ref_rows, rule_ms, rule_ms_source):
    files = {}
    cpu = cpu_model()
    title = "ClearSweep measurement 6, offline half"
    files["m6-offline.csv"] = csv_text(
        f"{title}: Sun et al. criteria per stack, metric and condition, written by "
        f"tools/m6_offline.py", info,
        ["stack", "metric", "condition", "synthetic", "frames", "sharpest_z_steps",
         "pick_z_steps", "accuracy_planes", "accuracy_um", "range_planes", "range_um",
         "false_maxima", "width_planes", "width_um", "noise_level", "fooled"],
        offline_rows,
        extra=[f"criteria: {CRITERIA_SOURCE}",
               "fooled: dimmed/noisy: sharpest frame differs from the original stack's "
               "(ASSUMPTION); dark_frame: the inserted near-black frame is picked as sharpest"])

    # ---- m6-offline.md: one table per criterion (mean over the stacks, as Sun et al. average
    # over image sets), plus fooled counts and host timing
    md = md_header(f"{title}: summary", info)
    md += [f"Stacks: {len(chosen)} ({', '.join(chosen)}). Criteria: {CRITERIA_SOURCE}.",
           "Each cell is the mean over the stacks. Conditions other than `original` are "
           "SYNTHETIC. jpeg_size is an approximation of OpenFlexure's colour hardware encoder; "
           "computed on grey frames.", ""]
    crit = [("accuracy_planes", "Accuracy (planes from the by-eye pick; lower is better)"),
            ("accuracy_um", "Accuracy (um from the by-eye pick)"),
            ("range_planes", "Range (planes between the local minima; higher is better)"),
            ("false_maxima", "Number of false maxima (lower is better)"),
            ("width_planes", "Width at 50 % (planes; lower is better)"),
            ("noise_level", "Noise level (lower is better)")]
    for key, head in crit:
        md += [f"## {head}", "", "| metric | " + " | ".join(CONDITIONS) + " |",
               "| --- |" + " --- |" * len(CONDITIONS)]
        for m in METRICS:
            cells = []
            for cond in CONDITIONS:
                vals = [float(r[key]) for r in offline_rows
                        if r["metric"] == m and r["condition"] == cond]
                cells.append(f"{statistics.mean(vals):.4g}")
            md.append(f"| {m} | " + " | ".join(cells) + " |")
        md.append("")
    md += ["## Fooled (SYNTHETIC; stacks out of " + str(len(chosen)) + ")", "",
           "| metric | dimmed | noisy | dark_frame | total |", "| --- | --- | --- | --- | --- |"]
    for m in METRICS:
        md.append(f"| {m} | " + " | ".join(str(fooled_by_cond[(m, c)]) for c in CONDITIONS[1:])
                  + f" | {fooled[m]} |")
    md += ["", f"## Host timing, not QNX", "",
           f"Median ms per frame through build/libfocus.so over {n_timed} frames (every frame of "
           f"index.txt). {TIMING_MARK}", f"CPU: {cpu} {TIMING_MARK}", "",
           "| metric | median ms per frame |", "| --- | --- |"]
    for m in C_METRICS:
        md.append(f"| {m} | {time_ms[m]:.4f} {TIMING_MARK} |")
    for_review = [r for r in fit_rows if r["for_review"] == "yes"]
    n_rej = sum(r["rejected"] for r in guard_rows if r["row"] == "stack")
    md += ["", "## For review", "",
           f"- Dark-frame guard: {n_rej} planes of index.txt rejected (listed in m6-guard.csv "
           f"with mean and brightest-1 % level).",
           f"- Peak fit: {len(for_review)} stack and metric pairs with EDGE or LOW_SIGNAL whose "
           f"by-eye pick is not an end plane (m6-fit.csv, for_review = yes)."]
    files["m6-offline.md"] = "\n".join(md) + "\n"

    # ---- m6-rule.md
    rd = md_header(f"{title}: the loop metric rule", info)
    rd += ["Rule: docs/notes/decisions.md, \"The loop's metric is chosen by the offline test\". "
           "Another C metric replaces Brenner only if it passes all three tests. JPEG size "
           "cannot win (no C version).", ""]
    for r in rule_rows:
        pf = lambda b: "PASS" if b else "FAIL"  # noqa: E731
        rd += [f"## {r['metric']}", "",
               f"- Test 1, closer to the by-eye pick: closer than Brenner on {r['closer']} "
               f"stacks; Brenner closer or tied on {r['brenner_or_tie']}: {pf(r['test1'])}",
               f"- Test 2, fooled (near-black, dimmed, noisy; SYNTHETIC): {r['fooled']} times; "
               f"Brenner {r['fooled_brenner']}: {pf(r['test2'])}",
               f"- Test 3, host time per frame: {r['time_ms']:.4f} ms; Brenner "
               f"{r['time_brenner']:.4f} ms; ratio {r['time_ratio']:.3f} (limit "
               f"{RULE_TIME_FACTOR:g}): {pf(r['test3'])} {TIMING_MARK}",
               f"- All three: {pf(r['passes'])}", ""]
    rd += [f"Host CPU: {cpu} {TIMING_MARK}", "",
           RULE_TIMINGS_PREFIX + " " + " ".join(f"{m}={rule_ms[m]!r}" for m in C_METRICS)
           + f" ({rule_ms_source}) {TIMING_MARK}", "",
           f"Reached: {note}.", "", rule_line]
    files["m6-rule.md"] = "\n".join(rd) + "\n"

    files["m6-guard.csv"] = csv_text(
        f"{title}: dark-frame guard (focus_params defaults) on every plane of index.txt, "
        f"written by tools/m6_offline.py", info,
        ["row", "stack", "tile_x", "tile_y", "plane", "z_steps", "planes", "rejected", "mean",
         "bright_level"], guard_rows,
        extra=["rows: 'stack' = one per stack (planes, rejected); 'rejected' = one per rejected "
               "plane (mean grey level, brightest-1 % level)"])
    files["m6-fit.csv"] = csv_text(
        f"{title}: peak fit (focus_params defaults) on the 20 stacks, written by "
        f"tools/m6_offline.py", info,
        ["stack", "metric", "status", "reason", "rejected", "n_fit", "best_z_steps", "peak_z_um",
         "pick_z_um", "peak_minus_pick_planes", "pick_at_end", "for_review"], fit_rows,
        extra=["for_review: yes when the status is not ok and the by-eye pick is not an end plane"])
    files["reference-focus.csv"] = csv_text(
        f"{title}: reference focus per stack (docs/notes/decisions.md, \"Reference focus for the "
        f"analysis\"), written by tools/m6_offline.py; read by tools/analyse.py", info,
        ["stack", "tile_x", "tile_y", "z_um", "rule"], ref_rows,
        extra=["rule: by_eye_pick = the by-eye pick (zea/8, USAF/11); four_metric_consensus = "
               "median of the four C metrics' sharpest-plane z, rounded to the nearest plane "
               "(lower on a tie)"])
    return files


OUTPUT_FILES = ["m6-offline.csv", "m6-offline.md", "m6-rule.md", "m6-guard.csv", "m6-fit.csv",
                "reference-focus.csv"]


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("--frames", required=True, help="folder with index.txt (tools/convert.py)")
    ap.add_argument("--picks", default=str(DEFAULT_PICKS), help="the by-eye picks CSV")
    ap.add_argument("--out", default=str(DEFAULT_OUT), help="output folder (default build/m6)")
    ap.add_argument("--results", action="store_true",
                    help="results mode: refuse unless the worktree is clean and the picks "
                         "file committed")
    ap.add_argument("--rule-timings-from", metavar="M6_RULE_MD",
                    help="apply the rule's time test to the timings stored in this m6-rule.md "
                         "instead of this run's (make m6-check)")
    a = ap.parse_args(argv)
    try:
        files, failed, rule_line = run(a.frames, a.picks, results_mode=a.results,
                                       rule_timings_from=a.rule_timings_from)
    except PicksError as e:
        print(f"m6_offline: refused, nothing written: {e}", file=sys.stderr)
        return 1
    except (M6Error, focuslib.FocusError) as e:
        print(f"m6_offline: stopped, nothing written: {e}", file=sys.stderr)
        return 1
    if failed:
        for f in failed:
            print(f"m6_offline: check failed: {f}", file=sys.stderr)
        print(f"m6_offline: {len(failed)} checks failed; nothing written", file=sys.stderr)
        return 1
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    for name in OUTPUT_FILES:
        (out / name).write_text(files[name], encoding="utf-8")
    print(rule_line)
    print(f"m6_offline: 0 checks failed; wrote {len(OUTPUT_FILES)} files to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
