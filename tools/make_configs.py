#!/usr/bin/env python3
"""Write one config file per run of measurements 2 to 5 into configs/ (make configs).

Usage:
    python3 tools/make_configs.py [--out DIR] [--keys FILE]

One file per condition and repeat: each file is one run, as tools/run_matrix runs it
(docs/results-format.md: "Each config runs once, as one repeat of one condition"). The
conditions and run counts are the plan's "Measurements" table:

    m2  3 methods (stop-and-go, Flow B, ClearSweep) x backlash on/off      6 conditions x 3 repeats
    m3  no inspectd; inspectd at 0.5, 1, 2 and 4 x T, inheritance on/off  9 conditions x 3 repeats
    m4  3 methods (ClearSweep, Flow B, Flow B ramps dropped) x 3 accelerations at the moderate
        timing setting, plus the none and large settings at 100 um/s^2  15 conditions x 3 repeats
    m5  crash, hang before receive, hang while holding a request, at scan position 10 of 20
                                                                        3 conditions x 5 runs
    105 files in all.

Values (docs/notes/decisions.md): accelerations 0 (no ramp), 25 and 100 um/s^2, claims at 100;
one sweep speed, 10 um/s; stop-and-go 9 stops 0.5 um apart with a 0.05 s settle; T = 1/30 s;
timing knobs (staged.cmd_delay_ms / camd.ts_offset_ms / camd.ts_jitter_ms) none 0/0/0,
moderate 10/10/2, large 30/30/5; measurements 2, 3 and 5 at moderate. Backlash "on" is the
OpenFlexure paper's 6.9 um (plan), "off" 0. ASSUMED here, written in every file so it shows in
every stamp: measurements 2, 3 and 5 run at 100 um/s^2 (the value claims are made at), and the
no-inspectd condition of measurement 3 keeps inheritance on.

Each file's first line is "# mN: <condition>, repeat R" (tools/analyse.py reads N from it), and
every key that names a condition (tools/analyse.py's CONDITION_KEYS) is written out, never left
to a default; so are the other settings above, so a changed default cannot change a run.

Seeds ("Repeats"): each condition has its own base seed, N x 1000 + 10 x (condition number,
from 0) + 1, and repeats are numbered from 1, so the seed, base + repeat, differs between every
two files of the whole set.

The measurement-3 runs scan 100 tiles (scand.tiles = 100), not 10: the plan asks for more
sweeps per repeat if 10 give under 1,000 captures, and a blood-tile sweep is 15 captures
(results/focusd-time/focusd-sweep.csv), so 10 sweeps give about 150; 100 tiles, every blood
tile once, give about 1,500. Measurement 4's 10 sweeps per repeat on zea/8 are run by
tools/run_matrix (scand scans each tile once and zea/8 is one tile); its files name the method
and stack with the scand.* keys, which tools/run_matrix reads.

Every key written must be one the programs know (tools/config_keys.py, from their own code);
an unknown key stops the tool before anything is written. The folder is emptied of *.conf
first, so no stale file stays. Exit code 0, or 1 on an error.
"""
import argparse
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import config_keys  # noqa: E402  (tools/ is not a package)

DESCRIPTION = 'Write one config file per run of measurements 2 to 5 into configs/ (make configs).'

DEFAULT_OUT = REPO / "configs"

# docs/notes/decisions.md, "Timing knobs": (staged.cmd_delay_ms, camd.ts_offset_ms,
# camd.ts_jitter_ms).
TIMING = {"none": (0, 0, 0), "moderate": (10, 10, 2), "large": (30, 30, 5)}
ACCELS = (0, 25, 100)                  # decisions.md: no ramp, 25 and 100 um/s^2
CLAIM_ACCEL = 100                      # decisions.md: claims are made at 100 um/s^2
BACKLASH = {"on": 6.9, "off": 0}       # plan: 6.9 um from the OpenFlexure paper
LOADS = (0.5, 1, 2, 4)                 # plan, measurement 3: x T
M2_METHODS = ("stopgo", "flowb", "clearsweep")
M4_METHODS = ("clearsweep", "flowb", "flowb_ramps")
FAULTS = ("crash", "hang_before", "hang_holding")
METHOD_TEXT = {"stopgo": "stop-and-go (Flow C)", "flowb": "OpenFlexure-style sweep (Flow B)",
               "flowb_ramps": "Flow B, ramps dropped", "clearsweep": "ClearSweep (Flow A)"}
FAULT_TEXT = {"crash": "crash", "hang_before": "hang before receive",
              "hang_holding": "hang while holding a request"}
REPEATS = {"m2": 3, "m3": 3, "m4": 3, "m5": 5}    # plan: 3 repeats; m5: 5 runs each
SCAN_TILES = {"m2": 20, "m3": 100, "m5": 20}      # 20-tile scans; m3 see the top of this file
FAULT_POS = 10                                    # plan: at tile 10 of 20
HANG_S = 5                                        # longer than superd's 500 ms + 2 s bound


def fmt(v):
    """A number as the config file shows it: 6.9, 0.5, 100 (no trailing .0)."""
    return f"{v:g}"


