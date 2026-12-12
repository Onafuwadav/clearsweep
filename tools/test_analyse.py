#!/usr/bin/env python3
# Tests for analyse.py on made-up TEST DATA CSVs, worked by hand; --write DIR feeds analysis-test.
import io
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# noqa: E402
import analyse
# noqa: E402
import check_results

# not a real commit
FAKE_COMMIT = "0123456789abcdef0123456789abcdef01234567"
TEST_LINE = "TEST DATA, not a measurement"
FORMATS = check_results.load_formats()

# ---- test frames and reference: tiles 0 (0_0) ref 50.5, 1 (1_0) ref 60.0, 2 (0_1) ref 71.0, zea/8
# ref 302.0, USAF/11 ref 400.0; numbered x then y, tile 1 would be 0_1 and the m2 test would fail.
STACKS = [
    ("tile_example", 0, 0, [1000, 1010, 1020], 1010),
    ("tile_example", 1, 0, [1200, 1210, 1220], 1200),
    ("tile_example", 0, 1, [1400, 1410, 1420], 1420),
    ("zea/8", 0, 0, [6000, 6020, 6040, 6060], 6040),
    ("USAF/11", 0, 0, [8000, 8050], 8000),
]
REF = {0: 50.5, 1: 60.0, 2: 71.0, 3: 302.0, 4: 400.0}


# Write a frames folder's index.txt as tools/convert.py lays it out (no image files).
def write_frames(folder):
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    lines = ["# Test index for tools/test_analyse.py. TEST DATA, not a measurement.",
             "# um_per_step: 0.05"]
    for stack, x, y, planes, _ in STACKS:
        for p, steps in enumerate(planes):
            rel = f"{stack}/{x}_{y}/{steps}.raw" if stack == "tile_example" else f"{stack}/{steps}.raw"
            lines.append(f"{stack} {x} {y} {p} {steps} {steps * 0.05:.4f} 6 2 {rel}")
    (folder / "index.txt").write_text("\n".join(lines) + "\n")


# path, rows [(stack, tile_x, tile_y, z_um)] -> a made-up reference table, the layout analyse.py
# reads; default rows are every stack's reference z above.
def write_reference(path, rows=None):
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


# The process that writes a file: by format, or for fault-log by the stem fault-log-<p>-...
def writer_of(stem, fmt):
    return stem.split("-")[2] if fmt == "fault-log" else WRITER[fmt]


# A stamped CSV's text with the format's columns; absent fields empty.
def stamped(fmt, config_file, config, seed, rows, pings=0, writer="test_analyse"):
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


# tables {file stem: (format, rows)} -> one run's files in root/<name>-r<repeat>/<stem>.csv,
# or straight in root with flat=True.
def write_run(root, measurement, name, settings, base, repeat, tables, flat=False):
    config_file = f"{name}-r{repeat}.conf"
    config = [f"# {measurement}: {TEST_LINE}", f"run.base_seed = {base}", f"run.repeat = {repeat}"]
    config += [f"{k} = {v}" for k, v in settings.items()]
    folder = Path(root) if flat else Path(root) / f"{name}-r{repeat}"
    folder.mkdir(parents=True, exist_ok=True)
    for stem, (fmt, rows) in tables.items():
        fname = f"{name}-r{repeat}-{stem}.csv" if flat else f"{stem}.csv"
        (folder / fname).write_text(stamped(fmt, config_file, config, base + repeat, rows,
                                            writer=writer_of(stem, fmt)))


# camd's clock_t0_ns in every test run
T0 = 5


# One capture attempt for sweep(). z, naive and true are z_est, z_naive and true z (um).
def fr(wait, status="scored", missed=0, z=None, naive=None, true=None, fit=0, oos=0, plane=None):
    return dict(wait=wait, status=status, missed=missed, z=z, naive=naive, true=true, fit=fit,
                oos=oos, plane=plane)


# Rows for one sweep: (focusd-sweep row, focusd-frame rows, camd-frame rows).
def sweep(sid, frames, tile, method="clearsweep", status="ok", peak=None, late=0, timeouts=0,
          pings=0, final_t0=None):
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


