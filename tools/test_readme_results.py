#!/usr/bin/env python3
# Tests for readme_results.py: the block from made-up TEST DATA results, and the README markers.
import io
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# noqa: E402
import analyse
# noqa: E402
import readme_results
# noqa: E402
import test_analyse as ta

BEFORE = "# Title\n\nText before.\n\n"
AFTER = "\n\n## Limits\nText after.\n"


# Made-up results under root, as the committed results/ folder lays them out.
def write_results(root):
    root = Path(root)
    data = root / "in"
    ta.write_frames(root / "frames")
    ta.write_reference(root / "reference-focus.csv")
    ta.write_claim_data(data / "results")
    with redirect_stderr(io.StringIO()):
        analyse.run(data / "results", root / "results/analysis", root / "frames",
                    commit=ta.FAKE_COMMIT, reference=root / "reference-focus.csv")
    bench = root / "results/bench"
    bench.mkdir(parents=True)
    for inh, base_ms, prio in (("on", 1, 50), ("off", 20, 10)):
        rows = [{"seq": i, "t_send_ns": 0, "t_reply_ns": (base_ms * 1000 + i) * 1000,
                 "outcome": "ok", "err": None, "server_prio": prio} for i in range(1, 21)]
        cfg = [f"# bench: {ta.TEST_LINE}", "run.base_seed = 1", "run.repeat = 0",
               f"bench.inheritance = {inh}"]
        (bench / f"bench-request-inherit-{inh}.csv").write_text(
            ta.stamped("bench-request", "bench.conf", cfg, 1, rows, writer="bench"))
    ft = root / "results/focusd-time"
    ft.mkdir(parents=True)
    rows = [{"sweep_id": i, "method": m, "t_request_ns": 0, "t_reply_ns": (5 + k) * 10**9 + i,
             "frames_captured": 9, "status": "ok"}
            for k, m in enumerate(("clearsweep", "stopgo")) for i in range(1, 4)]
    cfg = [f"# focusd-time: {ta.TEST_LINE}", "run.base_seed = 1", "run.repeat = 0"]
    (ft / "focusd-sweep.csv").write_text(
        ta.stamped("focusd-sweep", "ft.conf", cfg, 1, rows, writer="focusd"))
    m6 = root / "results/m6-qnx"
    m6.mkdir(parents=True)
    # brenner 1..5 ms, the others 2x brenner
    rows = [{"metric": m, "frame": i, "ns": (i + 1) * 10**6 * (1 if m == "brenner" else 2)}
            for m in ("brenner", "tenengrad", "normvar", "laplacian") for i in range(5)]
    cfg = [f"# m6-qnx: {ta.TEST_LINE}", "run.base_seed = 1", "run.repeat = 0"]
    (m6 / "m6-qnx-time.csv").write_text(
        ta.stamped("m6-qnx-time", "m6.conf", cfg, 1, rows, writer="m6_time"))
    (root / "results/matrix").mkdir(parents=True)
    (root / "results/matrix/MANIFEST.txt").write_text(
        f"# test manifest\ngit_commit: {ta.FAKE_COMMIT}\nbatches: test (done, 1 configs)\n")


def run_main(*args):
    out = io.StringIO()
    with redirect_stdout(out), redirect_stderr(out):
        rc = readme_results.main(list(args))
    return rc, out.getvalue()


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.tmp.name)
        write_results(cls.root)
        cls.block = readme_results.build_block(cls.root)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.readme = self.root / "README.md"
        self.readme.write_text(BEFORE + readme_results.START + "\n" + readme_results.END + AFTER)

    def main(self, cmd, *extra):
        args = [cmd, "--readme", str(self.readme), "--root", str(self.root)]
        if cmd == "check":
            args += ["--out", str(self.root / "build/block.md")]
        return run_main(*args, *extra)


class TestBlock(Base):
    def test_sections_in_order(self):
        titles = [l.split("</b>")[0].split("<b>")[1] for l in self.block.splitlines()
                  if l.startswith("<summary>")]
        self.assertEqual(titles, ["Priority inheritance", "Time to focus and final focus error",
                                  "z per frame", "Recovery from faults",
                                  "Where the time per tile goes",
                                  "focusd's time per tile per method",
                                  "Focus metric cost on QNX"])

    # Medians by nearest rank of 1..5 ms and 2..10 ms; QEMU guest named.
    def test_m6_qnx_section(self):
        self.assertIn("3.000 ms for Brenner, 6.000 ms for Tenengrad, 6.000 ms for normalised "
                      "variance and 6.000 ms for OpenFlexure's Laplacian, 5 frames each.",
                      self.block)
        self.assertIn("| OpenFlexure's Laplacian | 5 | 6.000 | 10.000 | 10.000 |", self.block)
        self.assertIn("QEMU guest", self.block)
        self.assertIn("Source: `results/m6-qnx/`", self.block)

    def test_names_source_and_generator(self):
        self.assertIn(f"commit `{ta.FAKE_COMMIT}`", self.block)
        self.assertIn("batches test (done, 1 configs)", self.block)
        self.assertIn("make readme", self.block.splitlines()[0])

    # The summary sentence carries summary.csv's pooled p95s at 4 x T exactly as written there.
    def test_sentences_filled_from_numbers(self):
        pooled, _ = readme_results.read_summary((self.root / "results/analysis/summary.csv")
                                                .read_text())
        on = pooled[("m3", "inspectd 4 x T, inheritance on")]["wait_p95_ms"]
        off = pooled[("m3", "inspectd 4 x T, inheritance off")]["wait_p95_ms"]
        self.assertIn(f"p95 wait per capture {on} ms with inheritance, {off} ms without, at 4 x T",
                      self.block)
        self.assertIn("**Claim (m3): MET.**", self.block)
        self.assertIn("results/analysis/tables.md#measurement-2-where-the-time-per-tile-goes",
                      self.block)
        self.assertIn("docs/images/results/m2-time-per-tile.png", self.block)

    def test_no_machine_path(self):
        self.assertNotIn(str(self.root), self.block)
        self.assertNotIn("/home/", self.block)