def base_settings(timing="moderate", accel=CLAIM_ACCEL):
    """The settings every run writes out, in file order."""
    cmd, off, jit = TIMING[timing]
    return [
        ("staged.speed_um_s", 10),             # one speed, 10 um/s (decisions.md)
        ("staged.accel_um_s2", accel),
        ("staged.backlash_um", BACKLASH["on"]),
        ("staged.cmd_delay_ms", cmd),
        ("camd.fps", 30),                      # T = 1/30 s (decisions.md)
        ("camd.ts_offset_ms", off),
        ("camd.ts_jitter_ms", jit),
        ("camd.inheritance", "on"),
        ("camd.pin_core0", "on"),              # plan: focusd, camd, inspectd share core 0
        ("focusd.pin_core0", "on"),
        ("focusd.sweep_speed_um_s", 10),
        ("focusd.stopgo_step_um", 0.5),        # decisions.md, Flow C
        ("focusd.settle_ms", 50),
        ("focusd.metric", "brenner"),          # decisions.md: the loop's metric
        ("inspectd.load_t", 0),                # 0: inspectd is not started
        ("inspectd.pin_core0", "on"),
    ]


def setting(settings, key, value):
    """Set key in the ordered list (replace it, or add it at the end)."""
    for i, (k, _) in enumerate(settings):
        if k == key:
            settings[i] = (key, value)
            return
    settings.append((key, value))


def conditions():
    """(measurement, slug, text, settings) for every condition, in measurement order."""
    out = []
    for method in M2_METHODS:
        for bl in ("on", "off"):
            s = base_settings()
            for k, v in [("scand.method", method), ("scand.stack", "tile_example"),
                         ("scand.tiles", SCAN_TILES["m2"]), ("staged.backlash_um", BACKLASH[bl])]:
                setting(s, k, v)
            out.append(("m2", f"{method}-backlash-{bl}",
                        f"{METHOD_TEXT[method]}, backlash {bl}, 20-tile blood scan", s))
    m3 = [(0, "on")] + [(load, inh) for load in LOADS for inh in ("on", "off")]
    for load, inh in m3:
        s = base_settings()
        for k, v in [("scand.method", "clearsweep"), ("scand.stack", "tile_example"),
                     ("scand.tiles", SCAN_TILES["m3"]), ("inspectd.load_t", load),
                     ("camd.inheritance", inh)]:
            setting(s, k, v)
        if load == 0:
            slug, text = "no-inspectd", "no inspectd, inheritance on"
        else:
            slug = f"load{fmt(load).replace('.', 'p')}T-inherit-{inh}"
            text = (f"inspectd (SYNTHETIC AI load) at {fmt(load)} x T, inheritance {inh}")
        out.append(("m3", slug, text + f", {SCAN_TILES['m3']}-tile blood scan", s))
    m4 = [(accel, "moderate") for accel in ACCELS] + [(CLAIM_ACCEL, t) for t in ("none", "large")]
    for method in M4_METHODS:
        for accel, timing in m4:
            s = base_settings(timing, accel)
            for k, v in [("scand.method", method), ("scand.stack", "zea/8")]:
                setting(s, k, v)
            out.append(("m4", f"{method}-accel{accel}-{timing}",
                        f"{METHOD_TEXT[method]}, {accel} um/s^2, {timing} timing, "
                        "10 sweeps on zea/8", s))
    for fault in FAULTS:
        s = base_settings()
        for k, v in [("scand.method", "clearsweep"), ("scand.stack", "tile_example"),
                     ("scand.tiles", SCAN_TILES["m5"]), ("csctl.fault", fault),
                     ("csctl.fault_scan_pos", FAULT_POS), ("csctl.hang_s", HANG_S)]:
            setting(s, k, v)
        if fault == "crash":
            s.remove(("csctl.hang_s", HANG_S))
        out.append(("m5", fault, f"{FAULT_TEXT[fault]} at scan position {FAULT_POS} of "
                    f"{SCAN_TILES['m5']}", s))
    return out


def configs():
    """{file name: text} for every run."""
    files = {}
    index = {}
    for m, slug, text, settings in conditions():
        n = int(m[1])
        cond_no = index.get(m, 0)
        index[m] = cond_no + 1
        base = n * 1000 + 10 * cond_no + 1
        for rep in range(1, REPEATS[m] + 1):
            lines = [f"# {m}: {text}, repeat {rep}",
                     "# Written by tools/make_configs.py (make configs); not edited by hand.",
                     f"run.base_seed = {base}",
                     f"run.repeat = {rep}"]
            lines += [f"{k} = {fmt(v) if not isinstance(v, str) else v}" for k, v in settings]
            files[f"{m}-{slug}-r{rep}.conf"] = "\n".join(lines) + "\n"
    return files


def check_keys(files, known):
    """Every key of every file is known; returns a list of problems."""
    problems = []
    for name, text in files.items():
        for line in text.splitlines():
            body = line.split("#", 1)[0].strip()
            if body:
                key = body.split("=", 1)[0].strip()
                if key not in known:
                    problems.append(f"{name}: unknown key {key}")
    return problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("--out", default=str(DEFAULT_OUT), help="folder (default configs/)")
    args = ap.parse_args(argv)
    try:
        known = set(config_keys.collect(config_keys.default_sources()))
    except config_keys.KeyError_ as e:
        print(f"make_configs: {e}", file=sys.stderr)
        return 1
    files = configs()
    problems = check_keys(files, known)
    if problems:
        print("make_configs: " + "\n  ".join(["keys the programs do not know:"] + problems),
              file=sys.stderr)
        return 1
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("*.conf"):
        old.unlink()
    for name, text in files.items():
        (out / name).write_text(text, encoding="utf-8")
    counts = {}
    for name in files:
        counts[name[:2]] = counts.get(name[:2], 0) + 1
    print(f"make_configs: {len(files)} configs written to {out} ("
          + ", ".join(f"{m} {c}" for m, c in sorted(counts.items())) + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