# {stem: (format, rows)} for a list of sweep() results, plus any extra tables.
def tables_of(sweeps, extra=None):
    t = {"focusd-sweep": ("focusd-sweep", [s[0] for s in sweeps]),
         "focusd-frame": ("focusd-frame", [r for s in sweeps for r in s[1]]),
         f"camd-frame-{T0}": ("camd-frame", [r for s in sweeps for r in s[2]])}
    t.update(extra or {})
    return t


# ---- measurement 2 runs

# specs: list of (time_ms, frames_captured, tile, final error um[, status[, oos]]).
def m2_run(root, name, method, backlash, base, repeat, specs, flat=False):
    sweeps, moves, tiles = [], [], []
    for i, sp in enumerate(specs, 1):
        ms, nframes, tile, err = sp[:4]
        status = sp[4] if len(sp) > 4 else "ok"
        oos = sp[5] if len(sp) > 5 else 0
        t_req = i * 10**9
        # z targets around the reference: take-up down and up, the sweep (one sweep move, or
        # stop-and-go's steps), then the final approach down and up to the reference
        zs = [-3, -2] + ([-1, 0, 1, 2] if method == "stopgo" else [2]) + [-3, 0]
        final_t0 = t_req + len(zs) * 10**6
        # An out-of-stack frame lies 0.3 um above the tile's last plane: beyond the tolerance
        # of half a plane spacing (0.25 um on these tiles), so it counts.
        true = round(max(STACKS[tile][3]) * 0.05 + 0.3, 6) if oos else None
        frames = [fr(1, z=REF[tile], naive=REF[tile], true=true, fit=1, oos=oos)]
        frames += [fr(1, status="late") for _ in range(nframes - 1)]
        s = sweep(i, frames, tile, method=method, status=status, peak=REF[tile], final_t0=final_t0)
        s[0]["t_reply_ns"] = s[0]["t_request_ns"] + int(round(ms * 1e6))
        sweeps.append(s)
        if status == "ok":
            moves.append({"t0_ns": t_req - 10**8, "kind": "move_xy", "tile": tile})
            for k, dz in enumerate(zs[:-1], 1):
                kind = "sweep" if method != "stopgo" and k == 3 else "move"
                moves.append({"t0_ns": t_req + k * 10**6, "kind": kind, "tile": tile,
                              "z_target_um": REF[tile] + dz, "true_z_end_um": REF[tile] + dz})
            moves.append({"t0_ns": final_t0, "kind": "move", "tile": tile,
                          "z_target_um": REF[tile], "true_z_end_um": round(REF[tile] + err, 6)})
        tiles.append({"scan_pos": i, "tile": tile, "attempt": 1, "reason": "first",
                      "sweep_id": i, "t_start_ns": 0, "t_end_ns": 1, "status": status,
                      "peak_z_um": REF[tile] if status == "ok" else None,
                      "tile_result": "done" if status == "ok" else "flagged", "pings": 0})
    # speeds high enough that every planned move fits in the 1 ms between commands
    settings = {"scand.method": method, "staged.backlash_um": backlash,
                "staged.speed_um_s": 10**6, "staged.accel_um_s2": 0,
                "focusd.sweep_speed_um_s": 10**6}
    write_run(root, "m2", name, settings, base, repeat,
              tables_of(sweeps, {"staged-move": ("staged-move", moves),
                                 "scand-tile": ("scand-tile", tiles)}), flat=flat)


# ---- measurement 3 runs

def m3_run(root, name, load, inh, base, repeat, sweeps, bursts=(), pings_total=None):
    extra = {"inspectd-burst": ("inspectd-burst",
                                [{"seq": i, "t_start_ns": a, "t_end_ns": b}
                                 for i, (a, b) in enumerate(bursts, 1)])}
    if pings_total is not None:
        extra["fault-log-superd"] = ("fault-log", [{"t_ns": 1, "process": "superd",
                                                    "event": "pings_total", "value": pings_total}])
    write_run(root, "m3", name, {"inspectd.load_t": load, "camd.inheritance": inh}, base, repeat,
              tables_of(sweeps, extra))


# One run per wait (repeats 1, 2, ...), each one sweep of two captures, so its p95 wait is that
# value; the first frame's backlog of 50 missed is not counted, the second reports `missed`.
def m3_simple(root, name, load, inh, base, waits, missed=0):
    for r, w in enumerate(waits, 1):
        s = sweep(1, [fr(w, missed=50, z=50.5, naive=50.5, true=50.5, fit=1),
                      fr(w, missed=missed, z=50.5, naive=50.5, true=50.5)], 0, peak=50.5)
        m3_run(root, name, load, inh, base, r, [s])