class TestMarkers(Base):
    def test_write_changes_only_between_markers(self):
        rc, _ = self.main("write")
        self.assertEqual(rc, 0)
        text = self.readme.read_text()
        self.assertTrue(text.startswith(BEFORE + readme_results.START + "\n"))
        self.assertTrue(text.endswith(readme_results.END + AFTER))
        self.assertEqual(text, BEFORE + readme_results.START + "\n" + self.block
                         + readme_results.END + AFTER)

    def test_twice_changes_nothing(self):
        self.main("write")
        once = self.readme.read_text()
        self.main("write")
        self.assertEqual(self.readme.read_text(), once)

    def test_marker_errors_refused(self):
        s, e = readme_results.START, readme_results.END
        cases = {"no start": BEFORE + e + AFTER, "no end": BEFORE + s + AFTER,
                 "two starts": BEFORE + s + "\n" + s + "\n" + e + AFTER,
                 "two ends": BEFORE + s + "\n" + e + "\n" + e + AFTER,
                 "out of order": BEFORE + e + "\n" + s + AFTER}
        for name, text in cases.items():
            self.readme.write_text(text)
            rc, out = self.main("write")
            self.assertEqual(rc, 1, name)
            self.assertIn("STOPPED", out, name)
            self.assertEqual(self.readme.read_text(), text, name)

    def test_check_passes_then_catches_a_hand_edit(self):
        self.main("write")
        rc, out = self.main("check")
        self.assertEqual(rc, 0, out)
        text = self.readme.read_text()
        n = text.split("\n").index(next(l for l in text.split("\n") if l.startswith("| fault crash")))
        lines = text.split("\n")
        lines[n] = lines[n].replace("| 5 |", "| 6 |", 1)
        self.readme.write_text("\n".join(lines))
        rc, out = self.main("check")
        self.assertEqual(rc, 1)
        self.assertIn("differs", out)
        self.assertIn("| fault crash", out)

    def test_check_fails_before_the_first_write(self):
        rc, out = self.main("check")
        self.assertEqual(rc, 1)
        self.assertIn("differs", out)


# Empty values in a copy of the made-up results: shown as "–", or refused with a clear message.
class TestEmptyValues(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        write_results(self.root)
        self.summary = self.root / "results/analysis/summary.csv"
        self.readme = self.root / "README.md"
        self.readme.write_text(BEFORE + readme_results.START + "\n" + readme_results.END + AFTER)

    def tearDown(self):
        self.tmp.cleanup()

    # summary.csv with the value of every pooled row of this statistic (and condition) emptied
    def blank(self, statistic, cond_start=""):
        lines = []
        for ln in self.summary.read_text().splitlines():
            f = ln.split(",")
            if len(f) == 6 and f[2] == "all" and f[3] == statistic and f[1].startswith(cond_start):
                f[4] = ""
            lines.append(",".join(f))
        self.summary.write_text("\n".join(lines) + "\n")

    def write(self):
        return run_main("write", "--readme", str(self.readme), "--root", str(self.root))

    def test_empty_time_shows_a_dash(self):
        self.blank("tile_total_median_ms", "clearsweep; backlash on")
        rc, out = self.write()
        self.assertEqual(rc, 0, out)
        self.assertIn("ClearSweep – ms (take-up moves –, sweep –", self.readme.read_text())

    def test_empty_count_is_refused_without_a_traceback(self):
        self.blank("tiles_lost", "fault crash")
        before = self.readme.read_text()
        rc, out = self.write()
        self.assertEqual(rc, 1)
        self.assertIn("STOPPED", out)
        self.assertIn("empty tiles_lost for m5 'fault crash'", out)
        self.assertNotIn("Traceback", out)
        self.assertEqual(self.readme.read_text(), before)

    def test_not_a_number_is_refused_without_a_traceback(self):
        self.summary.write_text(self.summary.read_text().replace(
            ",all,repeats,5,", ",all,repeats,five,", 1))
        rc, out = self.write()
        self.assertEqual(rc, 1)
        self.assertIn("is not a number", out)
        self.assertNotIn("Traceback", out)


if __name__ == "__main__":
    unittest.main()
