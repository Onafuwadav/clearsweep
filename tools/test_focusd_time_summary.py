"""Host tests for tools/focusd_time_summary.py, on hand-made focusd-sweep CSVs (not
measurements), and for tools/focusd_time.sh's checks that need no QNX guest (as
tools/test_bench_scripts.py: GUEST_DIR points at a fresh temporary folder, so the real guest and
its lock are never touched)."""

import io
import os
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import focusd_time_summary

STAMP = """# stamp: 1
# format: focusd-sweep
# writer: focusd
# git_commit: 0123456789abcdef0123456789abcdef01234567
# config_file: focusd-time.conf
# seed: 1
# qemu_version: QEMU emulator version (test)
# qemu_args: qemu-system-x86_64 (test)
# host_cpu: test CPU
# kvm: on
# vcpus: 2
# guest_ram_mb: 2048
# config_lines: 3
# config: # test
# config: run.base_seed = 1
# config: run.repeat = 0
sweep_id,method,t_request_ns,t_reply_ns,z_start_um,z_end_um,clock_t0_ns,frames_captured,frames_used,frames_late,frames_timeout,peak_z_um,status,final_move_t0_ns,pings
"""


def make_csv(sweeps):
    """sweeps: (method, seconds taken, frames captured, status) per row."""
    rows, t = [], 10**9
    for i, (m, secs, frames, status) in enumerate(sweeps, 1):
        peak = "-81.0" if status == "ok" else ""
        fm = str(t + 5) if status == "ok" else ""
        rows.append(f"{i},{m},{t},{t + int(round(secs * 1e9))},-83.1,-79.1,{t + 1},{frames},"
                    f"{frames},0,0,{peak},{status},{fm},0")
        t += 10 * 10**9
    return STAMP + "\n".join(rows) + "\n# pings: 0\n"


class SummaryTests(unittest.TestCase):
    def test_per_method(self):
        sweeps = [("clearsweep", s, 12, "ok") for s in (5.0, 5.2, 5.4, 5.1)]
        sweeps += [("stopgo", 6.5, 9, "ok"), ("stopgo", 6.7, 9, "edge")]
        s = focusd_time_summary.summarise(focusd_time_summary.rows_of(make_csv(sweeps)))
        self.assertEqual(list(s), ["clearsweep", "stopgo"])   # flowb and flowb_ramps absent
        cs = s["clearsweep"]
        self.assertEqual(cs["sweeps"], 4)
        self.assertEqual(cs["ok"], 4)
        self.assertAlmostEqual(cs["median_s"], 5.1)   # sorted 5.0 5.1 5.2 5.4: rank ceil(2) = 2
        self.assertAlmostEqual(cs["p95_s"], 5.4)      # rank ceil(3.8) = 4
        self.assertAlmostEqual(cs["max_s"], 5.4)
        self.assertEqual(cs["median_frames"], 12)
        sg = s["stopgo"]
        self.assertEqual((sg["sweeps"], sg["ok"], sg["edge"]), (2, 1, 1))
        self.assertAlmostEqual(sg["median_s"], 6.5)   # every status counts in the time

    def test_main_prints_and_refuses(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "focusd-sweep.csv"
            p.write_text(make_csv([("flowb", 5.0, 12, "ok")]), encoding="utf-8")
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(focusd_time_summary.main([d]), 0)
            self.assertIn("flowb", buf.getvalue())
            self.assertIn("5.000", buf.getvalue())
            # A broken file: a column dropped from the header. Nothing printed but problems.
            p.write_text(make_csv([("flowb", 5.0, 12, "ok")]).replace(",pings\n", "\n", 1),
                         encoding="utf-8")
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(focusd_time_summary.main([d]), 1)
            self.assertIn("no figures printed", buf.getvalue())
        with tempfile.TemporaryDirectory() as d:
            with redirect_stdout(io.StringIO()):
                self.assertEqual(focusd_time_summary.main([d]), 1)   # no focusd-sweep CSV
        self.assertEqual(focusd_time_summary.main(["/nonexistent/folder"]), 2)


class ScriptTests(unittest.TestCase):
    SCRIPT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools",
                          "focusd_time.sh")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = dict(os.environ, GUEST_DIR=self.tmp.name)
        self.env.pop("CLEARSWEEP_GUEST_LOCK_HELD", None)

    def tearDown(self):
        self.tmp.cleanup()

    def run_script(self, *args):
        return subprocess.run([self.SCRIPT, *args], env=self.env, capture_output=True, text=True,
                              timeout=60)

    def test_usage(self):
        for args in ([], ["a"], ["", "b"], ["a", ""], ["a", "b", "c"]):
            r = self.run_script(*args)
            self.assertEqual(r.returncode, 1, args)
            self.assertIn("usage", r.stderr)

    def test_refused_run_writes_nothing(self):
        # With no guest running (GUEST_DIR is empty) the script stops at one of its checks
        # (not built, no frames, worktree changes, build or run-info not from HEAD, guest not
        # running) before it runs anything, and the output folder is not created.
        frames = os.path.join(self.tmp.name, "frames")
        os.mkdir(frames)
        with open(os.path.join(frames, "index.txt"), "w", encoding="utf-8") as f:
            f.write("test\n")
        out = os.path.join(self.tmp.name, "out")
        r = self.run_script(out, frames)
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertFalse(os.path.exists(out))


if __name__ == "__main__":
    unittest.main()