# ---- measurement 4 runs

# ASSUMPTION: timing knobs (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) in ms; "odd" is undecided.
TIMING = {"none": (0, 0, 0), "moderate": (10, 10, 2), "large": (30, 30, 5), "odd": (5, 2, 1)}


def m4_run(root, name, method, accel, timing, base, repeat, sweeps):
    d, o, j = TIMING[timing]
    settings = {"scand.method": method, "staged.accel_um_s2": accel, "staged.cmd_delay_ms": d,
                "camd.ts_offset_ms": o, "camd.ts_jitter_ms": j}
    write_run(root, "m4", name, settings, base, repeat, tables_of(sweeps))


# per_repeat [(abs z error µm, usable frames)] -> one sweep per repeat of that many in-stack
# frames, so its p95 z error and median usable frames are exactly those values.
def m4_simple(root, name, method, timing, base, per_repeat, accel=100):
    for r, (err, n) in enumerate(per_repeat, 1):
        frames = [fr(1, z=301.0 + k * 0.1, naive=301.0, true=round(301.0 + k * 0.1 - err, 6),
                     fit=1, plane=302.0) for k in range(n)]
        m4_run(root, name, method, accel, timing, base, r, [sweep(1, frames, 3, peak=301.0)])


# ---- measurement 5 runs

# `faults` faults at position 10 of 20, each resumed after resume_ms; `lost` positions have no rows;
# with repeat_at, position 10 ends with 'resume' and the fault_repeat rows sit at repeat_at.
def m5_run(root, name, fault, base, repeat, resume_ms, lost=(), edge_at=None, faults=1,
           repeats=None, repeat_at=10, resumed=True):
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

# Data for all four claims. Each argument is 'met', 'not_met' or 'refused' (2 repeats).
def write_claim_data(root, m2="met", m3="met", m4="met", m5="met"):
    # m2, one ok sweep per repeat. met: ClearSweep 100-120 ms vs stop-and-go 200-220; not_met:
    # stop-and-go 115 overlaps; refused: ClearSweep has 2 repeats.
    cs = [100, 110] if m2 == "refused" else [100, 110, 120]
    sg = [115, 210, 220] if m2 == "not_met" else [200, 210, 220]
    for r, ms in enumerate(cs, 1):
        m2_run(root, "m2-cs-on", "clearsweep", 6.9, 1000, r, [(ms, 5, 0, 0.1)])
    for r, ms in enumerate(sg, 1):
        m2_run(root, "m2-sg-on", "stopgo", 6.9, 2000, r, [(ms, 9, 1, -0.2)])
    # backlash off: never part of the claim, even though it is fastest
    for r in (1, 2, 3):
        m2_run(root, "m2-cs-off", "clearsweep", 0, 3000, r, [(50, 5, 2, 0.0)])
    # m3 p95s off vs on: met at 4 of 4 loads; not_met 1 of 4; refused: load 2 on has 2 repeats;
    # missing: no 4 x T. Cost at 1 x T: on 2, 3, 4 minus none 1, 1.5, 0.5 = 1, 1.5, 3.5, median 1.5.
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
    # m4 at moderate, 100 µm/s^2. met: z p95 0.1-0.2 vs Flow B 0.5-0.7, usable 6-7 vs 3-4; not_met:
    # Flow B 0.15 and ramps-dropped 6 overlap; refused: 2 repeats each.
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
    # a ClearSweep condition at a timing setting never decided
    if m4 == "odd_timing":
        m4_simple(root, "m4-cs-odd", "clearsweep", "odd", 5600, [(0.1, 6)] * 3)
    # m5. met: every run 0 lost and 1 fault repeat; not_met: hang_holding's 3rd run loses position
    # 15; refused: hang_before has 2 runs.
    for k, kind in enumerate(analyse.FAULT_KINDS):
        n = 2 if (m5 == "refused" and kind == "hang_before") else 5
        for r in range(1, n + 1):
            lost = (15,) if (m5 == "not_met" and kind == "hang_holding" and r == 3) else ()
            m5_run(root, f"m5-{kind}", kind, 6000 + 100 * k, r, 200 + 50 * r, lost=lost)


