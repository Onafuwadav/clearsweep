#!/usr/bin/env python3
"""Tests for tools/analyse.py, on small made-up stamped CSVs and frames.

Every CSV here is TEST DATA, not a measurement: its first config line says so, and its git
commit is a made-up one. The numbers are chosen so each statistic and claim can be worked out by
hand; each test's comment shows the working.

Percentiles are numpy.percentile's linear method: sort x, h = (n - 1) * q / 100, i = floor(h),
value = x[i] + (h - i) * (x[i+1] - x[i]).

Also used by `make analysis-test`:
    python3 tools/test_analyse.py --write DIR    writes DIR/results and DIR/frames
"""
import io
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyse  # noqa: E402
import check_results  # noqa: E402

FAKE_COMMIT = "0123456789abcdef0123456789abcdef01234567"   # not a real commit
TEST_LINE = "TEST DATA, not a measurement"
FORMATS = check_results.load_formats()

# ---------------------------------------------------------------- test frames and reference
# The analysis reads only the frames' index.txt (tile numbering and plane z values) and a
# reference file. Tile numbers (blood tiles sorted by y then x, then zea/8, then USAF/11), with
# the made-up reference z of each:
#   0: tile_example 0_0  planes 50.0, 50.5, 51.0     -> ref 50.5
#   1: tile_example 1_0  planes 60.0, 60.5, 61.0     -> ref 60.0
#   2: tile_example 0_1  planes 70.0, 70.5, 71.0     -> ref 71.0
#   3: zea/8             planes 300, 301, 302, 303   -> ref 302.0
#   4: USAF/11           planes 400.0, 402.5         -> ref 400.0
# (Sorted by x then y, tile 1 would be 0_1 with ref 71.0; the m2 test would then fail.)
STACKS = [
    ("tile_example", 0, 0, [1000, 1010, 1020], 1010),
    ("tile_example", 1, 0, [1200, 1210, 1220], 1200),
    ("tile_example", 0, 1, [1400, 1410, 1420], 1420),
    ("zea/8", 0, 0, [6000, 6020, 6040, 6060], 6040),
    ("USAF/11", 0, 0, [8000, 8050], 8000),
]
REF = {0: 50.5, 1: 60.0, 2: 71.0, 3: 302.0, 4: 400.0}


def write_frames(folder):
    """Write a frames folder's index.txt as tools/convert.py lays it out (no image files)."""
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    lines = ["# Test index for tools/test_analyse.py. TEST DATA, not a measurement.",
             "# um_per_step: 0.05"]
    for stack, x, y, planes, _ in STACKS:
        for p, steps in enumerate(planes):
            rel = f"{stack}/{x}_{y}/{steps}.raw" if stack == "tile_example" else f"{stack}/{steps}.raw"
            lines.append(f"{stack} {x} {y} {p} {steps} {steps * 0.05:.4f} 6 2 {rel}")
    (folder / "index.txt").write_text("\n".join(lines) + "\n")


def write_reference(path, rows=None):
    """Write a made-up reference focus table (the layout analyse.py reads; see its docstring).

    rows: list of (stack, tile_x, tile_y, z_um); default the reference z of every stack above.
    """
    if rows is None:
        rows = [(st, x, y, f"{ref * 0.05:.4f}") for st, x, y, _, ref in STACKS]
    lines = ["# Made-up reference focus for tools/test_analyse.py. TEST DATA, not a measurement.",
             f"# git_commit: {FAKE_COMMIT}",
             "stack,tile_x,tile_y,z_um,rule"]
    for st, x, y, z in rows:
        rule = "by-eye pick (test)" if st != "tile_example" else "four-metric consensus (test)"
        lines.append(f"{st},{x},{y},{z},{rule}")
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text("\n".join(lines) + "\n")


# ---------------------------------------------------------------- stamped CSVs

WRITER = {"focusd-frame": "focusd", "focusd-sweep": "focusd", "scand-tile": "scand",
          "camd-frame": "camd", "staged-move": "staged", "inspectd-burst": "inspectd"}


def writer_of(stem, fmt):
    """The process that writes a file: by format, or for fault-log by the stem fault-log-<p>-..."""
    return stem.split("-")[2] if fmt == "fault-log" else WRITER[fmt]


def stamped(fmt, config_file, config, seed, rows, pings=0, writer="test_analyse"):
    """A stamped CSV's text, with the columns of docs/results-format.md; absent fields empty."""
    cols = FORMATS[fmt]
    out = ["# stamp: 1", f"# format: {fmt}", f"# writer: {writer}", f"# git_commit: {FAKE_COMMIT}",
           f"# config_file: {config_file}", f"# seed: {seed}", "# qemu_version: test",
           "# qemu_args: test", "# host_cpu: test", "# kvm: on", "# vcpus: 2",
           "# guest_ram_mb: 2048", f"# config_lines: {len(config)}"]
    out += [f"# config: {c}" if c else "# config:" for c in config]
    out.append(",".join(cols))
    for r in rows:
        out.append(",".join("" if r.get(c) is None else str(r.get(c)) for c in cols))
    out.append(f"# pings: {pings}")
    return "\n".join(out) + "\n"


def write_run(root, measurement, name, settings, base, repeat, tables, flat=False):
    """Write one run's files. tables: {file stem: (format, rows)}.

    Folders: root/<name>-r<repeat>/<stem>.csv; flat=True puts every file straight in root.
    """
    config_file = f"{name}-r{repeat}.conf"
    config = [f"# {measurement}: {TEST_LINE}", f"run.base_seed = {base}", f"run.repeat = {repeat}"]
    config += [f"{k} = {v}" for k, v in settings.items()]
    folder = Path(root) if flat else Path(root) / f"{name}-r{repeat}"
    folder.mkdir(parents=True, exist_ok=True)
    for stem, (fmt, rows) in tables.items():
        fname = f"{name}-r{repeat}-{stem}.csv" if flat else f"{stem}.csv"
        (folder / fname).write_text(stamped(fmt, config_file, config, base + repeat, rows,
                                            writer=writer_of(stem, fmt)))


T0 = 5          # camd's clock_t0_ns in every test run


def fr(wait, status="scored", missed=0, z=None, naive=None, true=None, fit=0, oos=0, plane=None):
    """One capture attempt for sweep(). z, naive and true are z_est, z_naive and true z (um)."""
    return dict(wait=wait, status=status, missed=missed, z=z, naive=naive, true=true, fit=fit,
                oos=oos, plane=plane)


def sweep(sid, frames, tile, method="clearsweep", status="ok", peak=None, late=0, timeouts=0,
          pings=0, final_t0=None):
    """Rows for one sweep: (focusd-sweep row, focusd-frame rows, camd-frame rows)."""
    frows, crows = [], []
    t_req = sid * 10**9
    for seq, f in enumerate(frames, 1):
        t_send = t_req + seq * 10**7
        has_frame = f["status"] not in ("timeout", "gone")
        no = sid * 100 + seq
        frows.append({"sweep_id": sid, "seq": seq, "frame_no": no if has_frame else None,
                      "t_send_ns": t_send, "t_reply_ns": t_send + int(round(f["wait"] * 1e6)),
                      "t_frame_ns": t_send if has_frame else None,
                      "age_ns": 0 if has_frame else None,
                      "camd_missed": f["missed"] if has_frame else None, "status": f["status"],
                      "z_est_um": f["z"], "z_naive_um": f["naive"],
                      "score": 1 if f["status"] == "scored" else None, "in_fit": f["fit"]})
        if has_frame:
            crows.append({"clock_t0_ns": T0, "frame_no": no, "client": "focusd",
                          "t_expose_ns": t_send, "true_z_um": f["true"] if f["true"] is not None
                          else REF[tile], "tile": tile,
                          "plane_z_um": f["plane"] if f["plane"] is not None else REF[tile],
                          "out_of_stack": f["oos"]})
    srow = {"sweep_id": sid, "method": method, "t_request_ns": t_req,
            "t_reply_ns": t_req + 10**6, "z_start_um": 0, "z_end_um": 1, "clock_t0_ns": T0,
            "frames_captured": len(frames),
            "frames_used": sum(1 for f in frames if f["status"] == "scored"),
            "frames_late": late, "frames_timeout": timeouts,
            "peak_z_um": peak if status == "ok" else None, "status": status,
            "final_move_t0_ns": final_t0 if status == "ok" else None, "pings": pings}
    return srow, frows, crows


def tables_of(sweeps, extra=None):
    """{stem: (format, rows)} for a list of sweep() results, plus any extra tables."""
    t = {"focusd-sweep": ("focusd-sweep", [s[0] for s in sweeps]),
         "focusd-frame": ("focusd-frame", [r for s in sweeps for r in s[1]]),
         f"camd-frame-{T0}": ("camd-frame", [r for s in sweeps for r in s[2]])}
    t.update(extra or {})
    return t


