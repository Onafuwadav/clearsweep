#!/usr/bin/env python3
# Committed results -> the README's results block, written between its two markers or checked there.
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402  (tools/ is not a package)
import analyse
# noqa: E402
import bench_summary
# noqa: E402
import check_results
# noqa: E402
import focusd_time_summary
# noqa: E402
import m6_qnx_summary

DESCRIPTION = "Build the README's results block from the committed results, write it, or check it."

START = "<!-- results:start -->"
END = "<!-- results:end -->"
ANALYSIS = "results/analysis"
PLOTS = "docs/images/results"
METHOD_NAMES = {"clearsweep": "ClearSweep", "flowb": "Flow B",
                "flowb_ramps": "Flow B with ramps dropped", "stopgo": "stop-and-go"}
FAULT_NAMES = {"crash": "a crash", "hang_before": "a hang before receive",
               "hang_holding": "a hang while holding a request"}
M3_LOADS = ["0.5", "1", "2", "4"]
METRIC_NAMES = {"brenner": "Brenner", "tenengrad": "Tenengrad", "normvar": "normalised variance",
                "laplacian": "OpenFlexure's Laplacian"}


# Missing or unreadable input, or bad README markers; main prints it and exits 1.
class ReadmeError(Exception):
    pass


# A text file's contents; ReadmeError naming the file if it cannot be read.
def read(path):
    try:
        return Path(path).read_text(encoding="utf-8")
    except OSError as e:
        raise ReadmeError(f"cannot read {path}: {e.strerror}") from None


# ---------------------------------------------------------------- inputs

# summary.csv text -> ({(measurement, condition): {statistic: value text}} for pooled rows,
# {(measurement, condition, seed): {statistic: value text}} for stopped-scan rows).
def read_summary(text):
    pooled, stopped = {}, {}
    lines = [ln for ln in text.splitlines() if ln and not ln.startswith("#")]
    cols = lines[0].split(",")
    for ln in lines[1:]:
        r = dict(zip(cols, ln.split(",")))
        cond = r["condition"].replace(";", ",")
        if r["repeat_seed"] == "all":
            pooled.setdefault((r["measurement"], cond), {})[r["statistic"]] = r["value"]
        elif r["statistic"].startswith("stopped_"):
            key = (r["measurement"], cond, r["repeat_seed"])
            stopped.setdefault(key, {})[r["statistic"][len("stopped_"):]] = r["value"]
    return pooled, stopped


# claims.md text -> {measurement: [claim paragraphs]}.
def read_claims(text):
    out = {}
    for ln in text.splitlines():
        m = re.match(r"^\*\*Claim \((m[2-5])\):", ln)
        if m:
            out.setdefault(m.group(1), []).append(ln)
    return out


# tables.md text, heading start -> the GitHub anchor of the first "## " heading starting so.
def anchor(tables, start):
    for ln in tables.splitlines():
        if ln.startswith("## " + start):
            return "#" + re.sub(r"[^\w\- ]", "", ln[3:].strip().lower()).replace(" ", "-")
    raise ReadmeError(f"{ANALYSIS}/tables.md has no heading starting '{start}'")


# A folder's CSVs of one format, every one checked -> [(file name, text)]; ReadmeError if none
# or any fails its check.
def checked_csvs(folder, fmt):
    formats = check_results.load_formats()
    out, problems = [], []
    for path in sorted(Path(folder).glob("*.csv")):
        text = read(path)
        got, probs = check_results.check_text(text, formats)
        if got != fmt:
            continue
        problems += [f"{path.name}: {msg}" for _, msg in probs]
        out.append((path.name, text))
    if problems:
        raise ReadmeError(f"{len(problems)} problems in {folder}: " + "; ".join(problems))
    if not out:
        raise ReadmeError(f"no {fmt} CSV in {folder}")
    return out


# CSV texts -> their git_commit stamps, sorted and joined.
def commits_of(texts):
    found = set()
    for text in texts:
        for ln in text.split("\n")[:5]:
            if ln.startswith("# git_commit: "):
                found.add(ln[len("# git_commit: "):])
    return ", ".join(f"`{c}`" for c in sorted(found))


# MANIFEST.txt text -> {key: value} of its "key: value" header lines.
def read_manifest(text):
    out = {}
    for ln in text.splitlines():
        if ": " in ln and not ln.startswith("#") and "  " not in ln:
            k, v = ln.split(": ", 1)
            out[k] = v
    return out


# ---------------------------------------------------------------- block pieces