# The data set `make analysis-test` analyses: every claim MET, plus large-timing m4 runs.
def write_test_data(folder):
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
        # between planes 302 and 303
        rows[3] = ("zea/8", 0, 0, "302.4")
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
        # 7 sweeps (EDGE, out-of-stack included) 100..160 ms: median 130, p95 157; frames median 13.
        # 5 ok |errors|: median 0.25, p95 0.46; numbered x then y, tiles 1, 2 would be 11 µm off.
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
        # Repeats: times 100, 200 and 300 ms (medians 150, 300). Pooled: median 200, p95 290 (not
        # the median of medians, 225); |error| 0.1 0.2 0.3: median 0.2, p95 0.29; 3 sweeps.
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
        # 9 waits 1..8, 30 ms: median 5, max 30, p95 21.2, p99 28.24; missed mean 1.5 (first frames
        # left out); pings 5; peak errors -0.1, -0.2 (median 0.15); f1 at 49.8 is not out of stack.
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
        # Sweep 2's out-of-stack frame stays in wait, missed and pings and leaves peak error only:
        # sweeps 2, captures 3, max wait 9, missed mean 1, pings 5, dropped 1, peak error median 0.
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
        # Captures by seq: timeout, first frame (25 backlog, not counted), late 1, scored 0, scored
        # 3: missed 4; the rows are written out of seq order, so the first frame is found by seq.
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


# Out of stack = true z more than half a plane spacing past the stack's ends: tile 0 bounds 49.75
# and 51.25, zea/8 bounds 299.5 and 303.5 (all exact in binary).
class TestOutOfStackTolerance(Base):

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
        # Tile 0, z_est = true, shift 0: sweep 1 at exactly half out is kept (+0.1); sweep 2's 51.3
        # is out, so it is dropped; sweep 3 kept (-0.2): dropped 1, |peak error| median 0.15.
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
        # zea/8: true z 303.5 (exactly half out: usable), 303.6 (out) and 302.0: usable 2, and the
        # sweep is dropped from peak error.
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
        # A scand-tile file without centre_offset_um gives the same measurement 2 numbers as the new
        # one.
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
                # centre_offset_um left empty
                self.assertTrue(lines[k].endswith(","))
                lines[k] = lines[k][:-1]
        path.write_text("\n".join(lines))
        self.assertNotIn("centre_offset_um", path.read_text())
        old, _ = self.analyse()
        self.assertEqual(self.only(old, "m2"), self.only(new, "m2"))


class TestM4(Base):
    def test_statistics(self):
        # zea, ref 302.0: sweep 1 errors -0.2 -0.4 -0.3, shift -0.3, peak error -0.15; sweep 2 out.
        # |error| median 0.3, p95 0.4; |shift| 0.25, 0.295; |remainder| 0.1, 0.2; usable median 2.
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
        # drop the late frame's camd-frame row
        s[2].pop()
        m4_run(self.results, "m4", "clearsweep", 100, "moderate", 10, 1, [s])
        with self.assertRaisesRegex(analyse.AnalysisError,
                                    "sweep 1 capture 2 .* in_fit = 1 but no camd-frame row"):
            self.analyse()

    def test_timing_name(self):
        # Names: none (0, 0, 0), moderate (10, 10, 2), large (30, 30, 5); anything else is not
        # decided.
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
        # Run 1: crash at 10 s, resumed 250 ms later (merged on t_ns): 0 lost, 1 repeat, 1 retry.
        # Run 2: resumed after 400 ms, position 15 lost. Resume median 325, max 400.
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
        # A 500 ms EDGE sweep in ClearSweep's repeat 3 counts in time to focus: p95 481 > 200, NOT
        # MET; not-ok counts [0, 0, 1].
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
        # Cost at 1 x T 1.5 ms (see write_claim_data); at 0.5 x T on minus none 0.5, 0.5, 2: median
        # 0.5. Every test repeat has 1 capture, so 9 conditions x 3 = 27 are flagged under 1,000.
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
        # A condition at (5, 2, 1), no decided setting: both m4 claims REFUSED.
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
            # noqa: F401
            import matplotlib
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


# A stand-in run for the per-run functions: rows by format, settings and a label.
def fake_run(tables, settings=None, stopped=False):
    r = analyse.Run.__new__(analyse.Run)
    r.config_file, r.seed, r.stopped = "fake-r1.conf", 7, stopped
    r.settings = settings or {}
    r.tables = tables
    return r