# ---------------------------------------------------------------- measurement 2 runs

def m2_run(root, name, method, backlash, base, repeat, specs, flat=False):
    """specs: list of (time_ms, frames_captured, tile, final error um[, status[, oos]])."""
    sweeps, moves, tiles = [], [], []
    for i, sp in enumerate(specs, 1):
        ms, nframes, tile, err = sp[:4]
        status = sp[4] if len(sp) > 4 else "ok"
        oos = sp[5] if len(sp) > 5 else 0
        final_t0 = 7 * 10**9 + i
        # An out-of-stack frame lies 0.3 um above the tile's last plane: beyond the tolerance
        # of half a plane spacing (0.25 um on these tiles), so it counts.
        true = round(max(STACKS[tile][3]) * 0.05 + 0.3, 6) if oos else None
        frames = [fr(1, z=REF[tile], naive=REF[tile], true=true, fit=1, oos=oos)]
        frames += [fr(1, status="late") for _ in range(nframes - 1)]
        s = sweep(i, frames, tile, method=method, status=status, peak=REF[tile], final_t0=final_t0)
        s[0]["t_reply_ns"] = s[0]["t_request_ns"] + int(round(ms * 1e6))
        sweeps.append(s)
        if status == "ok":
            moves.append({"t0_ns": final_t0, "kind": "move", "tile": tile,
                          "z_target_um": REF[tile], "true_z_end_um": round(REF[tile] + err, 6)})
        tiles.append({"scan_pos": i, "tile": tile, "attempt": 1, "reason": "first",
                      "sweep_id": i, "t_start_ns": 0, "t_end_ns": 1, "status": status,
                      "peak_z_um": REF[tile] if status == "ok" else None,
                      "tile_result": "done" if status == "ok" else "flagged", "pings": 0})
    settings = {"scand.method": method, "staged.backlash_um": backlash}
    write_run(root, "m2", name, settings, base, repeat,
              tables_of(sweeps, {"staged-move": ("staged-move", moves),
                                 "scand-tile": ("scand-tile", tiles)}), flat=flat)


# ---------------------------------------------------------------- measurement 3 runs

def m3_run(root, name, load, inh, base, repeat, sweeps, bursts=(), pings_total=None):
    extra = {"inspectd-burst": ("inspectd-burst",
                                [{"seq": i, "t_start_ns": a, "t_end_ns": b}
                                 for i, (a, b) in enumerate(bursts, 1)])}
    if pings_total is not None:
        extra["fault-log-superd"] = ("fault-log", [{"t_ns": 1, "process": "superd",
                                                    "event": "pings_total", "value": pings_total}])
    write_run(root, "m3", name, {"inspectd.load_t": load, "camd.inheritance": inh}, base, repeat,
              tables_of(sweeps, extra))


def m3_simple(root, name, load, inh, base, waits, missed=0):
    """One run per wait in waits (repeat 1, 2, ...), each one sweep of two captures whose wait is
    that value; so each run's p95 wait is exactly that value. The second frame reports `missed`
    missed frames (used only to give the plot something to show); the first, the backlog from
    before the sweep, reports 50, which is not counted."""
    for r, w in enumerate(waits, 1):
        s = sweep(1, [fr(w, missed=50, z=50.5, naive=50.5, true=50.5, fit=1),
                      fr(w, missed=missed, z=50.5, naive=50.5, true=50.5)], 0, peak=50.5)
        m3_run(root, name, load, inh, base, r, [s])


# ---------------------------------------------------------------- measurement 4 runs

# docs/notes/decisions.md, "Timing knobs": (cmd_delay_ms, ts_offset_ms, ts_jitter_ms).
TIMING = {"none": (0, 0, 0), "moderate": (10, 10, 2), "large": (30, 30, 5), "odd": (5, 2, 1)}


def m4_run(root, name, method, accel, timing, base, repeat, sweeps):
    d, o, j = TIMING[timing]
    settings = {"scand.method": method, "staged.accel_um_s2": accel, "staged.cmd_delay_ms": d,
                "camd.ts_offset_ms": o, "camd.ts_jitter_ms": j}
    write_run(root, "m4", name, settings, base, repeat, tables_of(sweeps))


def m4_simple(root, name, method, timing, base, per_repeat, accel=100):
    """per_repeat: one (abs z error um, usable frames) per repeat. Each repeat is one sweep of
    that many scored, in-stack frames, all with that z error; so the repeat's p95 z error and its
    median usable frames are exactly those values."""
    for r, (err, n) in enumerate(per_repeat, 1):
        frames = [fr(1, z=301.0 + k * 0.1, naive=301.0, true=round(301.0 + k * 0.1 - err, 6),
                     fit=1, plane=302.0) for k in range(n)]
        m4_run(root, name, method, accel, timing, base, r, [sweep(1, frames, 3, peak=301.0)])


# ---------------------------------------------------------------- measurement 5 runs

def m5_run(root, name, fault, base, repeat, resume_ms, lost=(), edge_at=None, faults=1,
           repeats=None, repeat_at=10, resumed=True):
    """A 20-tile scan with `faults` faults at position 10 (csctl.fault_scan_pos), each resumed
    after resume_ms; scan positions in `lost` have no rows; `repeats` fault_repeat rows (default:
    one per fault). With repeat_at other than 10, position 10 is finished by a 'resume' row and
    the fault_repeat rows sit at position repeat_at instead."""
    repeats = faults if repeats is None else repeats
    tiles, scand_log, camd_logs = [], [], {}
    for pos in range(1, 21):
        if pos in lost:
            continue
        row = {"scan_pos": pos, "tile": pos, "sweep_id": pos, "t_start_ns": 0, "t_end_ns": 1,
               "status": "ok", "peak_z_um": 1, "pings": 0}
        if pos == edge_at:
            tiles.append(dict(row, attempt=1, reason="first", status="edge", peak_z_um=None,
                              tile_result="retry"))
            tiles.append(dict(row, attempt=2, reason="edge_retry", tile_result="done"))
        elif pos == 10 and faults:
            tiles.append(dict(row, attempt=1, reason="first", status="camera_fault",
                              peak_z_um=None, sweep_id=None, tile_result="retry"))
            if repeat_at == 10:
                for a in range(repeats):
                    tiles.append(dict(row, attempt=2 + a, reason="fault_repeat",
                                      tile_result="done"))
            else:
                tiles.append(dict(row, attempt=2, reason="resume", tile_result="done"))
        else:
            tiles.append(dict(row, attempt=1, reason="first", tile_result="done"))
        if pos == repeat_at != 10 and faults:
            for a in range(repeats):
                tiles.append(dict(row, attempt=2 + a, reason="fault_repeat", tile_result="done"))
    for k in range(faults):
        t = (k + 1) * 10**10
        camd_logs[f"fault-log-camd-{k}"] = ("fault-log", [
            {"t_ns": t, "process": "camd", "event": "fault_start", "detail": fault}])
        scand_log.append({"t_ns": t + 5, "process": "scand", "event": "camera_fault",
                          "scan_pos": 10})
        if resumed:
            scand_log.append({"t_ns": t + int(round(resume_ms * 1e6)), "process": "scand",
                              "event": "scan_resumed", "scan_pos": 10})
    tables = {"scand-tile": ("scand-tile", tiles), "fault-log-scand": ("fault-log", scand_log)}
    tables.update(camd_logs)
    write_run(root, "m5", name, {"csctl.fault": fault, "csctl.fault_scan_pos": 10,
                                 "scand.tiles": 20}, base, repeat, tables)


# ---------------------------------------------------------------- complete data sets

