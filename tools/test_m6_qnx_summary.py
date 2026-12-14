# Host tests for m6_qnx_summary.py on made-up CSVs, and m6_qnx_time.sh's guest-free checks.
# GUEST_DIR points at a fresh temporary folder, so the real guest and its lock are never touched.

import io
import os
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import m6_qnx_summary

STAMP = '''# stamp: 1
# format: m6-qnx-time
# writer: m6_time
# git_commit: 0123456789abcdef0123456789abcdef01234567
# config_file: m6-time.conf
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
# config: run.repeat    = 0
metric,frame,ns
'''


# times: {metric: [ns per frame, from frame 0]} -> a stamped CSV's text.
def make_csv(times):
    rows = [f"{m},{i},{ns}" for m, t in times.items() for i, ns in enumerate(t)]
    return STAMP + "\n".join(rows) + "\n# pings: 0\n"


# 20 frames for every metric: brenner 1..20 ms, the rest 10x brenner.
def good_times():
    b = [k * 1_000_000 for k in range(1, 21)]
    return {"brenner": b, "tenengrad": [v * 10 for v in b], "normvar": [v * 10 for v in b],
            "laplacian": [v * 10 for v in b]}


class SummaryTests(unittest.TestCase):
    def test_per_metric(self):
        t = good_times()
        # frame 3 timed slowest, to show the max is per metric, not per frame
        t["brenner"][3] = 50_000_000
        s = m6_qnx_summary.summarise(m6_qnx_summary.times_of(make_csv(t)))
        self.assertEqual(list(s), m6_qnx_summary.METRICS)
        b = s["brenner"]
        self.assertEqual(b["frames"], 20)
        # sorted 1,2,3,5,..,20,50 ms: rank ceil(10) = 10 -> 11 ms
        self.assertAlmostEqual(b["median_ms"], 11.0)
        # rank ceil(19) = 19 -> 20 ms
        self.assertAlmostEqual(b["p95_ms"], 20.0)
        self.assertAlmostEqual(b["max_ms"], 50.0)
        # 10x brenner without the change: rank 10 of 10..200 ms
        self.assertAlmostEqual(s["laplacian"]["median_ms"], 100.0)

    def test_rows_refused(self):
        bad = {
            "unknown metric": make_csv(good_times()).replace("normvar,", "jpeg,", 1),
            "not whole": make_csv(good_times()).replace("brenner,0,1000000", "brenner,0,1.5e6"),
            "zero time": make_csv(good_times()).replace("brenner,0,1000000", "brenner,0,0"),
            "timed twice": make_csv(good_times()).replace("brenner,1,", "brenner,0,"),
            "frames differ": make_csv(good_times()).replace("laplacian,19,", "laplacian,20,"),
        }
        for name, text in bad.items():
            with self.subTest(name):
                with self.assertRaises(m6_qnx_summary.RowError):
                    m6_qnx_summary.times_of(text)

    def test_main_prints_and_refuses(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "m6-qnx-time.csv"
            p.write_text(make_csv(good_times()), encoding="utf-8")
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(m6_qnx_summary.main([d]), 0)
            self.assertIn("tenengrad", buf.getvalue())
            self.assertIn("190.000", buf.getvalue())
            # A row check failing: nothing printed but the problem.
            p.write_text(make_csv(good_times()).replace("normvar,", "jpeg,", 1), encoding="utf-8")
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(m6_qnx_summary.main([d]), 1)
            self.assertIn("unknown metric 'jpeg'", buf.getvalue())
            self.assertIn("no figures printed", buf.getvalue())
            # A stamp check failing: the column line changed.
            p.write_text(make_csv(good_times()).replace("metric,frame,ns", "metric,slot,ns"),
                         encoding="utf-8")
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(m6_qnx_summary.main([d]), 1)
            self.assertIn("no figures printed", buf.getvalue())
        with tempfile.TemporaryDirectory() as d:
            with redirect_stdout(io.StringIO()):
                # no m6-qnx-time CSV
                self.assertEqual(m6_qnx_summary.main([d]), 1)
        self.assertEqual(m6_qnx_summary.main(["/nonexistent/folder"]), 2)


class ScriptTests(unittest.TestCase):
    SCRIPT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools",
                          "m6_qnx_time.sh")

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
        # With no guest (GUEST_DIR empty) the script stops at one of its checks before running
        # anything, and the output folder is not created.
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