# Column titles, rows of cells -> markdown table lines.
def md_table(head, rows):
    return (["| " + " | ".join(head) + " |", "|" + " --- |" * len(head)]
            + ["| " + " | ".join(str(c) for c in r) + " |" for r in rows])


# pooled rows, measurement, condition -> the statistic's text; ReadmeError if absent.
def stat(pooled, m, cond, name):
    try:
        v = pooled[(m, cond)][name]
    except KeyError:
        raise ReadmeError(f"{ANALYSIS}/summary.csv has no pooled {name} for {m} '{cond}'") from None
    return v if v != "" else "–"


# The pooled conditions of one measurement, in summary.csv's order.
def conds_of(pooled, m):
    return [c for (mm, c) in pooled if mm == m]


# The one condition of m whose label starts with prefix; ReadmeError unless exactly one.
def one(pooled, m, prefix):
    found = [c for c in conds_of(pooled, m) if c.startswith(prefix)]
    if len(found) != 1:
        raise ReadmeError(f"{ANALYSIS}/summary.csv has {len(found)} {m} conditions starting "
                          f"'{prefix}', not 1")
    return found[0]


# Text items -> one string, commas between them and "and" before the last: "a, b and c".
def joined(items):
    return items[0] if len(items) == 1 else ", ".join(items[:-1]) + " and " + items[-1]


# Two value texts or numbers -> part / total in % with one decimal; "–" if either is empty or
# the total is 0, so an empty value is shown, never computed with.
def share(part, total):
    if "–" in (part, total) or float(total) == 0:
        return "–"
    return f"{float(part) / float(total) * 100:.1f}%"


# Value texts -> their sum as a number, or "–" if any is empty.
def total_of(*values):
    return "–" if "–" in values else sum(float(v) for v in values)


# A value text that a sentence counts with, measurement, condition, statistic -> int; ReadmeError
# naming the statistic if summary.csv left it empty.
def count(v, m, cond, name):
    if v in ("–", ""):
        raise ReadmeError(f"{ANALYSIS}/summary.csv has an empty {name} for {m} '{cond}'")
    return int(float(v))


# A percentage's value text -> one decimal and "%", or "–" if empty.
def pct_text(v):
    return "–" if v == "–" else f"{float(v):.1f}%"


# One collapsed section: the title and summary sentence shown, then the body, links to the full
# tables ([(text, anchor)]) and plots ([(text, file)]), and the claim lines.
def details(title, sentence, body, links, claims):
    out = ["<details>", f"<summary><b>{title}</b>: {sentence}</summary>", ""]
    out += body + [""]
    out += ["Full tables: " + ", ".join(f"[{t}]({ANALYSIS}/tables.md{a})" for t, a in links[0])
            + "." + ("" if not links[1] else " Plots: " + ", ".join(
                f"[{t}]({PLOTS}/{p})" for t, p in links[1]) + "."), ""]
    for c in claims:
        out += [c, ""]
    return out + ["</details>", ""]