def write_claim_data(root, m2="met", m3="met", m4="met", m5="met"):
    """Data for all four claims. Each argument is 'met', 'not_met' or 'refused' (2 repeats)."""
    # m2. Each repeat is one ok sweep, so each repeat's p95 time is that sweep's time.
    #   met:     ClearSweep 100, 110, 120 ms; stop-and-go 200, 210, 220 -> 120 < 200: MET.
    #   not_met: stop-and-go 115, 210, 220 -> 115 < 120: they overlap: NOT MET.
    #   refused: ClearSweep has 2 repeats.
    cs = [100, 110] if m2 == "refused" else [100, 110, 120]
    sg = [115, 210, 220] if m2 == "not_met" else [200, 210, 220]
    for r, ms in enumerate(cs, 1):
        m2_run(root, "m2-cs-on", "clearsweep", 6.9, 1000, r, [(ms, 5, 0, 0.1)])
    for r, ms in enumerate(sg, 1):
        m2_run(root, "m2-sg-on", "stopgo", 6.9, 2000, r, [(ms, 9, 1, -0.2)])
    for r in (1, 2, 3):   # backlash off: never part of the claim, even though it is fastest
        m2_run(root, "m2-cs-off", "clearsweep", 0, 3000, r, [(50, 5, 2, 0.0)])
    # m3. Each repeat's p95 wait is its one capture's wait. All four load levels have on and off.
    #   met:     off all above on at every level (0.5: 6-8 vs 1.5-2.5; 1: 10-12 vs 2-4; 2: 20-22
    #            vs 3-5; 4: 40-42 vs 6-8): 4 of 4 levels: MET.
    #   not_met: 0.5, 2 and 4 x T off start at 2, 4 and 7, below or among on: only load 1 is
    #            above: 1 of 4: NOT MET.
    #   refused: load 2 on has 2 repeats.
    #   missing: no 4 x T conditions at all: REFUSED before any level is judged.
    # Cost with inheritance on (median over repeats of on p95 - no-inspectd p95, paired by
    # run.repeat), no-inspectd 1, 1.5, 0.5: at 1 x T, on 2, 3, 4 -> 1, 1.5, 3.5 -> median 1.5.
    nm = m3 == "not_met"
    m3_simple(root, "m3-none", 0, "on", 4000, [1, 1.5, 0.5])
    m3_simple(root, "m3-l05-off", 0.5, "off", 4500, [2, 7, 8] if nm else [6, 7, 8], missed=1)
    m3_simple(root, "m3-l05-on", 0.5, "on", 4600, [1.5, 2, 2.5])
    m3_simple(root, "m3-l1-off", 1, "off", 4100, [10, 11, 12], missed=2)
    m3_simple(root, "m3-l1-on", 1, "on", 4200, [2, 3, 4])
    m3_simple(root, "m3-l2-off", 2, "off", 4300, [4, 21, 22] if nm else [20, 21, 22], missed=5)
    m3_simple(root, "m3-l2-on", 2, "on", 4400, [3, 4] if m3 == "refused" else [3, 4, 5], missed=1)
    if m3 != "missing":
        m3_simple(root, "m3-l4-off", 4, "off", 4700, [7, 41, 42] if nm else [40, 41, 42],
                  missed=9)
        m3_simple(root, "m3-l4-on", 4, "on", 4800, [6, 7, 8], missed=2)
    # m4, at the moderate timing setting and 100 um/s2 unless named.
    #   met:     z error p95: ClearSweep 0.1, 0.1, 0.2 vs Flow B 0.5, 0.6, 0.7 (0.2 < 0.5);
    #            usable frames: ClearSweep 6, 6, 7 vs ramps-dropped 3, 4, 4 (6 > 4): both MET.
    #   not_met: Flow B 0.15, 0.6, 0.7 (0.15 < 0.2: overlap) and ramps-dropped 3, 4, 6
    #            (6 is not below 6): both NOT MET.
    #   refused: Flow B has 2 repeats; ramps-dropped too.
    m4_simple(root, "m4-cs-mod", "clearsweep", "moderate", 5000, [(0.1, 6), (0.1, 6), (0.2, 7)])
    fb = [(0.15, 3), (0.6, 3), (0.7, 3)] if m4 == "not_met" else [(0.5, 3), (0.6, 3), (0.7, 3)]
    fr_ = [(0.1, 3), (0.1, 4), (0.1, 6)] if m4 == "not_met" else [(0.1, 3), (0.1, 4), (0.1, 4)]
    if m4 == "refused":
        fb, fr_ = fb[:2], fr_[:2]
    m4_simple(root, "m4-fb-mod", "flowb", "moderate", 5100, fb)
    m4_simple(root, "m4-fr-mod", "flowb_ramps", "moderate", 5200, fr_)
    # Other settings, never part of a claim: Flow B looking better at 25 um/s2 and timing none.
    # No "large" runs: the claim must not need them.
    m4_simple(root, "m4-fb-mod-25", "flowb", "moderate", 5300, [(0.01, 9)] * 3, accel=25)
    m4_simple(root, "m4-cs-none", "clearsweep", "none", 5400, [(0.1, 6)] * 3)
    if m4 == "odd_timing":   # a ClearSweep condition at a timing setting decisions.md never set
        m4_simple(root, "m4-cs-odd", "clearsweep", "odd", 5600, [(0.1, 6)] * 3)
    # m5. met: every run has 0 lost tiles and 1 fault repeat for its 1 fault.
    #   not_met: hang_holding's 3rd run loses scan position 15.
    #   refused: hang_before has 2 runs.
    for k, kind in enumerate(analyse.FAULT_KINDS):
        n = 2 if (m5 == "refused" and kind == "hang_before") else 5
        for r in range(1, n + 1):
            lost = (15,) if (m5 == "not_met" and kind == "hang_holding" and r == 3) else ()
            m5_run(root, f"m5-{kind}", kind, 6000 + 100 * k, r, 200 + 50 * r, lost=lost)


def write_test_data(folder):
    """The data set `make analysis-test` analyses: every claim MET, plus large-timing m4 runs."""
    folder = Path(folder)
    write_frames(folder / "frames")
    write_reference(folder / "reference-focus.csv")
    write_claim_data(folder / "results")
    m4_simple(folder / "results", "m4-cs-large", "clearsweep", "large", 5500, [(0.3, 5)] * 3)


# ---------------------------------------------------------------- tests

class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.results = self.root / "results"
        self.frames = self.root / "frames"
        self.out = self.root / "out"
        self.reference = self.root / "reference-focus.csv"
        self.results.mkdir()
        write_frames(self.frames)
        write_reference(self.reference)

    def tearDown(self):
        self.tmp.cleanup()

    def analyse(self):
        with redirect_stderr(io.StringIO()):
            return analyse.run(self.results, self.out, self.frames, commit=FAKE_COMMIT,
                               reference=self.reference)

    def only(self, conditions, m):
        self.assertEqual(len(conditions[m]), 1)
        c = conditions[m][0]
        self.assertEqual(len(c.stats), 1)
        return {k: v[0] for k, v in c.stats[0].items()}

    def claim(self, claims, m, i=0):
        return [c for c in claims if c.measurement == m][i]


class TestReference(Base):
    def test_reference_and_numbering(self):
        # See STACKS: the reference file's z per stack, tiles numbered y then x, zea, USAF.
        refs = analyse.References(self.frames, self.reference)
        for tile, z in REF.items():
            self.assertAlmostEqual(refs.ref(tile), z)
        # Blood-tile spacing: 10 steps x 0.05 = 0.5 um.
        self.assertAlmostEqual(refs.spacing(0), 0.5)
        self.assertEqual(refs.name(1), "tile_example 1_0")
        self.assertEqual(refs.rules(), {"four-metric consensus (test)": 3,
                                        "by-eye pick (test)": 2})

    def test_no_focus_metric_in_analyse(self):
        text = Path(analyse.__file__).read_text()
        self.assertNotIn("brenner", text.lower())

    def test_missing_reference_skips_errors(self):
        # Without the file, the peak and final focus errors are empty (None) and tables.md says
        # they were skipped; the claims, which never use the reference, are still worked out.
        self.reference.unlink()
        write_claim_data(self.results)
        err = io.StringIO()
        with redirect_stderr(err):
            conditions, claims = analyse.run(self.results, self.out, self.frames,
                                             commit=FAKE_COMMIT, reference=self.reference)
        self.assertIn("not found: peak errors and final focus errors are skipped", err.getvalue())
        c = conditions["m2"][0]
        self.assertEqual(c.values("abs_final_focus_error_p95_um"), [None] * 3)
        self.assertEqual(conditions["m3"][1].values("abs_peak_error_median_um"), [None] * 3)
        self.assertEqual(conditions["m4"][0].values("abs_peak_error_p95_um"), [None] * 3)
        self.assertEqual({c.outcome for c in claims}, {"MET"})
        text = (self.out / "tables.md").read_text()
        self.assertIn("Peak errors and final focus errors SKIPPED", text)
        self.assertIn("(not found)", text)

    def test_reference_not_a_plane_stops(self):
        rows = [(st, x, y, f"{ref * 0.05:.4f}") for st, x, y, _, ref in STACKS]
        rows[3] = ("zea/8", 0, 0, "302.4")        # between planes 302 and 303
        write_reference(self.reference, rows)
        with self.assertRaisesRegex(analyse.AnalysisError, "302.4 is not a plane of zea/8"):
            analyse.References(self.frames, self.reference)

    def test_reference_missing_stack_stops(self):
        rows = [(st, x, y, f"{ref * 0.05:.4f}") for st, x, y, _, ref in STACKS][:-1]
        write_reference(self.reference, rows)
        with self.assertRaisesRegex(analyse.AnalysisError, "no row for 1 stacks, first USAF/11"):
            analyse.References(self.frames, self.reference)


