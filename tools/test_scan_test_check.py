"""Tests for tools/scan_test_check.py on made-up TEST DATA (run by make test).

Each test writes a small scan-test folder (four scans of 4 tiles, fault at position 2) into a
temporary folder, then breaks one thing and checks that the checker fails on it.
"""
import io
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scan_test_check  # noqa: E402

TILE_COLS = ("scan_pos,tile,attempt,reason,sweep_id,t_start_ns,t_end_ns,status,peak_z_um,"
             "tile_result,pings")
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
            rc = scan_test_check.main(["scan_test_check.py", top])
        return rc, buf.getvalue()

    def build(self, top, **kw):
        for fault in scan_test_check.FAULTS:
            good_fault_scan(top, fault, **kw.get(fault, {}))
        good_resume_scan(top, **kw.get("resume", {}))

    def setUp(self):
        # The checker asks for killed >= 6 on the real 20-tile scan; these scans have 4 tiles.
        self.saved = scan_test_check.KILL_AT_LEAST
        scan_test_check.KILL_AT_LEAST = 2

    def tearDown(self):
        scan_test_check.KILL_AT_LEAST = self.saved

    def test_good_folder_passes(self):
        with tempfile.TemporaryDirectory() as top:
            self.build(top)
            rc, out = self.run_check(top)
            self.assertEqual(rc, 0, out)
            self.assertIn("crash: fault at t 900 ns; camera back 0.0 ms later; scan resumed "
                          "0.0 ms after the fault", out)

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