# Section 1: the benchmark, m3's wait per capture, its out-of-stack drops and the stopped scans.
def section_priority(pooled, stopped, bench, tables, claims):
    stats = {}
    rows = []
    for name, text in bench:
        s = bench_summary.summarise(text)
        stats[s["inheritance"]] = s
        rows.append([s["inheritance"], s["requests"], s["timeout"],
                     *(bench_summary.fmt_ms(s[k]) for k in ("median", "p95", "p99", "max")),
                     bench_summary.fmt_prios(s["server_prio"])])
    for k in ("on", "off"):
        if k not in stats:
            raise ReadmeError(f"results/bench has no inheritance-{k} CSV")
    on4 = one(pooled, "m3", "inspectd 4 x T, inheritance on")
    off4 = one(pooled, "m3", "inspectd 4 x T, inheritance off")
    n_off, n_stop = stat(pooled, "m3", off4, "repeats"), stat(pooled, "m3", off4, "repeats_stopped")
    sentence = (f"p95 wait per capture {stat(pooled, 'm3', on4, 'wait_p95_ms')} ms with "
                f"inheritance, {stat(pooled, 'm3', off4, 'wait_p95_ms')} ms without, at 4 x T")
    if n_stop != "0":
        which = "all" if n_stop == n_off else f"{n_stop} of"
        sentence += (f"; without inheritance {which} {n_off} scans at 4 x T stopped at the "
                     "camera-fault limit")
    sentence += (f". In the benchmark, p95 wait {bench_summary.fmt_ms(stats['on']['p95'])} ms with "
                 f"inheritance, {bench_summary.fmt_ms(stats['off']['p95'])} ms without.")
    body = ["Priority benchmark (`results/bench/`; percentiles by nearest rank):", ""]
    body += md_table(["Inheritance", "requests", "timeouts", "median wait (ms)", "p95 (ms)",
                      "p99 (ms)", "max (ms)", "server priority:requests"], rows)
    m3 = []
    for c in conds_of(pooled, "m3"):
        if "inheritance" not in c:
            continue
        reps, stp = stat(pooled, "m3", c, "repeats"), stat(pooled, "m3", c, "repeats_stopped")
        m3.append([c, reps, *(stat(pooled, "m3", c, k) for k in (
            "captures", "wait_median_ms", "wait_p95_ms", "wait_p99_ms", "wait_max_ms",
            "missed_per_sweep_mean", "timeouts_per_sweep_mean")),
            f"stopped {stp}/{reps}" if stp != "0" else "–"])
    body += ["", "Measurement 3, focusd's wait per capture under inspectd load, all repeats pooled "
             "(percentiles by numpy's linear method):", ""]
    body += md_table(["Condition", "repeats", "captures", "median wait (ms)", "p95 (ms)",
                      "p99 (ms)", "max (ms)", "mean missed / sweep", "mean timeouts / sweep",
                      "stopped"], m3)
    oos = [[c, stat(pooled, "m3", c, "sweeps"),
            stat(pooled, "m3", c, "sweeps_dropped_from_peak_error_out_of_stack"),
            pct_text(stat(pooled, "m3", c, "sweeps_dropped_from_peak_error_out_of_stack_pct"))]
           for c in conds_of(pooled, "m3") if "inheritance" in c]
    body += ["", "Sweeps left out of peak error because a frame was out of stack (they stay in "
             "every timing statistic):", ""]
    body += md_table(["Condition", "sweeps", "dropped", "share"], oos)
    st_rows = []
    for (m, c, seed), s in sorted(stopped.items(), key=lambda kv: (kv[0][1], int(kv[0][2]))):
        note = analyse.stopped_note({k: count(s.get(k, ""), m, c, f"stopped_{k}")
                                     for k in ("restarts", "ping_missed", "camd_killed")})
        st_rows.append([c, s["repeat"], seed, s["scan_pos"], s["tiles_completed"],
                        f"{s['faults_at_pos']} in {s['faults_at_pos_span_ms']} ms",
                        s["faults_in_scan"], s["ping_missed"], s["restarts"],
                        s["ping_wait_max_ms"], note or "–"])
    if st_rows:
        body += ["", "Stopped scans, kept as data of their config:", ""]
        body += md_table(["Condition", "repeat", "seed", "stopped at scan position",
                          "tiles completed", "camera faults there", "camera faults in the scan",
                          "superd missed pings", "superd restarts",
                          "superd longest ping wait (ms)", "note"], st_rows)
    links = ([("measurement 3", anchor(tables, "Measurement 3: focusd")),
              ("stopped scans", anchor(tables, "Measurement 3: stopped"))],
             [("wait at 2 x T", "m3-wait-histogram-2T.png"),
              ("missed frames against load", "m3-missed-vs-load.png")])
    return details("Priority inheritance", sentence, body, links, claims.get("m3", []))


# Section 2: m2's time to focus and final focus error.
def section_m2(pooled, tables, claims):
    methods = [m for m in METHOD_NAMES if any(
        c.startswith(f"{m}, backlash on") for c in conds_of(pooled, "m2"))]
    on = {m: one(pooled, "m2", f"{m}, backlash on") for m in methods}
    sentence = ("With backlash on, median time to focus "
                + joined([f"{stat(pooled, 'm2', on[m], 'time_to_focus_median_ms')} ms for "
                          f"{METHOD_NAMES[m]}" for m in methods])
                + "; median absolute final focus error "
                + joined([f"{stat(pooled, 'm2', on[m], 'abs_final_focus_error_median_um')} µm"
                          for m in methods]) + ".")
    rows = [[c, *(stat(pooled, "m2", c, k) for k in (
        "sweeps", "sweeps_not_ok", "time_to_focus_median_ms", "time_to_focus_p95_ms",
        "frames_to_focus_median", "abs_final_focus_error_median_um",
        "abs_final_focus_error_p95_um"))] for c in conds_of(pooled, "m2")]
    body = ["All repeats pooled; percentiles by numpy's linear method:", ""]
    body += md_table(["Condition", "sweeps", "not ok", "median time (ms)", "p95 time (ms)",
                      "median frames", "median abs final error (µm)",
                      "p95 abs final error (µm)"], rows)
    links = ([("measurement 2", anchor(tables, "Measurement 2: time"))], [])
    return details("Time to focus and final focus error", sentence, body, links,
                   claims.get("m2", []))