class TestM2(Base):
    def test_statistics(self):
        # Sweeps (time ms, frames, tile, final error um):
        #   (100, 10, 0, +0.25) (120, 12, 1, -0.5) (110, 11, 2, +0.1) (140, 14, 0, -0.05)
        #   (130, 13, 1, +0.3); plus one EDGE sweep (150 ms, 15 frames, not ok) and one ok sweep
        #   with an out-of-stack scored frame (160 ms, 16 frames, dropped from final error only).
        # Time and frames count every sweep (decisions.md, "Analysis rules"):
        # Times sorted 100 110 120 130 140 150 160: median 130; p95 h = 6 * 0.95 = 5.7 ->
        #   150 + 0.7 * 10 = 157.
        # Frames 10..16: median 13.
        # |error| (5 sweeps) sorted 0.05 0.1 0.25 0.3 0.5: median 0.25; p95 h = 3.8 ->
        #   0.3 + 0.8 * 0.2 = 0.46.
        # The error is true_z_end - ref, with ref 50.5, 60.0, 71.0 for tiles 0, 1, 2: if tiles
        # were numbered x then y, tile 1 and 2's errors would be off by 11 um.
        m2_run(self.results, "m2", "clearsweep", 6.9, 10, 1,
               [(100, 10, 0, 0.25), (120, 12, 1, -0.5), (110, 11, 2, 0.1), (140, 14, 0, -0.05),
                (130, 13, 1, 0.3), (150, 15, 0, 0.0, "edge"), (160, 16, 0, 9.0, "ok", 1)])
        conditions, _ = self.analyse()
        s = self.only(conditions, "m2")
        self.assertEqual(s["sweeps"], 7)
        self.assertEqual(s["sweeps_not_ok"], 1)
        self.assertEqual(s["sweeps_dropped_from_final_error_out_of_stack"], 1)
        self.assertAlmostEqual(s["time_to_focus_median_ms"], 130)
        self.assertAlmostEqual(s["time_to_focus_p95_ms"], 157)
        self.assertAlmostEqual(s["frames_to_focus_median"], 13)
        self.assertAlmostEqual(s["abs_final_focus_error_median_um"], 0.25)
        self.assertAlmostEqual(s["abs_final_focus_error_p95_um"], 0.46)

    def test_pooled_statistics(self):
        # Repeat 1: times 100, 200 ms, errors +0.1, -0.3 (tile 0). Repeat 2: time 300, error 0.2.
        # Per repeat: medians 150 and 300.
        # Pooled (all repeats' values together): times 100 200 300: median 200; p95 h = 2 * 0.95
        #   = 1.9 -> 200 + 0.9 * 100 = 290. |error| 0.1 0.2 0.3: median 0.2; p95 0.2 + 0.9 * 0.1
        #   = 0.29. Sweeps 3. (Not the median of the repeat medians, which would be 225.)
        m2_run(self.results, "m2", "clearsweep", 6.9, 10, 1, [(100, 5, 0, 0.1), (200, 5, 0, -0.3)])
        m2_run(self.results, "m2", "clearsweep", 6.9, 10, 2, [(300, 5, 0, 0.2)])
        conditions, _ = self.analyse()
        c = conditions["m2"][0]
        self.assertEqual(c.values("time_to_focus_median_ms"), [150, 300])
        p = {k: v[0] for k, v in c.pooled.items()}
        self.assertEqual(p["sweeps"], 3)
        self.assertAlmostEqual(p["time_to_focus_median_ms"], 200)
        self.assertAlmostEqual(p["time_to_focus_p95_ms"], 290)
        self.assertAlmostEqual(p["abs_final_focus_error_median_um"], 0.2)
        self.assertAlmostEqual(p["abs_final_focus_error_p95_um"], 0.29)
        summary = (self.out / "summary.csv").read_text()
        self.assertIn("m2,clearsweep; backlash on (6.9 um),all,time_to_focus_p95_ms,290.000,ms",
                      summary)
        self.assertIn("| **all 2 pooled** |", (self.out / "tables.md").read_text())

    def test_grouped_by_stamp_not_folder(self):
        # All files of two repeats written flat into one folder: still 2 runs of 1 condition.
        for r in (1, 2):
            m2_run(self.results, "m2", "clearsweep", 6.9, 10, r, [(100 * r, 5, 0, 0.1)],
                   flat=True)
        conditions, _ = self.analyse()
        self.assertEqual(len(conditions["m2"]), 1)
        self.assertEqual([run.seed for run in conditions["m2"][0].runs], [11, 12])
        self.assertEqual(conditions["m2"][0].values("time_to_focus_median_ms"), [100, 200])


class TestM3(Base):
    def test_statistics(self):
        # Sweep 1: frames (wait ms, missed, status, z_est, true z, naive z, in_fit)
        #   f1 1 0 scored 49.5 49.8 50.0 fit   f2 2 1 scored 50.5 51.0 50.5 fit
        #   (f1's true z 49.8 is below the first plane 50.0, so camd flags it, but by less than
        #   half a plane spacing (0.25): it does not count as out of stack.)
        #   f3 3 0 late                         f4 4 2 scored 50.0 50.1 50.6
        #   late 1, timeouts 0, pings 2, peak 50.0
        # Sweep 2: g1 5 1 scored 50.0 50.0 50.2 fit   g2 6 0 scored 50.4 50.6 50.4 fit
        #   g3 7 0 dark   g4 8 0 scored 51.0 51.0 51.3   g5 30 timeout (no frame)
        #   late 0, timeouts 1, pings 3, peak 50.2
        # Waits sorted 1 2 3 4 5 6 7 8 30 (9 captures): median 5; max 30;
        #   p95 h = 8 * 0.95 = 7.6 -> 8 + 0.6 * 22 = 21.2; p99 h = 7.92 -> 8 + 0.92 * 22 = 28.24.
        # Missed per sweep, leaving out each sweep's first frame (its backlog from before the
        #   sweep: 40 and 1): 1+0+2 = 3 and 0+0+0 = 0 (g5 has no frame): mean 1.5. Counting the
        #   first frames too would give 43 and 1. Late mean 0.5, timeouts 0.5.
        # Pings in sweeps 2 + 3 = 5; superd's pings_total row 42.
        # Peak error, sweep 1: in_fit shifts 0.3 at 49.5 and 0.5 at 50.5; at 50.0 -> 0.4;
        #   50.0 + 0.4 - ref 50.5 = -0.1. Sweep 2: shifts 0 at 50.0, 0.2 at 50.4; at 50.2 -> 0.1;
        #   50.2 + 0.1 - 50.5 = -0.2. |error| 0.1 0.2: median 0.15; p95 h = 0.95 -> 0.195.
        # z error from the camera timestamp (z_est - true) on scored frames:
        #   -0.3 -0.5 -0.1 0 -0.2 0 -> sorted abs 0 0 0.1 0.2 0.3 0.5: median 0.15;
        #   p95 h = 5 * 0.95 = 4.75 -> 0.3 + 0.75 * 0.2 = 0.45.
        # Naive (z_naive - true): 0.2 -0.5 0.5 0.2 -0.2 0.3 -> sorted abs 0.2 0.2 0.2 0.3 0.5 0.5:
        #   median 0.25; p95 h = 4.75 -> 0.5.
        # inspectd bursts 10 ms and 20 ms: mean 15.
        s1 = sweep(1, [fr(1, missed=40, z=49.5, true=49.8, naive=50.0, fit=1, oos=1),
                       fr(2, missed=1, z=50.5, true=51.0, naive=50.5, fit=1),
                       fr(3, status="late", missed=0, z=52.0, naive=52.0, true=52.0),
                       fr(4, missed=2, z=50.0, true=50.1, naive=50.6)],
                   0, peak=50.0, late=1, pings=2)
        s2 = sweep(2, [fr(5, missed=1, z=50.0, true=50.0, naive=50.2, fit=1),
                       fr(6, missed=0, z=50.4, true=50.6, naive=50.4, fit=1),
                       fr(7, status="dark", z=50.6, naive=50.6, true=50.6),
                       fr(8, missed=0, z=51.0, true=51.0, naive=51.3),
                       fr(30, status="timeout")],
                   0, peak=50.2, timeouts=1, pings=3)
        # inspectd's own camd rows share frame numbers with focusd's; they must not be joined.
        s1[2].append(dict(s1[2][0], client="inspectd", true_z_um=0.0))
        m3_run(self.results, "m3", 2, "off", 10, 1, [s1, s2],
               bursts=[(0, 10**7), (3 * 10**7, 5 * 10**7)], pings_total=42)
        conditions, _ = self.analyse()
        s = self.only(conditions, "m3")
        expect = {"sweeps": 2, "captures": 9, "wait_median_ms": 5, "wait_p95_ms": 21.2,
                  "wait_p99_ms": 28.24, "wait_max_ms": 30, "missed_per_sweep_mean": 1.5,
                  "late_per_sweep_mean": 0.5, "timeouts_per_sweep_mean": 0.5,
                  "superd_pings_during_sweeps": 5, "superd_pings_total": 42,
                  "abs_peak_error_median_um": 0.15, "abs_peak_error_p95_um": 0.195,
                  "abs_z_error_camera_timestamp_median_um": 0.15,
                  "abs_z_error_camera_timestamp_p95_um": 0.45,
                  "abs_z_error_naive_median_um": 0.25, "abs_z_error_naive_p95_um": 0.5,
                  "inspectd_burst_mean_ms": 15,
                  "sweeps_dropped_from_peak_error_out_of_stack": 0}
        for k, v in expect.items():
            self.assertAlmostEqual(s[k], v, msg=k)


    def test_out_of_stack_sweep_kept_for_timing(self):
        # Sweep 1: one scored frame, wait 1 ms, missed 0, pings 1, peak 50.5 with z_est = true
        #   = 50.5 -> peak error 50.5 - ref 50.5 = 0.
        # Sweep 2: a first frame (wait 1 ms, missed 30, its backlog: not counted), then one
        #   scored frame out of stack, wait 9 ms, missed 2, pings 4, peak 51.0 (true 51.4 ->
        #   error 0.9 if it were used). It stays in wait, missed and pings and is left out of
        #   peak error only (decisions.md, "m3 out-of-stack frames").
        # -> sweeps 2, captures 3, max wait 9, mean missed (0 + 2) / 2 = 1, pings 1 + 4 = 5,
        #   dropped from peak error 1, peak error median 0.
        s1 = sweep(1, [fr(1, z=50.5, true=50.5, naive=50.5, fit=1)], 0, peak=50.5, pings=1)
        s2 = sweep(2, [fr(1, missed=30, z=51.0, true=51.0, naive=51.0),
                       fr(9, missed=2, z=51.0, true=51.4, naive=51.0, fit=1, oos=1)], 0,
                   peak=51.0, pings=4)
        m3_run(self.results, "m3", 2, "off", 10, 1, [s1, s2])
        conditions, _ = self.analyse()
        s = self.only(conditions, "m3")
        expect = {"sweeps": 2, "captures": 3, "wait_max_ms": 9, "missed_per_sweep_mean": 1,
                  "superd_pings_during_sweeps": 5,
                  "sweeps_dropped_from_peak_error_out_of_stack": 1,
                  "abs_peak_error_median_um": 0}
        for k, v in expect.items():
            self.assertAlmostEqual(s[k], v, msg=k)
        self.assertIn("| dropped from peak error, out of stack |",
                      (self.out / "tables.md").read_text())


    def test_missed_leaves_out_the_first_frame_only(self):
        # One sweep, captures in seq order: 1 timeout (no frame, no count), 2 frame with missed
        #   25 (the first frame: the backlog since the previous sweep, not counted), 3 late with
        #   missed 1, 4 scored with missed 0, 5 scored with missed 3. Missed = 1 + 0 + 3 = 4.
        #   The rows are written out of seq order; the first frame is found by seq.
        s = sweep(1, [fr(30, status="timeout"),
                      fr(1, missed=25, z=50.5, true=50.5, naive=50.5, fit=1),
                      fr(2, status="late", missed=1, z=50.6, true=50.6, naive=50.6),
                      fr(3, missed=0, z=50.7, true=50.7, naive=50.7, fit=1),
                      fr(4, missed=3, z=50.8, true=50.8, naive=50.8)],
                  0, peak=50.5, timeouts=1, late=1)
        s[1].reverse()
        m3_run(self.results, "m3", 2, "off", 10, 1, [s])
        conditions, _ = self.analyse()
        self.assertAlmostEqual(self.only(conditions, "m3")["missed_per_sweep_mean"], 4)


