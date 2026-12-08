#!/usr/bin/env python3
# Conditions of measurements 2 to 5 -> configs/, one complete config per run (105 files).
import argparse
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))
# noqa: E402  (tools/ is not a package)
import config_keys

DESCRIPTION = 'Write one config file per run of measurements 2 to 5 into configs/ (make configs).'

DEFAULT_OUT = REPO / "configs"

# ASSUMPTION: timing knobs (staged.cmd_delay_ms, camd.ts_offset_ms, camd.ts_jitter_ms), in ms.
TIMING = {"none": (0, 0, 0), "moderate": (10, 10, 2), "large": (30, 30, 5)}
# ASSUMPTION: accelerations 0 (no ramp), 25 and 100 µm/s^2.
ACCELS = (0, 25, 100)
# ASSUMPTION: claims are made at 100 µm/s^2; measurements 2, 3 and 5 run at it.
CLAIM_ACCEL = 100
# ASSUMPTION: backlash on = 6.9 µm, the OpenFlexure paper's value.
BACKLASH = {"on": 6.9, "off": 0}
# inspectd loads, as multiples of the frame period T
LOADS = (0.5, 1, 2, 4)
M2_METHODS = ("stopgo", "flowb", "clearsweep")
M4_METHODS = ("clearsweep", "flowb", "flowb_ramps")
FAULTS = ("crash", "hang_before", "hang_holding")
METHOD_TEXT = {"stopgo": "stop-and-go (Flow C)", "flowb": "OpenFlexure-style sweep (Flow B)",
               "flowb_ramps": "Flow B, ramps dropped", "clearsweep": "ClearSweep (Flow A)"}
FAULT_TEXT = {"crash": "crash", "hang_before": "hang before receive",
              "hang_holding": "hang while holding a request"}
# 3 repeats per condition; 5 runs per fault
REPEATS = {"m2": 3, "m3": 3, "m4": 3, "m5": 5}
# m3 scans all 100 blood tiles: 10 sweeps of 15 captures would give under 1,000 captures
SCAN_TILES = {"m2": 20, "m3": 100, "m5": 20}
# the fault fires at scan position 10 of 20
FAULT_POS = 10
# longer than superd's 500 ms + 2 s bound
HANG_S = 5


# A number as the config file shows it: 6.9, 0.5, 100 (no trailing .0).
def fmt(v):
    return f"{v:g}"


# The settings every run writes out, in file order.
def base_settings(timing="moderate", accel=CLAIM_ACCEL):
    cmd, off, jit = TIMING[timing]
    return [
        # ASSUMPTION: one sweep speed, 10 µm/s.
        ("staged.speed_um_s", 10),
        ("staged.accel_um_s2", accel),
        ("staged.backlash_um", BACKLASH["on"]),
        ("staged.cmd_delay_ms", cmd),
        # ASSUMPTION: T = 1/30 s.
        ("camd.fps", 30),
        ("camd.ts_offset_ms", off),
        ("camd.ts_jitter_ms", jit),
        ("camd.inheritance", "on"),
        # focusd, camd and inspectd share core 0, so priority decides who runs
        ("camd.pin_core0", "on"),
        ("focusd.pin_core0", "on"),
        ("focusd.sweep_speed_um_s", 10),
        # ASSUMPTION: stop-and-go stops 0.5 µm apart.
        ("focusd.stopgo_step_um", 0.5),
        # ASSUMPTION: stop-and-go settles 50 ms at each stop.
        ("focusd.settle_ms", 50),
        # the loop's metric, chosen by the offline test
        ("focusd.metric", "brenner"),
        # 0: inspectd is not started
        ("inspectd.load_t", 0),
        ("inspectd.pin_core0", "on"),
    ]


# Set key in the ordered list (replace it, or add it at the end).
def setting(settings, key, value):
    for i, (k, _) in enumerate(settings):
        if k == key:
            settings[i] = (key, value)
            return
    settings.append((key, value))


# (measurement, slug, text, settings) for every condition, in measurement order.
def conditions():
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
        # ASSUMPTION: the no-inspectd condition keeps inheritance on.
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


# -> {file name: text} for every run. Line 1 "# mN: ..." names the measurement for analyse.py;
# seed base N x 1000 + 10 x condition + 1, plus repeat from 1, differs between every two files.
def configs():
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


# Every key of every file is known; returns a list of problems.
def check_keys(files, known):
    problems = []
    for name, text in files.items():
        for line in text.splitlines():
            body = line.split("#", 1)[0].strip()
            if body:
                key = body.split("=", 1)[0].strip()
                if key not in known:
                    problems.append(f"{name}: unknown key {key}")
    return problems


# Every condition key is written out, never left to a default, so a changed default cannot change
# a run. An unknown key stops before writing; old *.conf are removed first. Exit 0, or 1.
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