# Section 3: m4's z per frame.
def section_m4(pooled, tables, claims):
    here = {m: one(pooled, "m4", f"{m}, 100 um/s2, timing moderate")
            for m in ("clearsweep", "flowb", "flowb_ramps")}
    sentence = ("At the moderate timing setting and 100 µm/s², p95 absolute z error per frame "
                + joined([f"{stat(pooled, 'm4', c, 'abs_z_error_p95_um')} µm for "
                          f"{METHOD_NAMES[m]}" for m, c in here.items()])
                + "; median usable frames per sweep "
                + joined([stat(pooled, "m4", c, "usable_frames_per_sweep_median")
                          for c in here.values()]) + ".")
    rows = [[c, *(stat(pooled, "m4", c, k) for k in (
        "scored_frames", "abs_z_error_median_um", "abs_z_error_p95_um", "abs_shift_median_um",
        "abs_remainder_median_um", "usable_frames_per_sweep_median"))]
        for c in conds_of(pooled, "m4")]
    body = ["All repeats pooled; z in µm:", ""]
    body += md_table(["Condition", "scored frames", "median abs z error", "p95 abs z error",
                      "median abs shift", "median abs remainder",
                      "median usable frames / sweep"], rows)
    links = ([("measurement 4", anchor(tables, "Measurement 4"))],
             [("z error by method", "m4-z-error.png")])
    return details("z per frame", sentence, body, links, claims.get("m4", []))


# Section 4: m5's recovery from faults.
def section_m5(pooled, tables, claims):
    conds = {k: one(pooled, "m5", f"fault {k}") for k in FAULT_NAMES}
    lost = sum(count(stat(pooled, "m5", c, "tiles_lost"), "m5", c, "tiles_lost")
               for c in conds.values())
    runs = sum(count(stat(pooled, "m5", c, "repeats"), "m5", c, "repeats")
               for c in conds.values())
    sentence = ("Median time from fault to resume "
                + joined([f"{stat(pooled, 'm5', c, 'time_to_resume_median_ms')} ms after "
                          f"{FAULT_NAMES[k]}" for k, c in conds.items()])
                + f"; {lost} tiles lost over {runs} runs.")
    rows = [[c, *(stat(pooled, "m5", c, k) for k in (
        "repeats", "faults", "resumes", "time_to_resume_median_ms", "time_to_resume_max_ms",
        "tiles_lost", "fault_repeats", "edge_retries"))] for c in conds_of(pooled, "m5")]
    body = ["All runs pooled:", ""]
    body += md_table(["Condition", "runs", "faults", "resumes", "median time to resume (ms)",
                      "max time to resume (ms)", "tiles lost", "fault repeats", "EDGE retries"],
                     rows)
    links = ([("measurement 5", anchor(tables, "Measurement 5"))],
             [("time to resume", "m5-time-to-resume.png")])
    return details("Recovery from faults", sentence, body, links, claims.get("m5", []))


# Section 5: where the time per tile goes (m2).
def section_tiles(pooled, tables):
    steps = analyse.TILE_STEPS + ["total"]
    methods = [m for m in METHOD_NAMES if any(
        c.startswith(f"{m}, backlash on") for c in conds_of(pooled, "m2"))]
    parts = []
    for m in methods:
        c = one(pooled, "m2", f"{m}, backlash on")
        g = {k: stat(pooled, "m2", c, f"tile_{k}_median_ms") for k in steps}
        takeup = total_of(g["takeup_down"], g["takeup_up"])
        final = total_of(g["final_down"], g["final_up"])
        parts.append(f"{METHOD_NAMES[m]} {g['total']} ms (take-up moves "
                     f"{share(takeup, g['total'])}, sweep {share(g['sweep'], g['total'])}, final "
                     f"approach {share(final, g['total'])}, XY move {share(g['xy'], g['total'])})")
    sentence = ("Median time per tile, including the move to the next tile, with backlash on: "
                + "; ".join(parts) + ". Each share is the median of that step over the median "
                "tile, so the shares need not add up to 100%.")
    rows = []
    for c in conds_of(pooled, "m2"):
        g = {k: stat(pooled, "m2", c, f"tile_{k}_median_ms") for k in steps}
        rows.append([c, stat(pooled, "m2", c, "tile_tiles")]
                    + [f"{g[k]} ({share(g[k], g['total'])})" for k in steps])
    body = ["Median ms per tile and its share of the median total, all repeats pooled; tiles = "
            "sweeps that ended ok. Each step's definition is in the full table's note.", ""]
    body += md_table(["Condition", "tiles"] + [analyse.TILE_STEP_TITLES[k] for k in steps], rows)
    links = ([("time per tile", anchor(tables, "Measurement 2: where"))],
             [("time per tile", "m2-time-per-tile.png")])
    return details("Where the time per tile goes", sentence, body, links, [])