class TestOutOfStackTolerance(Base):
    """docs/notes/decisions.md, "Out-of-stack tolerance (m24)": a frame counts as out of stack
    only if its true z lies more than half the stack's plane spacing beyond the first or last
    plane. Hand-worked on tile 0 (planes 50.0, 50.5, 51.0: spacing 0.5, half 0.25, so the
    bounds are 49.75 and 51.25; every value used is exact in binary) and zea/8 (tile 3, planes
    300 to 303: spacing 1, half 0.5, bounds 299.5 and 303.5)."""

    def test_bounds_by_hand(self):
        refs = analyse.References(self.frames, self.reference)
        # Exactly half a plane out: not counted, on either side.
        self.assertFalse(refs.out_of_stack(0, 51.25))
        self.assertFalse(refs.out_of_stack(0, 49.75))
        # Just beyond it: counted.
        self.assertTrue(refs.out_of_stack(0, 51.2501))
        self.assertTrue(refs.out_of_stack(0, 49.7499))
        # Inside the planes, and between the edge plane and the bound: not counted.
        self.assertFalse(refs.out_of_stack(0, 50.5))
        self.assertFalse(refs.out_of_stack(0, 51.1))
        # zea/8: half of a 1 um spacing.
        self.assertFalse(refs.out_of_stack(3, 303.5))
        self.assertTrue(refs.out_of_stack(3, 303.5001))
        self.assertFalse(refs.out_of_stack(3, 299.5))
        self.assertTrue(refs.out_of_stack(3, 299.4999))

    def test_sweeps_dropped_only_past_the_tolerance(self):
        # Measurement 3, tile 0, ref 50.5. All frames are in_fit with z_est = true z, so each
        # sweep's shift is 0 and its peak error is peak - 50.5.
        # Sweep 1: true z 49.75 and 51.25, both exactly half a plane out; camd flags both
        #   (beyond the planes), but neither counts: kept, peak 50.6 -> error +0.1.
        # Sweep 2: true z 50.5 and 51.3; 51.3 is 0.3 above the last plane, beyond 0.25: the
        #   sweep has one counted frame and is dropped from peak error.
        # Sweep 3: true z 50.0 and 50.25, inside: kept, peak 50.3 -> error -0.2.
        # -> dropped 1; |peak error| 0.1 and 0.2: median 0.15.
        s1 = sweep(1, [fr(1, z=49.75, true=49.75, naive=49.75, fit=1, oos=1),
                       fr(1, z=51.25, true=51.25, naive=51.25, fit=1, oos=1)], 0, peak=50.6)
        s2 = sweep(2, [fr(1, z=50.5, true=50.5, naive=50.5, fit=1),
                       fr(1, z=51.3, true=51.3, naive=51.3, fit=1, oos=1)], 0, peak=50.9)
        s3 = sweep(3, [fr(1, z=50.0, true=50.0, naive=50.0, fit=1),
                       fr(1, z=50.25, true=50.25, naive=50.25, fit=1)], 0, peak=50.3)
        m3_run(self.results, "m3", 2, "off", 10, 1, [s1, s2, s3])
        conditions, _ = self.analyse()
        s = self.only(conditions, "m3")
        self.assertEqual(s["sweeps"], 3)
        self.assertEqual(s["sweeps_dropped_from_peak_error_out_of_stack"], 1)
        self.assertAlmostEqual(s["abs_peak_error_median_um"], 0.15)
        self.assertIn("more than half the stack's plane spacing", (self.out / "tables.md").read_text())

    def test_m2_one_counted_frame_drops_the_sweep(self):
        # Measurement 2: sweep 2's one frame is 0.3 um above tile 0's last plane (m2_run's oos),
        # so it is dropped from final error; sweep 1 (error +0.25) is kept.
        m2_run(self.results, "m2", "clearsweep", 6.9, 10, 1,
               [(100, 1, 0, 0.25), (100, 1, 0, 9.0, "ok", 1)])
        conditions, _ = self.analyse()
        s = self.only(conditions, "m2")
        self.assertEqual(s["sweeps_dropped_from_final_error_out_of_stack"], 1)
        self.assertAlmostEqual(s["abs_final_focus_error_median_um"], 0.25)

    def test_m4_usable_frames_use_the_tolerance(self):
        # zea/8 (tile 3): frames at true z 303.5 (exactly half out: usable, camd flags it),
        # 303.6 (beyond: not usable) and 302.0 (inside): usable 2; the sweep has one counted
        # frame, so it is dropped from peak error.
        s1 = sweep(1, [fr(1, z=303.5, true=303.5, naive=303.5, fit=1, oos=1, plane=303.0),
                       fr(1, z=303.6, true=303.6, naive=303.6, fit=1, oos=1, plane=303.0),
                       fr(1, z=302.0, true=302.0, naive=302.0, fit=1, plane=302.0)], 3, peak=302.5)
        m4_run(self.results, "m4", "clearsweep", 100, "moderate", 10, 1, [s1])
        conditions, _ = self.analyse()
        s = self.only(conditions, "m4")
        self.assertEqual(s["usable_frames_per_sweep_median"], 2)
        self.assertEqual(s["sweeps_dropped_from_peak_error_out_of_stack"], 1)

    def test_counted_frame_camd_did_not_flag_stops(self):
        # camd flags every true z beyond the planes, so a frame 0.3 um out without the flag
        # means the frames index and the run disagree: the analysis stops.
        s1 = sweep(1, [fr(1, z=51.3, true=51.3, naive=51.3, fit=1, oos=0)], 0, peak=51.0)
        m3_run(self.results, "m3", 2, "off", 10, 1, [s1])
        with self.assertRaises(analyse.AnalysisError) as e:
            self.analyse()
        self.assertIn("camd did not flag it out of stack", str(e.exception))