S = 10**9
MS = 10**6
# staged's motion values of the time-per-tile tests: µm/s, µm/s^2, µm/s
TILE_SETTINGS = {"staged.speed_um_s": "10", "staged.accel_um_s2": "100",
                 "focusd.sweep_speed_um_s": "10", "run.repeat": "1"}


def mv(t0, kind, z=None):
    return {"t0_ns": str(t0), "kind": kind, "tile": "1",
            "z_target_um": "" if z is None else f"{z:.6f}", "true_z_end_um": ""}


def fsweep(sid, t_req, t_rep, final_t0, status="ok"):
    return {"sweep_id": str(sid), "t_request_ns": str(t_req), "t_reply_ns": str(t_rep),
            "status": status, "final_move_t0_ns": str(final_t0) if status == "ok" else ""}


class TestTimePerTile(unittest.TestCase):
    # Worked by hand at 10 µm/s and 100 µm/s^2: a move of d µm >= 1 µm takes 0.2 + (d - 1) / 10 s;
    # shorter, 2 sqrt(d / 100) s. The previous target, -80 µm, comes from a move before the tile.
    def test_continuous_tile(self):
        moves = [mv(0, "move", -80), mv(10 * S, "move_xy"),
                 mv(11001 * MS, "move", -90), mv(12102 * MS, "move", -80),
                 mv(13203 * MS, "sweep", -76), mv(13705 * MS, "move", -88),
                 mv(15006 * MS, "move", -78)]
        run = fake_run({"staged-move": moves,
                        "focusd-sweep": [fsweep(1, 11000500000, 16107 * MS, 15006 * MS)]},
                       TILE_SETTINGS)
        rows, left = analyse.tile_times(run)
        self.assertEqual(left, 0)
        want = {"xy": 1000.5, "takeup_down": 1100, "takeup_up": 1100, "sweep": 500,
                "final_down": 1300, "final_up": 1100, "total": 6107,
                "rest": 6107 - (1000.5 + 1100 + 1100 + 500 + 1300 + 1100)}
        for k, v in want.items():
            self.assertAlmostEqual(rows[0][k], v, places=6, msg=k)

    # Stop-and-go: three 0.5 µm steps; the sweep runs from the take-up up's planned end (12.102 s
    # + 1.1 s) to the final approach down's start (13.9 s).
    def test_stop_and_go_tile(self):
        moves = [mv(0, "move", -80), mv(10 * S, "move_xy"),
                 mv(11001 * MS, "move", -90), mv(12102 * MS, "move", -80),
                 mv(13300 * MS, "move", -79.5), mv(13500 * MS, "move", -79),
                 mv(13700 * MS, "move", -78.5), mv(13900 * MS, "move", -90),
                 mv(15200 * MS, "move", -80)]
        run = fake_run({"staged-move": moves,
                        "focusd-sweep": [fsweep(1, 11 * S, 16310 * MS, 15200 * MS),
                                         fsweep(2, 17 * S, 18 * S, 0, status="edge")]},
                       TILE_SETTINGS)
        rows, left = analyse.tile_times(run)
        self.assertEqual(left, 1)
        want = {"xy": 1000, "takeup_down": 1100, "takeup_up": 1100, "sweep": 698,
                "final_down": 1250, "final_up": 1100, "total": 6310,
                "rest": 6310 - (1000 + 1100 + 1100 + 698 + 1250 + 1100)}
        for k, v in want.items():
            self.assertAlmostEqual(rows[0][k], v, places=6, msg=k)

    # The scan's first move has no earlier target, so it runs to the next move's start.
    def test_first_move_runs_to_the_next_start(self):
        moves = [mv(10 * S, "move_xy"), mv(11001 * MS, "move", -90),
                 mv(12500 * MS, "move", -80), mv(13601 * MS, "sweep", -76),
                 mv(14103 * MS, "move", -88), mv(15404 * MS, "move", -78)]
        run = fake_run({"staged-move": moves,
                        "focusd-sweep": [fsweep(1, 11 * S, 16505 * MS, 15404 * MS)]},
                       TILE_SETTINGS)
        rows, _ = analyse.tile_times(run)
        self.assertAlmostEqual(rows[0]["takeup_down"], 1499, places=6)

    def test_planned_times(self):
        self.assertEqual(analyse.planned_ns(0, 10, 10, 100), 1100 * MS)
        self.assertEqual(analyse.planned_ns(0, 0.5, 10, 100), 141421356)
        self.assertEqual(analyse.planned_ns(5, 0, 10, 0), 500 * MS)

    def test_unknown_pattern_stops(self):
        moves = [mv(0, "move", -80), mv(10 * S, "move_xy"), mv(11001 * MS, "move", -90),
                 mv(12102 * MS, "sweep", -76), mv(13000 * MS, "move", -80)]
        run = fake_run({"staged-move": moves,
                        "focusd-sweep": [fsweep(1, 11 * S, 15 * S, 13000 * MS)]}, TILE_SETTINGS)
        with self.assertRaisesRegex(analyse.AnalysisError, "neither"):
            analyse.tile_times(run)

    # A next command before staged's planned end means the model here is not staged's.
    def test_plan_longer_than_the_gap_stops(self):
        moves = [mv(0, "move", -80), mv(10 * S, "move_xy"),
                 mv(11001 * MS, "move", -90), mv(11500 * MS, "move", -80),
                 mv(12601 * MS, "sweep", -76), mv(13103 * MS, "move", -88),
                 mv(14404 * MS, "move", -78)]
        run = fake_run({"staged-move": moves,
                        "focusd-sweep": [fsweep(1, 11 * S, 15505 * MS, 14404 * MS)]},
                       TILE_SETTINGS)
        with self.assertRaisesRegex(analyse.AnalysisError, "does not match staged"):
            analyse.tile_times(run)

    def test_missing_setting_stops(self):
        run = fake_run({"staged-move": [], "focusd-sweep": []}, {"staged.speed_um_s": "10"})
        with self.assertRaisesRegex(analyse.AnalysisError, "staged.accel_um_s2"):
            analyse.tile_times(run)