# Section 6: focusd's time per tile per method, from results/focusd-time.
def section_focusd(texts):
    rows, parts, counts = [], [], set()
    for name, text in texts:
        for m, s in focusd_time_summary.summarise(focusd_time_summary.rows_of(text)).items():
            rows.append([METHOD_NAMES.get(m, m), s["sweeps"], s["ok"], f"{s['median_s']:.3f}",
                         f"{s['p95_s']:.3f}", f"{s['max_s']:.3f}", s["median_frames"]])
            parts.append(f"{s['median_s']:.3f} s for {METHOD_NAMES.get(m, m)}")
            counts.add(s["sweeps"])
    sentence = ("focusd's median time per tile, from request to reply, without the move to the "
                "next tile: " + joined(parts))
    sentence += (f", {counts.pop()} tiles each." if len(counts) == 1 else ".")
    body = ["One request per method per tile, from focusd's request to its reply (the XY move is "
            "not in it); percentiles by nearest rank:", ""]
    body += md_table(["Method", "tiles", "ok", "median (s)", "p95 (s)", "max (s)",
                      "median frames"], rows)
    out = ["<details>", f"<summary><b>focusd's time per tile per method</b>: {sentence}"
           "</summary>", ""] + body + [""]
    return out + ["Source: `results/focusd-time/` (`make focusd-time-summary`).", "", "</details>",
                  ""]


# Section 7: each C metric's ms per frame on QNX, from results/m6-qnx; ReadmeError if a file
# fails m6_qnx_summary's row checks.
def section_m6_qnx(texts):
    rows, parts, counts = [], [], set()
    for name, text in texts:
        try:
            times = m6_qnx_summary.times_of(text)
        except m6_qnx_summary.RowError as e:
            raise ReadmeError(f"results/m6-qnx/{name}: {e}") from None
        for m, s in m6_qnx_summary.summarise(times).items():
            rows.append([METRIC_NAMES[m], s["frames"], f"{s['median_ms']:.3f}",
                         f"{s['p95_ms']:.3f}", f"{s['max_ms']:.3f}"])
            parts.append(f"{s['median_ms']:.3f} ms for {METRIC_NAMES[m]}")
            counts.add(s["frames"])
    sentence = ("median time per frame of each C focus metric, measured in C on QNX on the QEMU "
                "guest: " + joined(parts))
    sentence += (f", {counts.pop()} frames each." if len(counts) == 1 else ".")
    body = ["One call of one metric on one frame, timed with `CLOCK_MONOTONIC` at focusd's "
            "priority (50, `SCHED_FIFO`) and core, after an untimed warm-up; measured on the QEMU "
            "guest, not on real hardware. Reported as measured: the loop's metric was chosen "
            "offline and this does not change it. Percentiles by nearest rank:", ""]
    body += md_table(["Metric", "frames", "median (ms)", "p95 (ms)", "max (ms)"], rows)
    out = ["<details>", f"<summary><b>Focus metric cost on QNX</b>: {sentence}</summary>", ""]
    out += body + [""]
    return out + [f"Source: `results/m6-qnx/` (commit {commits_of(t for _, t in texts)}; "
                  "`make m6-qnx-summary`).", "", "</details>", ""]