class TestOlderScandTile(Base):
    def test_older_scand_tile_file_is_read(self):
        # A scand-tile file written before task 24 (no centre_offset_um column) gives the same
        # measurement 2 numbers as the new layout.
        specs = [(100, 10, 0, 0.25), (120, 12, 1, -0.5), (110, 11, 2, 0.1)]
        m2_run(self.results, "m2", "clearsweep", 6.9, 10, 1, specs)
        new, _ = self.analyse()
        path = self.results / "m2-r1" / "scand-tile.csv"
        lines = path.read_text().split("\n")
        head = ",".join(FORMATS["scand-tile"])
        older = ",".join(check_results.OLDER_COLUMNS["scand-tile"][0])
        i = lines.index(head)
        lines[i] = older
        for k in range(i + 1, len(lines)):
            if lines[k] and not lines[k].startswith("#"):
                self.assertTrue(lines[k].endswith(","))   # centre_offset_um left empty
                lines[k] = lines[k][:-1]
        path.write_text("\n".join(lines))
        self.assertNotIn("centre_offset_um", path.read_text())
        old, _ = self.analyse()
        self.assertEqual(self.only(old, "m2"), self.only(new, "m2"))


class TestM4(Base):
    def test_statistics(self):
        # zea (tile 3, ref 302.0). Sweep 1: scored frames (z_est, true): (300.0, 300.2)
        #   (301.0, 301.4) (302.0, 302.3), errors -0.2 -0.4 -0.3; plus one 'ramp' frame (not
        #   scored). Shift = mean = -0.3; remainders 0.1 -0.1 0. Usable 3. Peak 301.5, in_fit
        #   frames 2 and 3 with shifts 0.4 and 0.3 -> 0.35 at 301.5: 301.85 - 302 = -0.15.
        # Sweep 2: (303.0, 303.0) and (304.0, 303.6, out of stack: 0.6 above the last plane 303,
        #   more than half the 1 um spacing), errors 0 and 0.4; shift 0.2; remainders -0.2 0.2;
        #   usable 1. Its frames stay in z error (decisions.md); it is ok
        #   with a peak, but holds an out-of-stack frame, so it is dropped from peak error:
        #   dropped count 1.
        # |error| sorted 0 0.2 0.3 0.4 0.4: median 0.3; p95 h = 3.8 -> 0.4.
        # |shift| 0.3 0.2: median 0.25; p95 h = 0.95 -> 0.2 + 0.95 * 0.1 = 0.295.
        # |remainder| sorted 0 0.1 0.1 0.2 0.2: median 0.1; p95 0.2.
        # |peak error| 0.15 only: median and p95 0.15. Usable 3 and 1: median 2.
        s1 = sweep(1, [fr(1, z=300.0, true=300.2, naive=300.0, plane=300.0),
                       fr(1, z=301.0, true=301.4, naive=301.0, fit=1, plane=301.0),
                       fr(1, z=302.0, true=302.3, naive=302.0, fit=1, plane=302.0),
                       fr(1, status="ramp", z=303.0, naive=303.0, true=303.0, plane=303.0)],
                   3, peak=301.5)
        s2 = sweep(2, [fr(1, z=303.0, true=303.0, naive=303.0, fit=1, plane=303.0),
                       fr(1, z=304.0, true=303.6, naive=304.0, fit=1, oos=1, plane=303.0)],
                   3, peak=303.5)
        m4_run(self.results, "m4", "clearsweep", 100, "moderate", 10, 1, [s1, s2])
        conditions, _ = self.analyse()
        s = self.only(conditions, "m4")
        expect = {"sweeps": 2, "scored_frames": 5, "abs_z_error_median_um": 0.3,
                  "abs_z_error_p95_um": 0.4, "abs_shift_median_um": 0.25,
                  "abs_shift_p95_um": 0.295, "abs_remainder_median_um": 0.1,
                  "abs_remainder_p95_um": 0.2, "abs_peak_error_median_um": 0.15,
                  "abs_peak_error_p95_um": 0.15, "usable_frames_per_sweep_median": 2,
                  "sweeps_dropped_from_peak_error_out_of_stack": 1}
        for k, v in expect.items():
            self.assertAlmostEqual(s[k], v, msg=k)

    def test_wrong_tile_numbering_stops(self):
        # A camd-frame plane that is not a plane of its tile means the numbering is wrong.
        s = sweep(1, [fr(1, z=300.0, true=300.0, naive=300.0, plane=55.5)], 3, peak=300.0)
        m4_run(self.results, "m4", "clearsweep", 100, "moderate", 10, 1, [s])
        with self.assertRaisesRegex(analyse.AnalysisError, "tile numbering"):
            self.analyse()

    def test_in_fit_frame_without_camd_row_stops(self):
        # A late frame marked in_fit whose camd-frame row is missing: a clear AnalysisError.
        s = sweep(1, [fr(1, z=301.0, true=301.0, naive=301.0, fit=1, plane=301.0),
                      fr(1, status="late", z=302.0, naive=302.0, fit=1, plane=302.0)],
                  3, peak=301.5)
        s[2].pop()                      # drop the late frame's camd-frame row
        m4_run(self.results, "m4", "clearsweep", 100, "moderate", 10, 1, [s])
        with self.assertRaisesRegex(analyse.AnalysisError,
                                    "sweep 1 capture 2 .* in_fit = 1 but no camd-frame row"):
            self.analyse()

    def test_timing_name(self):
        # Names come from decisions.md's values, (cmd_delay_ms, ts_offset_ms, ts_jitter_ms):
        # none (0, 0, 0), moderate (10, 10, 2), large (30, 30, 5); anything else is not decided.
        class C:
            def __init__(self, t):
                self.t = dict(zip(analyse.TIMING_KEYS, t))

            def fnum(self, k):
                return float(self.t[k])
        self.assertEqual(analyse.timing_name(C((10, 10, 2))), "moderate")
        self.assertEqual(analyse.timing_name(C((30, 30, 5))), "large")
        self.assertEqual(analyse.timing_name(C((0, 0, 0))), "none")
        self.assertEqual(analyse.timing_name(C((10, 2, 10))), "not a decided setting")


class TestM5(Base):
    def test_statistics(self):
        # Run 1: one crash at t = 10 s, scan_resumed 250 ms later (in another file than the
        #   fault_start: merged on t_ns). Scan positions 1..20 all done; position 10 has one
        #   fault_repeat, position 5 one edge_retry. -> faults 1, resume 250 ms, lost 0,
        #   fault repeats 1, EDGE retries 1.
        # Run 2: as run 1 but resumed after 400 ms and position 15 has no rows: lost 1.
        # Over both runs: time to resume median (250 + 400) / 2 = 325, max 400.
        m5_run(self.results, "m5", "crash", 10, 1, 250, edge_at=5)
        m5_run(self.results, "m5", "crash", 10, 2, 400, lost=(15,))
        conditions, _ = self.analyse()
        c = conditions["m5"][0]
        self.assertEqual(c.values("faults"), [1, 1])
        self.assertEqual(c.values("time_to_resume_max_ms"), [250, 400])
        self.assertEqual(c.values("tiles_lost"), [0, 1])
        self.assertEqual(c.values("fault_repeats"), [1, 1])
        self.assertEqual(c.values("edge_retries"), [1, 0])
        k = {n: v[0] for n, v in c.pooled.items()}
        self.assertAlmostEqual(k["time_to_resume_median_ms"], 325)
        self.assertAlmostEqual(k["time_to_resume_max_ms"], 400)
        self.assertEqual(k["tiles_lost"], 1)
        self.assertEqual(k["fault_repeats"], 2)

    def test_repeat_not_at_fault_position_fails(self):
        # The fault is at position 10 (csctl.fault_scan_pos), but the fault_repeat row is at
        # position 11: counted as 1 repeat not at the faulted position, and the run fails.
        m5_run(self.results, "m5", "crash", 10, 1, 250, repeat_at=11)
        conditions, _ = self.analyse()
        c = conditions["m5"][0]
        self.assertEqual(c.values("fault_repeats_not_at_fault_scan_pos"), [1])
        self.assertEqual(c.values("tiles_lost"), [0])
        self.assertFalse(analyse.run_passes_m5(c.stats[0]))

    def test_fault_without_resume_fails(self):
        # One fault_start and no scan_resumed: faults 1, resumes 0, so the run fails even
        # though no tile is lost and the fault repeat is in place.
        m5_run(self.results, "m5", "crash", 10, 1, 250, resumed=False)
        conditions, _ = self.analyse()
        c = conditions["m5"][0]
        self.assertEqual((c.values("faults"), c.values("resumes")), ([1], [0]))
        self.assertEqual(c.values("tiles_lost"), [0])
        self.assertFalse(analyse.run_passes_m5(c.stats[0]))

    def test_duplicate_scan_pos_attempt_stops(self):
        m5_run(self.results, "m5", "crash", 10, 1, 250)
        p = self.results / "m5-r1" / "scand-tile.csv"
        lines = p.read_text().split("\n")
        row = next(l for l in lines if l.startswith("3,"))
        lines.insert(lines.index(row), row)
        p.write_text("\n".join(lines))
        with self.assertRaisesRegex(analyse.AnalysisError, "scan_pos 3 attempt 1 twice"):
            self.analyse()