def flog(t, process, event, pos="", value=""):
    return {"t_ns": str(t), "process": process, "event": event, "scan_pos": str(pos),
            "detail": "", "value": str(value)}


class TestStoppedScans(Base):
    # Made-up fault logs: faults at positions 2 and 4, then six at 5 over 300 ms; superd quiet.
    def test_row_from_fault_logs(self):
        scand = [flog(10 * MS, "scand", "camera_fault", 2), flog(20 * MS, "scand", "scan_resumed", 2),
                 flog(30 * MS, "scand", "camera_fault", 4)]
        scand += [flog(100 * MS + k * 60 * MS, "scand", "camera_fault", 5) for k in range(6)]
        superd = [flog(1, "superd", "camd_started"), flog(2, "superd", "camd_ok"),
                  flog(900 * MS, "superd", "pings_total", value=12),
                  flog(901 * MS, "superd", "ping_wait_max", value=133500000),
                  flog(902 * MS, "superd", "restarts_total", value=0)]
        tiles = [{"scan_pos": str(p), "tile_result": res} for p, res in
                 ((1, "done"), (2, "retry"), (2, "done"), (3, "flagged"), (4, "retry"),
                  (4, "done"), (5, "retry"))]
        run = fake_run({"fault-log": scand + superd, "scand-tile": tiles}, {"run.repeat": "1"},
                       stopped=True)
        r = analyse.stopped_row(run)
        self.assertEqual((r["scan_pos"], r["tiles_completed"], r["faults_at_pos"],
                          r["faults_in_scan"], r["restarts"], r["ping_missed"]), (5, 4, 6, 8, 0, 0))
        self.assertAlmostEqual(r["faults_at_pos_span_ms"], 300.0)
        self.assertAlmostEqual(r["ping_wait_max_ms"], 133.5)
        self.assertIn("before superd's hang detection acted", analyse.stopped_note(r))
        r["ping_missed"] = 1
        self.assertEqual(analyse.stopped_note(r), "")

    def test_no_camera_fault_stops(self):
        run = fake_run({"fault-log": [], "scand-tile": []}, {}, stopped=True)
        with self.assertRaisesRegex(analyse.AnalysisError, "no camera_fault"):
            analyse.stopped_row(run)

    # A run under stopped/ keeps its data, is marked in the m3 table and gets a stopped-scan row.
    def test_stopped_run_is_kept_and_marked(self):
        s = sweep(1, [fr(5, z=50.5, naive=50.5, true=50.5, fit=1),
                      fr(7, z=50.5, naive=50.5, true=50.5)], 0, peak=50.5)
        faults = {"fault-log-scand": ("fault-log", [flog(10 + k, "scand", "camera_fault", 1)
                                                     for k in range(6)])}
        write_run(self.results / analyse.STOPPED_DIR, "m3", "m3-4T-off",
                  {"inspectd.load_t": 4, "camd.inheritance": "off"}, 3000, 1,
                  tables_of([s], faults))
        conditions, _ = self.analyse()
        self.assertTrue(conditions["m3"][0].runs[0].stopped)
        text = (self.out / "tables.md").read_text()
        self.assertIn("| 3001 (stopped) |", text)
        self.assertIn("**all 1 pooled**, stopped 1/1", text)
        self.assertIn("## Measurement 3: stopped scans", text)
        self.assertIn("| m3-4T-off-r1 | 1 | 3001 | 1 | 0 | 6 |", text)
        summary = (self.out / "summary.csv").read_text()
        self.assertIn(",all,repeats_stopped,1,", summary)
        self.assertIn(",3001,stopped_scan_pos,1,", summary)