# The whole block, from the committed results under root.
def build_block(root="."):
    root = Path(root)
    pooled, stopped = read_summary(read(root / ANALYSIS / "summary.csv"))
    tables = read(root / ANALYSIS / "tables.md")
    claims = read_claims(read(root / ANALYSIS / "claims.md"))
    manifest = read_manifest(read(root / "results/matrix/MANIFEST.txt"))
    bench = checked_csvs(root / "results/bench", bench_summary.FORMAT)
    ftime = checked_csvs(root / "results/focusd-time", focusd_time_summary.FORMAT)
    m6q = checked_csvs(root / "results/m6-qnx", m6_qnx_summary.FORMAT)
    for k in ("git_commit", "batches"):
        if k not in manifest:
            raise ReadmeError(f"results/matrix/MANIFEST.txt has no '{k}:' line")
    out = ["<!-- Generated by tools/readme_results.py: make readme writes this block, and make "
           "readme-check fails if it is edited by hand. -->", "",
           f"Measurements 2 to 5 come from the batches {manifest['batches']}, every CSV stamped "
           f"with commit `{manifest['git_commit']}`, frozen in `results/matrix/final.tar.xz` "
           f"([manifest](results/matrix/MANIFEST.txt)). The priority benchmark comes from "
           f"`results/bench/` (commit {commits_of(t for _, t in bench)}) and focusd's time per "
           f"tile from `results/focusd-time/` (commit {commits_of(t for _, t in ftime)}). The "
           f"tables show pooled rows; every repeat's row is in "
           f"[{ANALYSIS}/tables.md]({ANALYSIS}/tables.md).", ""]
    out += section_priority(pooled, stopped, bench, tables, claims)
    out += section_m2(pooled, tables, claims)
    out += section_m4(pooled, tables, claims)
    out += section_m5(pooled, tables, claims)
    out += section_tiles(pooled, tables)
    out += section_focusd(ftime)
    out += section_m6_qnx(m6q)
    return "\n".join(out).rstrip("\n") + "\n"


# ---------------------------------------------------------------- the README

# README text -> (text before and including START's line, block text, END's line and after);
# ReadmeError if a marker is missing, repeated or out of order.
def split_readme(text):
    lines = text.split("\n")
    starts = [i for i, ln in enumerate(lines) if ln.strip() == START]
    ends = [i for i, ln in enumerate(lines) if ln.strip() == END]
    for name, found in ((START, starts), (END, ends)):
        if len(found) != 1:
            raise ReadmeError(f"README has {len(found)} '{name}' lines, need exactly 1")
    s, e = starts[0], ends[0]
    if e < s:
        raise ReadmeError(f"README's '{END}' comes before its '{START}'")
    block = "\n".join(lines[s + 1:e])
    return "\n".join(lines[:s + 1]) + "\n", block + "\n" if block else "", "\n".join(lines[e:])


# README text, block -> README text with only the text between the markers replaced.
def replace_block(text, block):
    head, _, tail = split_readme(text)
    return head + block + tail


# README text, block -> None if the README holds exactly that block, else the first difference.
def compare_block(text, block):
    _, have = split_readme(text)[:2]
    a, b = have.split("\n"), block.split("\n")
    for n, (x, y) in enumerate(zip(a, b), 1):
        if x != y:
            return f"line {n} of the block:\n  README:    {x}\n  generated: {y}"
    if len(a) != len(b):
        return f"the README's block has {len(a)} lines, the generated one {len(b)}"
    return None


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("write", help="write the block between the README's markers")
    w.add_argument("--readme", default="README.md")
    c = sub.add_parser("check", help="build the block into --out and compare with the README")
    c.add_argument("--readme", default="README.md")
    c.add_argument("--out", required=True)
    for p in (w, c):
        p.add_argument("--root", default=".", help="the folder holding results/ (default: here)")
    a = ap.parse_args(argv)
    try:
        text = read(a.readme)
        # markers first, so a bad README is named before any input is read
        split_readme(text)
        block = build_block(a.root)
        if a.cmd == "write":
            new = replace_block(text, block)
            Path(a.readme).write_text(new, encoding="utf-8")
            print(f"readme: wrote the results block into {a.readme} "
                  f"({block.count(chr(10))} lines)")
            return 0
        Path(a.out).parent.mkdir(parents=True, exist_ok=True)
        Path(a.out).write_text(block, encoding="utf-8")
        diff = compare_block(text, block)
        if diff:
            print(f"readme-check: the block in {a.readme} differs from {a.out}, at {diff}\n"
                  "Run make readme; never edit the block by hand.")
            return 1
        print(f"readme-check: the block in {a.readme} matches the generated one "
              f"({block.count(chr(10))} lines)")
        return 0
    except (ReadmeError, check_results.DocError) as e:
        print(f"readme_results.py: STOPPED: {e}", file=sys.stderr)
        return 1
    except ValueError as e:
        print(f"readme_results.py: STOPPED: a value under results/ is not a number ({e})",
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