class TestClaims(Base):
    def outcomes(self, **kw):
        write_claim_data(self.results, **kw)
        _, claims = self.analyse()
        return {(c.measurement, i): c for i, c in enumerate(claims)}

    def check(self, kw, m, outcome):
        claims = self.outcomes(**kw)
        got = [c for (mm, _), c in claims.items() if mm == m]
        for c in got:
            self.assertEqual(c.outcome, outcome, c.line())
        return got

    # Hand working for each case is in write_claim_data's comments.
    def test_m2_met(self):
        c = self.check({}, "m2", "MET")[0]
        self.assertIn("[100.000, 110.000, 120.000]", c.numbers)
        self.assertIn("ClearSweep's are lower", c.note)
        self.assertIn("Sweeps not ending ok, per repeat: ClearSweep [0, 0, 0], stop-and-go "
                      "[0, 0, 0]", c.numbers)

    def test_m2_not_ok_counted_and_timed(self):
        # A 4th sweep, EDGE, of 500 ms in ClearSweep's repeat 3: it counts in time to focus, so
        # repeat 3's times are 120 and 500: p95 h = 0.95 -> 120 + 0.95 * 380 = 481 > 200:
        # overlap, NOT MET; and its not-ok count shows: ClearSweep [0, 0, 1].
        write_claim_data(self.results)
        shutil.rmtree(self.results / "m2-cs-on-r3")
        m2_run(self.results, "m2-cs-on", "clearsweep", 6.9, 1000, 3,
               [(120, 5, 0, 0.1), (500, 5, 0, 0.0, "edge")])
        _, claims = self.analyse()
        c = self.claim(claims, "m2")
        self.assertEqual(c.outcome, "NOT MET")
        self.assertIn("ClearSweep p95s [100.000, 110.000, 481.000]", c.numbers)
        self.assertIn("ClearSweep [0, 0, 1]", c.numbers)

    def test_m2_not_met(self):
        self.check({"m2": "not_met"}, "m2", "NOT MET")

    def test_m2_refused(self):
        self.check({"m2": "refused"}, "m2", "REFUSED")

    def test_m3_met(self):
        c = self.check({}, "m3", "MET")[0]
        self.assertIn("4 of 4", c.numbers)

    def test_m3_not_met(self):
        c = self.check({"m3": "not_met"}, "m3", "NOT MET")[0]
        self.assertIn("1 of 4", c.numbers)

    def test_m3_refused(self):
        self.check({"m3": "refused"}, "m3", "REFUSED")

    def test_m3_missing_level_refused(self):
        c = self.check({"m3": "missing"}, "m3", "REFUSED")[0]
        self.assertIn("Found 0 conditions for load 4.000 x T, inheritance off", c.note)

    def test_m3_cost_and_capture_flag(self):
        # Cost at 1 x T: see write_claim_data: median(1, 1.5, 3.5) = 1.5 ms. At 0.5 x T:
        # on 1.5, 2, 2.5 - none 1, 1.5, 0.5 = 0.5, 0.5, 2 -> median 0.5.
        # Every test repeat has 1 capture, under 1,000: 9 conditions x 3 = 27 flagged.
        write_claim_data(self.results)
        conditions, _ = self.analyse()
        costs = {load: cost for load, cost, _ in analyse.m3_costs(conditions["m3"])}
        self.assertAlmostEqual(costs[1.0], 1.5)
        self.assertAlmostEqual(costs[0.5], 0.5)
        text = (self.out / "tables.md").read_text()
        self.assertIn("| 1.000 x T | 1.500 | – |", text)
        self.assertIn("FLAG: 27 repeats have fewer than 1,000 captures", text)
        self.assertIn("m3,inspectd 1.000 x T,all,cost_with_inheritance_on_p95_ms,1.500,ms",
                      (self.out / "summary.csv").read_text())

    def test_m3_1000_captures_not_flagged(self):
        s = sweep(1, [fr(1, z=50.5, naive=50.5, true=50.5, fit=1)] * 1000, 0, peak=50.5)
        m3_run(self.results, "m3", 1, "on", 10, 1, [s])
        conditions, _ = self.analyse()
        self.assertEqual(analyse.m3_low_captures(conditions["m3"]), [])

    def test_m4_met(self):
        z, u = self.check({}, "m4", "MET")
        self.assertIn("ClearSweep [0.100, 0.100, 0.200]; plain Flow B [0.500, 0.600, 0.700]",
                      z.numbers)
        self.assertIn("ClearSweep [6.000, 6.000, 7.000]; ramps-dropped [3.000, 4.000, 4.000]",
                      u.numbers)

    def test_m4_not_met(self):
        self.check({"m4": "not_met"}, "m4", "NOT MET")

    def test_m4_refused(self):
        self.check({"m4": "refused"}, "m4", "REFUSED")

    def test_m4_claim_names_statistic(self):
        z, _ = self.check({}, "m4", "MET")
        self.assertIn("p95 of the total absolute per-frame z error", z.line())

    def test_m4_undecided_timing_refused(self):
        # A condition at (5, 2, 1), none of decisions.md's settings: both m4 claims REFUSED.
        z, u = self.check({"m4": "odd_timing"}, "m4", "REFUSED")
        self.assertIn("(5, 2, 1)", z.note)

    def test_m5_met(self):
        self.check({}, "m5", "MET")

    def test_m5_not_met(self):
        c = self.check({"m5": "not_met"}, "m5", "NOT MET")[0]
        self.assertIn("hang_holding: lost [0, 0, 1, 0, 0]", c.numbers)

    def test_m5_refused(self):
        self.check({"m5": "refused"}, "m5", "REFUSED")


class TestOutput(Base):
    def test_tables_and_summary(self):
        write_claim_data(self.results)
        self.analyse()
        tables = (self.out / "tables.md").read_text().splitlines()
        self.assertEqual(tables[0], f"git_commit: {FAKE_COMMIT}")
        # Input files are listed relative to the results folder: no machine paths.
        files = sorted(str(p.relative_to(self.results)) for p in self.results.rglob("*.csv"))
        listed = [l for l in tables if l.startswith("input: ")]
        self.assertEqual(sorted(l.split(" ")[1] for l in listed), files)
        self.assertEqual(sum(1 for l in tables if "**Claim (" in l), 5)
        self.assertTrue(all("MET" in l for l in tables if "**Claim (" in l))
        self.assertTrue(any("plane spacing (0.500" in l for l in tables))
        self.assertIn(f"reference file: {analyse.shown(self.reference)}", tables)
        n = len(files)
        self.assertTrue(any(l.startswith(f"WARNING: {n} of {n} input files are labelled "
                                         "'TEST DATA'") for l in tables))
        summary = (self.out / "summary.csv").read_text().splitlines()
        self.assertEqual(summary[0], f"# git_commit: {FAKE_COMMIT}")
        self.assertIn("measurement,condition,repeat_seed,statistic,value,unit", summary)

    def test_not_met_wording(self):
        write_claim_data(self.results, m2="not_met")
        self.analyse()
        text = (self.out / "tables.md").read_text()
        self.assertIn("**Claim (m2): NOT MET, reported as measured.**", text)

    def test_plots(self):
        try:
            import matplotlib  # noqa: F401
        except ImportError:
            self.skipTest("matplotlib not installed")
        write_claim_data(self.results)
        self.analyse()
        for name in analyse.PLOT_FILES:
            self.assertTrue((self.out / name).is_file(), name)

    def test_unlabelled_run_not_used(self):
        m2_run(self.results, "m2", "clearsweep", 6.9, 10, 1, [(100, 5, 0, 0.1)])
        for p in self.results.rglob("*.csv"):
            p.write_text(p.read_text().replace("# config: # m2: ", "# config: # x: "))
        conditions, _ = self.analyse()
        self.assertEqual(conditions["m2"], [])
        self.assertIn("Runs not used", (self.out / "tables.md").read_text())