class TestNewOutputs(Base):
    def test_claims_and_new_tables(self):
        write_claim_data(self.results)
        self.analyse()
        claims = (self.out / "claims.md").read_text().splitlines()
        self.assertEqual(claims[0], f"git_commit: {FAKE_COMMIT}")
        self.assertEqual(sum(1 for l in claims if l.startswith("**Claim (")), 5)
        text = (self.out / "tables.md").read_text()
        self.assertIn(f"## {analyse.TILE_HEADING}", text)
        self.assertIn("Sweeps dropped from peak error for being out of stack", text)
        self.assertIn("No stopped scans in the input.", text)
        # the frames are named by their index's hash, never by a folder path
        self.assertNotIn("frames folder", text)
        self.assertIn("frames index: sha256 ", text)

    def test_plots_same_bytes_twice(self):
        try:
            # noqa: F401
            import matplotlib
        except ImportError:
            self.skipTest("matplotlib not installed")
        write_claim_data(self.results)
        self.analyse()
        first = {n: (self.out / n).read_bytes() for n in analyse.PLOT_FILES}
        self.analyse()
        for n in analyse.PLOT_FILES:
            self.assertEqual(first[n], (self.out / n).read_bytes(), n)
            self.assertNotIn(b"matplotlib", first[n], n)


class TestRefusals(Base):
    # Run main(); return (exit code, stderr text).
    def stop_message(self):
        err = io.StringIO()
        with redirect_stderr(err), redirect_stdout(io.StringIO()):
            code = analyse.main(["--results", str(self.results), "--frames", str(self.frames),
                                 "--reference", str(self.reference), "--out", str(self.out)])
        return code, err.getvalue()

    def test_identical_copy_refused_naming_both(self):
        # An m2 and an m5 run folder copied whole into rerun/: refused, both paths named.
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
        # m2-cs-on repeat 1 rerun into rerun/ with a different focusd-sweep.csv: both paths named as
        # a rerun.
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

    # Copy run folder `name` to renamed/, with its config file renamed in every stamp.
    def renamed_copy(self, name):
        src = self.results / name
        dst = self.results / "renamed" / name
        dst.mkdir(parents=True)
        for f in src.iterdir():
            (dst / f.name).write_text(f.read_text().replace(
                f"# config_file: {name}.conf", f"# config_file: {name}-copy.conf"))

    def test_renamed_copy_refused_m2(self):
        # Repeat 3 replaced by a renamed copy of repeat 1 (seed 1001, run.repeat 1 twice): refused,
        # both named.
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

    # The committed results/analysis/ may exist; it must come through unchanged.
    def test_refuses_out_in_results(self):
        write_claim_data(self.results)
        target = analyse.REPO / "results" / "analysis"

        def snapshot():
            return {p: p.read_bytes() for p in target.rglob("*") if p.is_file()} \
                if target.exists() else None

        before = snapshot()
        with self.assertRaisesRegex(analyse.AnalysisError, "never writes there"):
            analyse.run(self.results, target, self.frames, commit=FAKE_COMMIT,
                        reference=self.reference)
        self.assertEqual(snapshot(), before)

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
