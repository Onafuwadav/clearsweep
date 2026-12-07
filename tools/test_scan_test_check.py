"""Tests for tools/scan_test_check.py on made-up TEST DATA (run by make test).

Each test writes a small scan-test folder (four scans of 4 tiles, fault at position 2, and the
four drift scans of 4 tiles: a measurement pair and a stress pair) into a temporary folder, then breaks one thing and checks that the
checker fails on it.

The drift scans use a made-up frames index of 4 blood tiles (numbered by y, then x, as
lib/tiles and tools/analyse.py number them), 9 planes 0.5 um apart each:
    tile 0 (0_0): 50.0 .. 54.0, middle 52.0     tile 1 (1_0): 60.0 .. 64.0, middle 62.0
    tile 2 (0_1): 70.0 .. 74.0, middle 72.0     tile 3 (1_1): 80.0 .. 84.0, middle 82.0
So each stack's half-range is 2.0 um (the offset cap) and the out-of-stack bounds are half a
plane (0.25 um) beyond: 49.75 .. 54.25 for tile 0, and so on.
"""
import io
import os
import sys
import tempfile
import contextlib
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scan_test_check  # noqa: E402

TILE_COLS = ("scan_pos,tile,attempt,reason,sweep_id,t_start_ns,t_end_ns,status,peak_z_um,"
             "tile_result,pings")
DRIFT_TILE_COLS = TILE_COLS + ",centre_offset_um"
MID = {0: 52.0, 1: 62.0, 2: 72.0, 3: 82.0}