class TestRefusals(Base):
    def stop_message(self):
        """Run main(); return (exit code, stderr text)."""
        err = io.StringIO()
        with redirect_stderr(err), redirect_stdout(io.StringIO()):
            code = analyse.main(["--results", str(self.results), "--frames", str(self.frames),
                                 "--reference", str(self.reference), "--out", str(self.out)])
        return code, err.getvalue()

    def test_identical_copy_refused_naming_both(self):
        # An m2 run folder and an m5 run folder each copied whole into rerun/: every copied file
        # has the same config, seed and contents as its original. Refused, both paths named.
        write_claim_data(self.results)
        for name in ("m2-cs-on-r1", "m5-crash-r1"):
            shutil.copytree(self.results / name, self.results / "rerun" / name)
        code, err = self.stop_message()
        self.assertEqual(code, 1)
        for name, f in (("m2-cs-on-r1", "focusd-sweep.csv"), ("m5-crash-r1", "scand-tile.csv")):
            self.assertIn(f"{self.results / name / f} and {self.results / 'rerun' / name / f}",
                          err)
        self.assertIn("have identical contents", err)
        self.assertFalse(self.out.exists())

    def test_rerun_with_different_contents_refused_naming_both(self):
        # m2-cs-on repeat 1 run again into rerun/: same config and seed, same file names, but
        # focusd-sweep.csv differs (another time). Both focusd-sweep paths are named as a rerun.
        write_claim_data(self.results)
        src = self.results / "m2-cs-on-r1"
        dst = self.results / "rerun" / "m2-cs-on-r1"
        shutil.copytree(src, dst)
        p = dst / "focusd-sweep.csv"
        lines = p.read_text().split("\n")
        cols = lines[[l.startswith("sweep_id,") for l in lines].index(True)].split(",")
        i = cols.index("t_reply_ns")
        for n, l in enumerate(lines):
            if l.startswith("1,"):
                f = l.split(",")
                f[i] = str(int(f[i]) + 1)
                lines[n] = ",".join(f)
        p.write_text("\n".join(lines))
        code, err = self.stop_message()
        self.assertEqual(code, 1)
        self.assertIn("same format and file name but different contents", err)
        self.assertIn(f"{src / 'focusd-sweep.csv'} and {p}", err)
        self.assertFalse(self.out.exists())

    def test_non_numeric_field_stops_and_removes_old_output(self):
        # A good run writes out/; then pings in one focusd-sweep row is "x" (check_results counts
        # fields, not numbers). AnalysisError naming the run and its files; old output removed.
        write_claim_data(self.results)
        self.analyse()
        p = self.results / "m3-l1-on-r1" / "focusd-sweep.csv"
        lines = p.read_text().split("\n")
        n = next(k for k, l in enumerate(lines) if l.startswith("1,"))
        lines[n] = lines[n].rsplit(",", 1)[0] + ",x"
        p.write_text("\n".join(lines))
        code, err = self.stop_message()
        self.assertEqual(code, 1)
        self.assertIn("run m3-l1-on-r1.conf (seed 4201) (m3): a field could not be read "
                      "(ValueError", err)
        self.assertIn(str(p), err)
        self.assertIn("output files of an earlier run", err)
        self.assertEqual([x.name for x in self.out.iterdir()], [])

    def renamed_copy(self, name):
        """Copy run folder `name` to renamed/, with its config file renamed in every stamp."""
        src = self.results / name
        dst = self.results / "renamed" / name
        dst.mkdir(parents=True)
        for f in src.iterdir():
            (dst / f.name).write_text(f.read_text().replace(
                f"# config_file: {name}.conf", f"# config_file: {name}-copy.conf"))

    def test_renamed_copy_refused_m2(self):
        # m2-cs-on repeat 3 replaced by a renamed copy of repeat 1: still 3 runs, but two share
        # seed 1001 and run.repeat 1. Refused, both config files named.
        write_claim_data(self.results)
        shutil.rmtree(self.results / "m2-cs-on-r3")
        self.renamed_copy("m2-cs-on-r1")
        code, err = self.stop_message()
        self.assertEqual(code, 1)
        self.assertIn("m2-cs-on-r1.conf and m2-cs-on-r1-copy.conf (seed 1001 and 1001, "
                      "run.repeat 1 and 1)", err)
        self.assertFalse(self.out.exists())

    def test_renamed_copy_refused_m5(self):
        write_claim_data(self.results)
        self.renamed_copy("m5-hang_before-r2")
        code, err = self.stop_message()
        self.assertEqual(code, 1)
        self.assertIn("m5-hang_before-r2.conf and m5-hang_before-r2-copy.conf", err)

    def test_stop_removes_old_output(self):
        # A good run writes out/; then a broken input stops the next run, which removes the old
        # output files and says so.
        write_claim_data(self.results)
        self.analyse()
        self.assertTrue((self.out / "tables.md").exists())
        bad = next(self.results.rglob("focusd-sweep.csv"))
        bad.write_text(bad.read_text().replace("# pings: 0\n", ""))
        code, err = self.stop_message()
        self.assertEqual(code, 1)
        self.assertIn("output files of an earlier run", err)
        self.assertEqual([p.name for p in self.out.iterdir()], [])

    def test_two_camd_instances_are_one_run(self):
        # camd restarted: its frames are in two files with different names (start times). Both
        # belong to the run; nothing is refused, and both files' frames are joined.
        s = sweep(1, [fr(1, z=50.0, true=50.0, naive=50.0, fit=1),
                      fr(1, z=51.0, true=51.0, naive=51.0, fit=1)], 0, peak=50.5)
        t = tables_of([s])
        rows = t.pop(f"camd-frame-{T0}")[1]
        t["camd-frame-111"] = ("camd-frame", rows[:1])
        t["camd-frame-222"] = ("camd-frame", rows[1:])
        write_run(self.results, "m3", "m3", {"inspectd.load_t": 1, "camd.inheritance": "on"},
                  10, 1, t)
        conditions, _ = self.analyse()
        self.assertEqual(conditions["m3"][0].values("captures"), [2])
        # The same camd file name twice in one run is a copy: refused.
        twin = self.results / "copy" / "camd-frame-111.csv"
        twin.parent.mkdir()
        twin.write_text((self.results / "m3-r1" / "camd-frame-111.csv").read_text())
        with self.assertRaisesRegex(analyse.AnalysisError, "identical contents.*\\n.*"
                                    "camd-frame-111.csv and "):
            self.analyse()

    def test_four_repeats_refused(self):
        # A 4th repeat of ClearSweep, backlash on: exactly 3 are needed, so m2 is REFUSED.
        write_claim_data(self.results)
        m2_run(self.results, "m2-cs-on", "clearsweep", 6.9, 1000, 4, [(105, 5, 0, 0.1)])
        _, claims = self.analyse()
        c = self.claim(claims, "m2")
        self.assertEqual(c.outcome, "REFUSED")
        self.assertIn("has 4 repeats; the plan needs 3", c.note)

    def test_six_runs_refused_m5(self):
        write_claim_data(self.results)
        m5_run(self.results, "m5-crash", "crash", 6000, 6, 250)
        _, claims = self.analyse()
        self.assertEqual(self.claim(claims, "m5").outcome, "REFUSED")

    def test_failed_check_writes_nothing(self):
        write_claim_data(self.results)
        bad = next(self.results.rglob("focusd-sweep.csv"))
        bad.write_text(bad.read_text().replace("# pings: 0\n", ""))
        err = io.StringIO()
        with redirect_stderr(err), redirect_stdout(io.StringIO()):
            code = analyse.main(["--results", str(self.results), "--frames", str(self.frames),
                                 "--reference", str(self.reference), "--out", str(self.out)])
        self.assertEqual(code, 1)
        self.assertIn("check_results.py found 1 problems", err.getvalue())
        self.assertIn("nothing was written", err.getvalue())
        self.assertIn(str(bad), err.getvalue())
        self.assertFalse(self.out.exists())

    def test_refuses_out_in_results(self):
        write_claim_data(self.results)
        with self.assertRaisesRegex(analyse.AnalysisError, "never writes there"):
            analyse.run(self.results, analyse.REPO / "results" / "analysis", self.frames,
                        commit=FAKE_COMMIT, reference=self.reference)
        self.assertFalse((analyse.REPO / "results" / "analysis").exists())

    def test_missing_condition_key_stops(self):
        write_run(self.results, "m3", "m3", {"inspectd.load_t": 1}, 10, 1,
                  tables_of([sweep(1, [fr(1, z=50.5, naive=50.5, fit=1)], 0, peak=50.5)]))
        with self.assertRaisesRegex(analyse.AnalysisError, "camd.inheritance"):
            self.analyse()


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--write":
        write_test_data(sys.argv[2])
        print(f"test_analyse.py: wrote TEST DATA, not a measurement, to {sys.argv[2]}")
        return 0
    unittest.main()


if __name__ == "__main__":
    sys.exit(main())
