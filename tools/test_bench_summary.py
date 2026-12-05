"""Host tests for tools/bench_summary.py, on hand-made bench-request CSVs (not measurements)."""

import io
import os
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import bench_summary

STAMP = """# stamp: 1
# format: bench-request
# writer: bench-client
# git_commit: 0123456789abcdef0123456789abcdef01234567
# config_file: {name}
# seed: 1
# qemu_version: QEMU emulator version (test)
# qemu_args: qemu-system-x86_64 (test)
# host_cpu: test CPU
# kvm: on
# vcpus: 2
# guest_ram_mb: 2048
# config_lines: 4
# config: # test
# config: run.base_seed = 1
# config: run.repeat = 0
# config: bench.inheritance  = {inh}   # a comment
seq,t_send_ns,t_reply_ns,outcome,err,server_prio
"""


def make_csv(name, inh, waits_ms, timeouts=0, errors=0, prio=50):
    """A bench-request CSV whose ok rows have the given waits (ms) and server priority, then
    timeouts and errors."""
    rows = []
    t = 1000
    for w in waits_ms:
        rows.append(f"{len(rows) + 1},{t},{t + int(round(w * 1e6))},ok,,{prio}")
        t += 10**8
    for _ in range(timeouts):
        rows.append(f"{len(rows) + 1},{t},{t + 66700000},timeout,ETIMEDOUT,")
        t += 10**8
    for _ in range(errors):
        rows.append(f"{len(rows) + 1},{t},{t + 5},error,ESRCH,")
        t += 10**8
    return STAMP.format(name=name, inh=inh) + "\n".join(rows) + "\n# pings: none\n"


class PercentileTests(unittest.TestCase):
    def test_nearest_rank(self):
        v = list(range(1, 101))            # 1..100
        self.assertEqual(bench_summary.percentile(v, 50), 50)
        self.assertEqual(bench_summary.percentile(v, 95), 95)
        self.assertEqual(bench_summary.percentile(v, 99), 99)
        self.assertEqual(bench_summary.percentile(v, 100), 100)
        self.assertEqual(bench_summary.percentile([7], 50), 7)
        self.assertEqual(bench_summary.percentile([1, 2, 3], 50), 2)   # rank ceil(1.5) = 2


class SummaryTests(unittest.TestCase):
    def test_summarise_counts_and_waits(self):
        s = bench_summary.summarise(make_csv("on.conf", "on", [1, 2, 3, 4], timeouts=2,
                                             errors=1))
        self.assertEqual(s["config_file"], "on.conf")
        self.assertEqual(s["inheritance"], "on")
        self.assertEqual((s["requests"], s["ok"], s["timeout"], s["error"]), (7, 4, 2, 1))
        self.assertAlmostEqual(s["median"], 2.0)
        self.assertAlmostEqual(s["max"], 4.0)
        self.assertEqual(s["server_prio"], {"50": 4})   # answered requests only

    def test_no_answered_requests(self):
        s = bench_summary.summarise(make_csv("off.conf", "off", [], timeouts=3))
        self.assertEqual(s["ok"], 0)
        self.assertIsNone(s["median"])
        self.assertIsNone(s["max"])
        self.assertEqual(s["server_prio"], {})

    def test_fmt_prios(self):
        self.assertEqual(bench_summary.fmt_prios({}), "-")
        self.assertEqual(bench_summary.fmt_prios({"50": 1000}), "50:1000")
        self.assertEqual(bench_summary.fmt_prios({"50": 3, "10": 997}), "10:997 50:3")

    def test_main_prints_one_line_per_file(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, "bench-request-a.csv").write_text(make_csv("a.conf", "on", [0.1] * 10))
            Path(d, "bench-request-b.csv").write_text(make_csv("b.conf", "off", [5.0] * 10,
                                                               prio=10))
            out = io.StringIO()
            with redirect_stdout(out):
                rc = bench_summary.main([d])
            self.assertEqual(rc, 0)
            text = out.getvalue()
            self.assertIn("bench-request-a.csv", text)
            self.assertIn("bench-request-b.csv", text)
            self.assertIn("5.000", text)
            self.assertIn("50:10", text)
            self.assertIn("10:10", text)

    def test_main_refuses_a_broken_file(self):
        with tempfile.TemporaryDirectory() as d:
            bad = make_csv("a.conf", "on", [1.0]).replace("# pings: none\n", "")
            Path(d, "bench-request-a.csv").write_text(bad)
            out = io.StringIO()
            with redirect_stdout(out):
                rc = bench_summary.main([d])
            self.assertEqual(rc, 1)
            self.assertIn("no statistics printed", out.getvalue())

    def test_main_empty_and_missing_folder(self):
        with tempfile.TemporaryDirectory() as d:
            with redirect_stdout(io.StringIO()):
                self.assertEqual(bench_summary.main([d]), 1)
                self.assertEqual(bench_summary.main([os.path.join(d, "nope")]), 2)


if __name__ == "__main__":
    unittest.main()