def write_index(folder):
    os.makedirs(folder, exist_ok=True)
    lines = ["# made-up index for tools/test_scan_test_check.py (TEST DATA)"]
    for (x, y), base in (((0, 0), 1000), ((1, 0), 1200), ((0, 1), 1400), ((1, 1), 1600)):
        for i in range(9):
            steps = base + 10 * i
            lines.append(f"tile_example {x} {y} {i} {steps} {steps * 0.05:.4f} 6 2 "
                         f"tile_example/{x}_{y}/{steps}.raw")
    with open(os.path.join(folder, "index.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")


def drift_scan(top, name, tracking, offsets, peaks, drifts, true_z, statuses=None,
               resets=(), seed=10, drift="0.01"):
    """One drift scan of 4 tiles (positions 1 to 4 = tiles 0 to 3). Per position: the offset
    scand wrote, the peak (empty unless ok), the drift at the final approach (the final
    approach move: true end - target), and the true z of each scored frame."""
    statuses = statuses or ["ok"] * 4
    log = os.path.join(top, name, "log")
    os.makedirs(log)
    config = {"run.base_seed": seed, "run.repeat": 0, "scand.tiles": 4, "csctl.fault": "none",
              "scand.drift_tracking": tracking}
    if drift is not None:
        config["staged.drift_um_s"] = drift
    tiles, sweeps, frames, camd, moves = [], [], [], [], []
    for i in range(4):
        pos, sid, st = i + 1, i + 1, statuses[i]
        peak = f"{peaks[i]:.6f}" if st == "ok" else ""
        tiles.append(f"{pos},{i},1,first,{sid},{pos * 100},{pos * 100 + 50},{st},{peak},"
                     f"{'done' if st == 'ok' else 'flagged'},0,{offsets[i]:.6f}")
        t0 = 9000 + i
        sweeps.append(f"{sid},{st},{t0 if st == 'ok' else ''},5")
        moves.append(f"{t0},move,{i},{peaks[i]:.6f},{peaks[i] + drifts[i]:.6f}")
        for k, z in enumerate(true_z[i]):
            no = sid * 100 + k
            frames.append(f"{sid},{no},scored")
            lo, hi = MID[i] - 2.0, MID[i] + 2.0
            flag = 1 if (z < lo or z > hi) else 0
            camd.append(f"5,{no},focusd,{z:.6f},{i},{flag}")
    files = {
        "scand-tile.csv": (DRIFT_TILE_COLS, tiles),
        "focusd-sweep.csv": ("sweep_id,status,final_move_t0_ns,clock_t0_ns", sweeps),
        "focusd-frame.csv": ("sweep_id,frame_no,status", frames),
        "camd-frame-5.csv": ("clock_t0_ns,frame_no,client,true_z_um,tile,out_of_stack", camd),
        "staged-move.csv": ("t0_ns,kind,tile,z_target_um,true_z_end_um", moves),
        "fault-log-scand.csv": (FAULT_COLS, [f"{p * 10},scand,offset_reset,{p},2.5,"
                                             for p in resets]),
    }
    for fname, (cols, rows) in files.items():
        with open(os.path.join(log, fname), "w") as f:
            f.write(stamped(config, cols, rows))


# A good pair. The stage drifts down: -0.4, -0.8, -1.2, -1.6 um at the four final approaches.
# Tracking on: each peak (commanded z) is the middle minus the drift: 52.4, 62.8, 73.2, 83.6,
#   so e = peak - middle = 0.4, 0.8, 1.2, 1.6. Tile 0 is the first OK tile: the baseline 0.4.
#   Offsets by the rule: 0 (start), 0 (the baseline tile's own e minus itself), 0.8 - 0.4 = 0.4,
#   1.2 - 0.4 = 0.8. The tests set LAST_N to 2: over positions 3 and 4, mean drift -1.4 minus
#   the first OK tile's -0.4 = -1.0; mean offset 0.6; left -0.4, under half the drift (0.5).
#   One frame out of stack (tile 0, true z 49.7, below the bound 49.75): 1 frame, 1 sweep.
# Tracking off: offsets 0; frames below the bound on tiles 1, 2 and 3 (59.7, 69.5, 79.0).
GOOD_ON = dict(tracking="on", offsets=[0, 0, 0.4, 0.8], peaks=[52.4, 62.8, 73.2, 83.6],
               drifts=[-0.4, -0.8, -1.2, -1.6],
               true_z=[[49.7, 52.0], [60.0, 62.0], [72.0], [82.0, 80.5]])
GOOD_OFF = dict(tracking="off", offsets=[0, 0, 0, 0], peaks=[52.4, 62.8, 73.2, 83.6],
                drifts=[-0.4, -0.8, -1.2, -1.6],
                true_z=[[52.0], [59.7, 62.0], [69.5, 72.0], [79.0, 82.0]])
# The measurement pair: the same scans without staged.drift_um_s in the config (staged's
# default) and with seed 2042.
MEAS = dict(drift=None, seed=2042)


FAULT_COLS = "t_ns,process,event,scan_pos,detail,value"


def stamped(config, cols, rows):
    head = ["# stamp: 1", "# format: test"]
    head += [f"# config: {k} = {v}" for k, v in config.items()]
    return "\n".join(head + [cols] + rows + ["# pings: 0"]) + "\n"


def tile_row(pos, attempt, reason, result, status="ok"):
    return f"{pos},{pos + 10},{attempt},{reason},1,{pos * 100},{pos * 100 + 50},{status},1.0,{result},0"


def write_scan(top, name, fault, tile_rows, fault_rows, extra=None):
    log = os.path.join(top, name, "log")
    os.makedirs(log)
    config = {"run.base_seed": 1, "run.repeat": 0, "scand.tiles": 4, "csctl.fault": fault}
    if fault != "none":
        config["csctl.fault_scan_pos"] = 2
    with open(os.path.join(log, "scand-tile.csv"), "w") as f:
        f.write(stamped(config, TILE_COLS, tile_rows))
    for proc, rows in fault_rows.items():
        with open(os.path.join(log, f"fault-log-{proc}.csv"), "w") as f:
            f.write(stamped(config, FAULT_COLS, rows))
    for fname, text in (extra or {}).items():
        with open(os.path.join(top, name, fname), "w") as f:
            f.write(text)


def good_fault_scan(top, fault, repeat_pos=2, camd_ok=True):
    tiles = [tile_row(1, 1, "first", "done"), tile_row(2, 1, "first", "retry", "camera_fault"),
             tile_row(repeat_pos, 2 if repeat_pos == 2 else 1, "fault_repeat", "done"),
             tile_row(3, 1, "first", "flagged"), tile_row(4, 1, "first", "done")]
    superd = ["1000,superd,camd_exit,,,"]
    if camd_ok:
        superd.append("1100,superd,camd_ok,,,")
    superd.append("2000,superd,restarts_total,,,1")
    write_scan(top, fault, fault, tiles, {
        "camd-1": [f"900,camd,fault_start,,{fault},"],
        "superd": superd,
        "scand": ["1200,scand,scan_resumed,2,,"],
    })


def good_resume_scan(top, killed=2, resume_pos=2, again="scand: ... is already complete"):
    tiles = [tile_row(1, 1, "first", "done"), tile_row(resume_pos, 1, "resume", "done"),
             tile_row(3, 1, "first", "done"), tile_row(4, 1, "first", "done")]
    if resume_pos != 2:
        tiles.insert(1, tile_row(2, 1, "first", "done"))
    write_scan(top, "resume", "none", tiles, {}, {
        "killed-next-pos.txt": f"{killed}\n", "scand-again.out": again + "\n"})


class ScanTestCheck(unittest.TestCase):
    def run_check(self, top):
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = scan_test_check.main(["scan_test_check.py", top, "--frames",
                                       os.path.join(top, "frames")])
        return rc, buf.getvalue()

    def build(self, top, **kw):
        for fault in scan_test_check.FAULTS:
            good_fault_scan(top, fault, **kw.get(fault, {}))
        good_resume_scan(top, **kw.get("resume", {}))
        write_index(os.path.join(top, "frames"))
        drift_scan(top, "drift_meas_on", **{**GOOD_ON, **MEAS, **kw.get("meas_on", {})})
        drift_scan(top, "drift_meas_off", **{**GOOD_OFF, **MEAS, **kw.get("meas_off", {})})
        drift_scan(top, "drift_stress_on", **dict(GOOD_ON, **kw.get("drift_on", {})))
        drift_scan(top, "drift_stress_off", **dict(GOOD_OFF, **kw.get("drift_off", {})))

    def setUp(self):
        # The checker asks for killed >= 6 on the real 20-tile scan; these scans have 4 tiles.
        self.saved = scan_test_check.KILL_AT_LEAST
        scan_test_check.KILL_AT_LEAST = 2
        # The real check compares the last 5 of 20 tiles; these scans have 4.
        self.saved_last = scan_test_check.LAST_N
        scan_test_check.LAST_N = 2

    def tearDown(self):
        scan_test_check.KILL_AT_LEAST = self.saved
        scan_test_check.LAST_N = self.saved_last

    def test_good_folder_passes(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top)
            rc, out = self.run_check(top)
            self.assertEqual(rc, 0, out)
            self.assertIn("crash: fault at t 900 ns; camera back 0.0 ms later; scan resumed "
                          "0.0 ms after the fault", out)
            # The drift scans' printed numbers (worked out above GOOD_ON).
            self.assertIn("tracking on: first tile (position 1, tile 0) sweep centre 52.000 um "
                          "(offset +0.000), drift -0.400 um; last tile (position 4, tile 3) "
                          "sweep centre 82.800 um (offset +0.800), drift -1.600 um", out)
            self.assertIn("tracking off: first tile (position 1, tile 0) sweep centre 52.000 um "
                          "(offset +0.000), drift -0.400 um; last tile (position 4, tile 3) "
                          "sweep centre 82.000 um (offset +0.000), drift -1.600 um", out)
            self.assertIn("tracking on: 1 scored frames out of stack; 1 of 4 sweeps", out)
            self.assertIn("tracking off: 3 scored frames out of stack; 3 of 4 sweeps", out)
            self.assertIn("drift since the first OK tile -1.000 um, mean offset +0.600 um, left "
                          "after the offset -0.400 um", out)
            self.assertIn("measurement drift 0.001 um/s: sweeps with an out-of-stack frame: "
                          "tracking on 1, off 3; tracking on gives not more (decisions.md: "
                          "scand.drift_tracking's default is on by this)", out)
            self.assertIn("== drift_meas_on (measurement drift 0.001 um/s)", out)
            self.assertIn("== drift_stress_off (stress drift 0.01 um/s)", out)
            # The summary table: one line per scan.
            table = [" ".join(line.split())
                     for line in out[out.index("== drift scans: summary"):].splitlines()]
            self.assertIn("measurement drift 0.001 um/s on 1 1 of 4 52.000 82.800", table)
            self.assertIn("measurement drift 0.001 um/s off 3 3 of 4 52.000 82.000", table)
            self.assertIn("stress drift 0.01 um/s on 1 1 of 4 52.000 82.800", table)
            self.assertIn("stress drift 0.01 um/s off 3 3 of 4 52.000 82.000", table)
            # The measurement pair's config check: staged.drift_um_s not set.
            self.assertIn("ok    config: staged.drift_um_s None, scand.drift_tracking on", out)

    def test_meas_with_drift_set_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, meas_on={"drift": "0.001"})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  config: staged.drift_um_s 0.001", out)

    def test_meas_more_with_tracking_is_reported_not_failed(self):
        # At the measurement drift, tracking on with more out-of-stack sweeps than off is
        # reported (decisions.md: the default then becomes off), not a failed check.
        with tempfile.TemporaryDirectory() as top:
            self.build(top, meas_on={"true_z": [[49.7], [59.7], [69.7], [82.0]]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 0, out)
            self.assertIn("tracking on 3, off 3; tracking on gives not more", out)
        with tempfile.TemporaryDirectory() as top:
            self.build(top, meas_on={"true_z": [[49.7], [59.7], [69.7], [79.7]]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 0, out)
            self.assertIn("tracking on 4, off 3; tracking on gives MORE (decisions.md: "
                          "scand.drift_tracking's default is off by this)", out)

    def test_drift_offset_not_by_the_rule_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on={"offsets": [0, 0, 0.5, 0.8]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("rows that differ, by scan position: [3]", out)

    def test_old_rule_without_baseline_fails(self):
        # Offsets carried as e itself (0, 0.4, 0.8, 1.2), the rule before the baseline.
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on={"offsets": [0, 0.4, 0.8, 1.2]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("tracking on; rows that differ, by scan position: [2, 3, 4]", out)

    def test_drift_off_must_have_zero_offsets(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_off={"offsets": [0, 0, 0.4, 0.8]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("tracking off; rows that differ, by scan position: [3, 4]", out)

    def test_not_ok_reset_sets_a_new_baseline(self):
        # Tile 0 ok, e 0.4: the baseline; position 2's offset 0. Tile 1 is low_signal: a reset,
        # position 3's offset 0. Tile 2 ok at 73.0, e 1.0: the new baseline, so position 4's
        # offset is 0 (with the old baseline 0.4 kept it would be 0.6).
        on = dict(offsets=[0, 0, 0, 0], peaks=[52.4, 62.8, 73.0, 83.6],
                  statuses=["ok", "low_signal", "ok", "ok"])
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on=on)
            rc, out = self.run_check(top)
            self.assertIn("ok    centre_offset_um of all 4 rows follows the offset rule "
                          "(tracking on", out)
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on=dict(on, offsets=[0, 0, 0, 0.6]))
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("rows that differ, by scan position: [4]", out)

    def test_size_cap_resets_and_is_logged(self):
        # e = 0 (peak 52.0), 0.5 (62.5), 2.5 (74.5): baseline 0; position 3's offset 0.5;
        # position 4's would be 2.5, more than tile 3's half-range 2.0: reset to 0 there, and an
        # offset_reset row is expected at position 4.
        on = dict(offsets=[0, 0, 0.5, 0], peaks=[52.0, 62.5, 74.5, 83.6])
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on=dict(on, resets=(4,)))
            rc, out = self.run_check(top)
            self.assertIn("ok    centre_offset_um of all 4 rows follows the offset rule "
                          "(tracking on", out)
            self.assertIn("ok    offset_reset rows at positions [4]; the rule resets at [4]", out)
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on=on)       # no offset_reset row logged
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  offset_reset rows at positions []; the rule resets at [4]", out)

    def test_centres_not_following_the_drift_fails(self):
        # The peaks do not move with the drift (e 0.1 on every tile), so every offset is 0
        # against a drift of -1.0 since the first OK tile.
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on={"offsets": [0, 0, 0, 0],
                                      "peaks": [52.1, 62.1, 72.1, 82.1]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  later sweep centres move with the drift", out)

    def test_drift_too_small_fails(self):
        # Drift -0.05 .. -0.2; over positions 3 and 4, -0.175 minus the first tile's -0.05 =
        # -0.125, under 0.25.
        with tempfile.TemporaryDirectory() as top:
            small = [-0.05, -0.1, -0.15, -0.2]
            self.build(top, drift_on={"drifts": small, "offsets": [0, 0, 0.05, 0.1],
                                      "peaks": [52.05, 62.1, 72.15, 82.2]},
                       drift_off={"drifts": small})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  later sweep centres move with the drift: over the last 2 tiles, "
                          "drift since the first OK tile -0.125 um", out)

    def test_not_fewer_out_of_stack_fails_on_the_stress_pair_only(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_off={"true_z": [[52.0], [62.0], [72.0], [82.0]]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  fewer out-of-stack frames with tracking on (1; 1 sweeps) than "
                          "off (0; 0 sweeps)", out)
        with tempfile.TemporaryDirectory() as top:
            self.build(top, meas_off={"true_z": [[52.0], [62.0], [72.0], [82.0]]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 0, out)

    def test_exactly_half_a_plane_out_is_not_counted(self):
        # Tile 0's frame at 49.75 is exactly half a plane below 50.0: camd flags it, but it is
        # not counted; 49.7 is.
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_on={"true_z": [[49.75, 52.0], [60.0], [72.0], [82.0]]})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 0, out)
            self.assertIn("tracking on: 0 scored frames out of stack; 0 of 4 sweeps", out)

    def test_different_seeds_fail(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, drift_off={"seed": 11})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  same seed in both scans", out)

    def test_frames_option_is_required(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top)
            with redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                rc = scan_test_check.main(["scan_test_check.py", top])
            self.assertEqual(rc, 1)

    def test_lost_tile_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top)
            path = os.path.join(top, "crash", "log", "scand-tile.csv")
            with open(path) as f:
                text = f.read().replace(tile_row(4, 1, "first", "done"),
                                        tile_row(4, 1, "first", "retry"))
            with open(path, "w") as f:
                f.write(text)
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("lost: [4]", out)

    def test_repeat_at_wrong_position_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, hang_before={"repeat_pos": 3})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("found at: [3]", out)

    def test_no_camera_back_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, hang_holding={"camd_ok": False})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  fault log in order", out)

    def test_resume_at_wrong_position_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, resume={"killed": 2, "resume_pos": 3})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("first call is at position 3", out)

    def test_not_complete_fails(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top, resume={"again": "scand: resuming"})
            rc, out = self.run_check(top)
            self.assertEqual(rc, 1)
            self.assertIn("FAIL  scand on the finished scan", out)


if __name__ == "__main__":
    unittest.main()
