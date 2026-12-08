# Tests for m6_offline.py, m6_sheet.py and focuslib.py on made-up TEST DATA stacks, worked by hand.
# Needs build/libfocus.so (make builds it before make test).
import contextlib
import io
import random
import re
import shutil
import tempfile
import unittest
from unittest import mock
from pathlib import Path

import numpy as np

import focuslib
import m6_offline as m6
import m6_sheet

LIB = focuslib.FocusLib()

# ---------------------------------------------------------------- made-up frames and stacks

W, H = 16, 8
PLANES = 5
BASE = 100


# W x H frame of columns base, base, base+a, base+a: each pixel differs by a from two to its right,
# so Brenner = a^2 (W-2) H, every metric grows with a, normvar = (a^2/4) / (base + a/2).
def stripe_frame(a, base=BASE):
    row = np.array([base, base, base + a, base + a] * (W // 4), dtype=np.uint8)
    return np.tile(row, (H, 1))


# Stripe contrast per plane: 120 at the sharpest plane, 40 less per plane away from it.
def contrasts(sharpest):
    return [max(0, 120 - 40 * abs(k - sharpest)) for k in range(PLANES)]


# TEST DATA stacks: name -> (index stack field, x, y, lowest z steps, spacing, sharpest plane)
def test_stacks():
    s = {"zea/8": ("zea/8", 0, 0, 6895, 20, 2), "USAF/11": ("USAF/11", 0, 0, 1134, 50, 2)}
    for i in range(20):
        x, y = (i % 5) * 1000, (i // 5) * 800
        s[f"tile_example/{x}_{y}"] = ("tile_example", x, y, -1500 - 10 * i, 10, 1 + i % 3)
    return s


# its plane 0 is near-black: every pixel 5
DARK_TILE = "tile_example/0_0"


# Writes the TEST DATA frames and index.txt under root; returns the stack table.
def write_frames(root):
    stacks = test_stacks()
    lines = ["# TEST DATA for tools/test_m6.py", "# um_per_step: 0.05",
             "# columns: stack tile_x tile_y plane z_steps z_um width height file"]
    for sid, (name, x, y, z0, sp, sharp) in stacks.items():
        d = Path(root) / sid.replace("/", "_")
        d.mkdir(parents=True)
        for k, a in enumerate(contrasts(sharp)):
            z = z0 + k * sp
            f = stripe_frame(a)
            if sid == DARK_TILE and k == 0:
                f = np.full((H, W), 5, dtype=np.uint8)
            rel = f"{d.name}/{z}.raw"
            f.tofile(Path(root) / rel)
            lines.append(f"{name} {x} {y} {k} {z} {z * 0.05:.4f} {W} {H} {rel}")
    (Path(root) / "index.txt").write_text("\n".join(lines) + "\n")
    return stacks


# Picks at each stack's sharpest plane; drop removes the last rows; override {sid: z}.
def write_picks(path, stacks, chosen, drop=0, override=None):
    rows = []
    for sid in chosen[:len(chosen) - drop]:
        _, _, _, z0, sp, sharp = stacks[sid]
        z = (override or {}).get(sid, z0 + sharp * sp)
        rows.append(f"{sid},{z},TEST DATA")
    Path(path).write_text("stack,sharpest_plane_z_steps,notes\n" + "\n".join(rows) + "\n")


class Fixture(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.frames = self.tmp / "frames"
        self.stacks = write_frames(self.frames)
        _, idx = m6.read_index(self.frames)
        self.index = idx
        self.chosen = m6.choose_stacks(idx)
        self.picks = self.tmp / "picks.csv"
        self.out = self.tmp / "out"
        self.saved_min = m6.MIN_TIMED_FRAMES

    def tearDown(self):
        m6.MIN_TIMED_FRAMES = self.saved_min
        shutil.rmtree(self.tmp)

    def main(self, *extra):
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            rc = m6.main(["--frames", str(self.frames), "--picks", str(self.picks),
                          "--out", str(self.out), *extra])
        return rc, err.getvalue()


# ---------------------------------------------------------------- the library through ctypes

# libfocus.so gives the same scores as tests/test_focus.c's hand-worked images.
class LibraryMatchesHandWorked(unittest.TestCase):

    IMG_A = np.array([[10, 20, 30, 40], [10, 50, 30, 40], [10, 20, 30, 40]], dtype=np.uint8)

    def test_image_a(self):
        # Values from tests/test_focus.c, test_metrics_image_a (worked there by hand).
        self.assertEqual(LIB.score("brenner", self.IMG_A), 2100.0)
        self.assertEqual(LIB.score("tenengrad", self.IMG_A), 6800.0)
        self.assertEqual(LIB.score("laplacian", self.IMG_A), 7650.0)
        self.assertAlmostEqual(LIB.score("normvar", self.IMG_A), 2025.0 / 330.0, places=12)

    def test_image_b_laplacian(self):
        # One bright pixel of 10 in a 3 x 3 black image: L = -40, squared 1600 (test_focus.c).
        img = np.array([[0, 0, 0], [0, 10, 0], [0, 0, 0]], dtype=np.uint8)
        self.assertEqual(LIB.score("laplacian", img), 1600.0)

    def test_stripe_brenner(self):
        # The made-up stripe frame: a^2 * (W-2) * H = 120^2 * 14 * 8 = 1,612,800.
        self.assertEqual(LIB.score("brenner", stripe_frame(120)), 1612800.0)

    def test_guard(self):
        # All pixels 5: mean 5, brightest 1 % at 5; both under the defaults (20, 50): rejected.
        self.assertEqual(LIB.guard(np.full((H, W), 5, dtype=np.uint8)), (5.0, 5, False))
        # Stripe a = 40: mean 100 + 20 = 120, brightest level 140: accepted.
        self.assertEqual(LIB.guard(stripe_frame(40)), (120.0, 140, True))

    def test_too_small_is_an_error(self):
        with self.assertRaises(focuslib.FocusError):
            LIB.score("brenner", np.zeros((1, 2), dtype=np.uint8))


# ---------------------------------------------------------------- Sun et al.'s criteria

# Curve 1: positions 0..6, scores 1 3 2 8 5 6 0; the pick at position 2.
class Criteria(unittest.TestCase):

    POS = [0, 1, 2, 3, 4, 5, 6]
    S = [1, 3, 2, 8, 5, 6, 0]

    def c(self):
        return m6.criteria(self.POS, self.S, 2)

    def test_accuracy(self):
        # The highest score, 8, is at position 3; the pick is at 2: |3 - 2| = 1 plane.
        self.assertEqual(self.c()["best"], 3)
        self.assertEqual(self.c()["accuracy"], 1)

    def test_range(self):
        # Left of the peak: 2 (pos 2) <= 8, then 3 (pos 1) > 2, so the left minimum is pos 2.
        # Right: 5 (pos 4) <= 8, then 6 (pos 5) > 5, so the right minimum is pos 4. 4 - 2 = 2.
        self.assertEqual(self.c()["range"], 2)

    def test_false_maxima(self):
        # Local maxima: 3 at pos 1 (1 < 3 > 2) and 6 at pos 5 (5 < 6 > 0); 8 is the global one.
        self.assertEqual(self.c()["false_maxima"], 2)

    def test_width(self):
        # Scaled n = s/8: 1/8 3/8 2/8 1 5/8 6/8 0; left crossing 2 + 0.25/0.75 = 2 + 1/3,
        # right 5 + 0.25/0.75 = 5 + 1/3; width 3.
        self.assertAlmostEqual(self.c()["width"], 3.0, places=12)

    def test_noise_level(self):
        # In eighths, second differences at i = 1, 2, 4, 5 (peak left out): 3, -7, -4, 7;
        # sum of squares (9 + 49 + 16 + 49) / 64 = 123/64.
        self.assertAlmostEqual(self.c()["noise_level"], 123.0 / 64.0, places=12)

    def test_plateaus_and_ends(self):
        # Scores 5 5 1 4 4 2 9 (peak last): maxima (5 5) and (4 4), so 2 false; range pos 5 to 6;
        # scaled (s-1)/8 crosses 0.5 at 5 + 3/7, right end 6: width 4/7.
        c = m6.criteria(self.POS, [5, 5, 1, 4, 4, 2, 9], 6)
        self.assertEqual((c["best"], c["accuracy"], c["false_maxima"], c["range"]), (6, 0, 2, 1))
        self.assertAlmostEqual(c["width"], 4.0 / 7.0, places=12)

    def test_flat_curve(self):
        # All scores equal: the first frame is the sharpest; no false maxima; the range and width
        # are the whole stack (0 to 2); n = 0 everywhere, so noise 0.
        c = m6.criteria([0, 1, 2], [3, 3, 3], 1)
        self.assertEqual((c["best"], c["false_maxima"], c["range"], c["width"], c["noise_level"]),
                         (0, 0, 2, 2, 0.0))

    def test_tie_takes_lowest_z(self):
        self.assertEqual(m6.sharpest_index([1, 7, 7, 2]), 1)


# ---------------------------------------------------------------- the rule

# Made-up numbers for 4 stacks. Brenner's error per stack is 1, 1, 1, 1 planes.
class Rule(unittest.TestCase):

    def run_rule(self, err, fooled, ms):
        errors = {"brenner": [1, 1, 1, 1]}
        errors.update(err)
        return m6.apply_rule(errors, fooled, ms, 4)

    def test_passes_two_of_three_brenner_stays(self):
        # tenengrad: closer on 3 of 4 stacks (test 1 pass), fooled 2 vs 1 (test 2 fail), time ratio
        # 2 (test 3 pass): 2 of 3, so Brenner stays.
        rows, winner, _ = self.run_rule(
            {"tenengrad": [0, 0, 0, 2], "laplacian": [1, 1, 1, 1], "normvar": [2, 2, 2, 2]},
            {"brenner": 1, "tenengrad": 2, "laplacian": 0, "normvar": 0},
            {"brenner": 0.5, "tenengrad": 1.0, "laplacian": 0.5, "normvar": 0.5})
        t = next(r for r in rows if r["metric"] == "tenengrad")
        self.assertEqual((t["closer"], t["test1"], t["test2"], t["test3"], t["passes"]),
                         (3, True, False, True, False))
        # laplacian ties on every stack: closer on 0; ties count for Brenner: test 1 FAIL.
        lap = next(r for r in rows if r["metric"] == "laplacian")
        self.assertEqual((lap["closer"], lap["brenner_or_tie"], lap["test1"]), (0, 4, False))
        self.assertEqual(winner, "brenner")

    def test_half_and_half_is_not_enough(self):
        # Closer on 2 of 4: 2 > 2 is false, so test 1 FAILS (ties count for Brenner).
        rows, winner, _ = self.run_rule(
            {"tenengrad": [0, 0, 1, 1], "laplacian": [9] * 4, "normvar": [9] * 4},
            {m: 0 for m in m6.C_METRICS}, {m: 1.0 for m in m6.C_METRICS})
        self.assertFalse(rows[0]["test1"])
        self.assertEqual(winner, "brenner")

    def test_time_limit_is_three_times(self):
        # normvar closer on all 4, fooled as often as Brenner (equal passes), time exactly 3x:
        # 1.5 / 0.5 = 3 <= 3, PASS; so normvar wins. At 1.51 ms it would fail.
        args = ({"tenengrad": [9] * 4, "laplacian": [9] * 4, "normvar": [0] * 4},
                {m: 1 for m in m6.C_METRICS})
        _, winner, _ = self.run_rule(*args, {"brenner": 0.5, "tenengrad": 0.5, "laplacian": 0.5,
                                             "normvar": 1.5})
        self.assertEqual(winner, "normvar")
        _, winner, _ = self.run_rule(*args, {"brenner": 0.5, "tenengrad": 0.5, "laplacian": 0.5,
                                             "normvar": 1.51})
        self.assertEqual(winner, "brenner")

    def test_two_pass_closer_on_more_wins(self):
        # tenengrad closer on 3, laplacian closer on 4; both pass tests 2 and 3: laplacian wins.
        _, winner, _ = self.run_rule(
            {"tenengrad": [0, 0, 0, 5], "laplacian": [0] * 4, "normvar": [9] * 4},
            {m: 0 for m in m6.C_METRICS}, {m: 1.0 for m in m6.C_METRICS})
        self.assertEqual(winner, "laplacian")

    def test_two_pass_tie_is_undecided(self):
        _, winner, note = self.run_rule(
            {"tenengrad": [0] * 4, "laplacian": [0] * 4, "normvar": [9] * 4},
            {m: 0 for m in m6.C_METRICS}, {m: 1.0 for m in m6.C_METRICS})
        self.assertEqual(winner, "undecided")
        self.assertIn("left to a decision", note)


# ---------------------------------------------------------------- reference focus helpers

class Consensus(unittest.TestCase):
    def test_median_and_rounding(self):
        # Four sharpest-plane z: 10 20 30 40 -> median 25, halfway between planes 20 and 30:
        # the lower one, 20.
        self.assertEqual(m6.consensus_z([10, 20, 30, 40]), 25)
        self.assertEqual(m6.nearest_plane([0, 10, 20, 30, 40], 25), 20)
        # 10 10 30 40 -> median 20, a plane itself.
        self.assertEqual(m6.nearest_plane([0, 10, 20, 30, 40], m6.consensus_z([10, 10, 30, 40])),
                         20)
        # 0 0 0 30 -> median 0.
        self.assertEqual(m6.consensus_z([0, 30, 0, 0]), 0)
        # 26 is nearer 30 than 20.
        self.assertEqual(m6.nearest_plane([0, 10, 20, 30, 40], 26), 30)


# ---------------------------------------------------------------- stacks and picks refusals

class StacksAndPicks(Fixture):
    def test_twenty_stacks_seeded(self):
        self.assertEqual(len(self.chosen), 20)
        self.assertEqual(self.chosen[:2], ["zea/8", "USAF/11"])
        # same seed, same list
        self.assertEqual(self.chosen, m6.choose_stacks(self.index))
        self.assertEqual(len(set(self.chosen)), 20)

    def refused(self, needle):
        rc, err = self.main()
        self.assertEqual(rc, 1)
        self.assertIn("refused, nothing written", err)
        self.assertIn(needle, err)
        self.assertFalse(self.out.exists(), "an output folder was written")

    def test_missing_file(self):
        self.refused("is missing")

    def test_fewer_than_twenty(self):
        write_picks(self.picks, self.stacks, self.chosen, drop=1)
        self.refused("has 19 of the 20 stacks")

    def test_empty_z_counts_as_missing(self):
        write_picks(self.picks, self.stacks, self.chosen)
        text = self.picks.read_text().replace(f"zea/8,{6895 + 40},", "zea/8,,")
        self.picks.write_text(text)
        self.refused("has 19 of the 20 stacks")

    def test_z_not_a_plane(self):
        write_picks(self.picks, self.stacks, self.chosen, override={"zea/8": 6896})
        self.refused("zea/8: z 6896 is not a plane")

    def test_unknown_and_repeated_stack(self):
        write_picks(self.picks, self.stacks, self.chosen)
        self.picks.write_text(self.picks.read_text() + "tile_example/9_9,1,\n")
        self.refused("is not one of the 20 test stacks")
        write_picks(self.picks, self.stacks, self.chosen)
        self.picks.write_text(self.picks.read_text() + "zea/8,6895,\n")
        self.refused("zea/8 has two rows")

    def test_failed_check_writes_nothing(self):
        # Only 110 TEST DATA frames, under the 1,000 needed for host timing: a check fails.
        write_picks(self.picks, self.stacks, self.chosen)
        rc, err = self.main()
        self.assertEqual(rc, 1)
        self.assertIn("1 checks failed; nothing written", err)
        self.assertFalse(self.out.exists())


# ---------------------------------------------------------------- a whole run on TEST DATA

class WholeRun(Fixture):
    def setUp(self):
        super().setUp()
        write_picks(self.picks, self.stacks, self.chosen)
        # the TEST DATA has 110 frames, not 1,000
        m6.MIN_TIMED_FRAMES = 1
        rc, err = self.main()
        self.assertEqual(rc, 0, err)
        self.files = {n: (self.out / n).read_text() for n in m6.OUTPUT_FILES}

    def rows(self, name):
        lines = [l for l in self.files[name].splitlines() if l and not l.startswith("#")]
        cols = lines[0].split(",")
        return [dict(zip(cols, l.split(","))) for l in lines[1:]]

    def test_labels_in_every_output(self):
        for name, text in self.files.items():
            self.assertIn("an approximation of OpenFlexure's colour hardware encoder; computed "
                          "on grey frames", text, name)
            self.assertIn("jpeg_quality: 75 (source: OpenFlexure server v2.10.1", text, name)
            self.assertIn("seeds: stacks=19", text, name)
            self.assertIn("git_hash", text, name)
            self.assertRegex(text, r"git_commit: [0-9a-f]{40}", name)
            self.assertIn("SYNTHETIC", text, name)
            self.assertRegex(text, r"versions: python \d+\.\d+\.\d+, numpy \S+, Pillow \S+, "
                                   r"Pillow libjpeg \S+", name)

    def test_offline_rows(self):
        rows = self.rows("m6-offline.csv")
        # stacks x metrics x conditions
        self.assertEqual(len(rows), 20 * 5 * 4)
        # Every TEST DATA stack peaks at its picked plane, so on the original stacks every
        # metric's accuracy is 0 (JPEG size included: more stripe contrast, a bigger file).
        for r in rows:
            if r["condition"] == "original":
                self.assertEqual(r["accuracy_planes"], "0.0000", r)
        # zea/8 contrast 40 80 120 80 40: Brenner 1 4 9 4 1 x 1600 x 112, scaled 0 .375 1 .375 0;
        # range 4, no false maxima, width 2.8 - 1.2 = 1.6 planes (1.6 µm), noise 2 x .0625 = 0.125.
        z = next(r for r in rows if r["stack"] == "zea/8" and r["metric"] == "brenner"
                 and r["condition"] == "original")
        self.assertEqual((z["range_planes"], z["false_maxima"], z["width_planes"], z["width_um"],
                          z["noise_level"]), ("4.0000", "0", "1.6000", "1.6000", "0.125"))

    def test_dark_frame_condition(self):
        # The inserted frame is near-black: mean 10, noise sigma 2 on a flat-ish copy. Every row
        # of that condition has one frame more than the stack.
        for r in self.rows("m6-offline.csv"):
            if r["condition"] == "dark_frame":
                self.assertEqual(r["frames"], "6")

    def test_fooled_counts(self):
        # 0 fooled for every metric: dimming halves every contrast, sigma-5 noise is far below the
        # contrast gaps, a near-black copy scores far lower; noisy jpeg_size is checked by rows.
        rows = self.rows("m6-offline.csv")
        count = {(m, c): sum(r["fooled"] == "1" for r in rows
                             if r["metric"] == m and r["condition"] == c)
                 for m in m6.METRICS for c in m6.CONDITIONS[1:]}
        for m in m6.METRICS:
            for c in m6.CONDITIONS[1:]:
                if (m, c) == ("jpeg_size", "noisy"):
                    continue
                self.assertEqual(count[(m, c)], 0, (m, c))
        orig = {r["stack"]: r["sharpest_z_steps"] for r in rows
                if r["metric"] == "jpeg_size" and r["condition"] == "original"}
        moved = sum(1 for r in rows if r["metric"] == "jpeg_size" and r["condition"] == "noisy"
                    and r["sharpest_z_steps"] != orig[r["stack"]])
        self.assertEqual(count[("jpeg_size", "noisy")], moved)
        # The original rows carry no fooled value.
        self.assertTrue(all(r["fooled"] == "" for r in rows if r["condition"] == "original"))
        # The summary table and the rule's totals: 0 for the four C metrics.
        md = self.files["m6-offline.md"]
        for m in m6.C_METRICS:
            self.assertIn(f"| {m} | 0 | 0 | 0 | 0 |", md)
        self.assertIn(f"| jpeg_size | 0 | {moved} | 0 | {moved} |", md)
        self.assertEqual(self.files["m6-rule.md"].count(
            "(near-black, dimmed, noisy; SYNTHETIC): 0 times; Brenner 0: PASS"), 3)

    def test_rule_file(self):
        text = self.files["m6-rule.md"]
        self.assertRegex(text, r"\nLoop metric by the rule: (brenner|tenengrad|laplacian|"
                               r"normvar|undecided)\n$")
        for m in ("tenengrad", "laplacian", "normvar"):
            self.assertIn(f"## {m}", text)
        # Every metric is exactly right on every stack, so none is closer than Brenner on any:
        # test 1 fails for all three and Brenner stays.
        self.assertEqual(text.count("closer than Brenner on 0 stacks; Brenner closer or tied on "
                                    "20: FAIL"), 3)
        self.assertTrue(text.endswith("Loop metric by the rule: brenner\n"))
        # Every timing line carries the marker make m6-check leaves out.
        for line in text.splitlines():
            if " ms" in line:
                self.assertIn(m6.TIMING_MARK, line)

    def test_guard(self):
        rows = self.rows("m6-guard.csv")
        stacks = [r for r in rows if r["row"] == "stack"]
        # every stack of the TEST DATA index
        self.assertEqual(len(stacks), 22)
        rejected = [r for r in rows if r["row"] == "rejected"]
        # Only plane 0 of tile 0_0 (all pixels 5): mean 5.00, brightest-1 % level 5.
        self.assertEqual(len(rejected), 1)
        r = rejected[0]
        self.assertEqual((r["stack"], r["tile_x"], r["tile_y"], r["plane"], r["mean"],
                          r["bright_level"]), ("tile_example", "0", "0", "0", "5.00", "5"))
        dark = next(r for r in stacks if r["stack"] == "tile_example" and r["tile_x"] == "0"
                    and r["tile_y"] == "0")
        self.assertEqual((dark["planes"], dark["rejected"]), ("5", "1"))

    def test_fit(self):
        rows = self.rows("m6-fit.csv")
        self.assertEqual(len(rows), 20 * 4)
        # zea/8 symmetric about plane 2: at fit fraction 0.75 only plane 2 passes, one frame added
        # each side, so the peak is exactly plane 2's 6935 steps = 346.75 µm, the pick: OK, 0 off.
        for r in rows:
            if r["stack"] == "zea/8":
                self.assertEqual((r["status"], r["peak_z_um"], r["pick_z_um"],
                                  r["peak_minus_pick_planes"], r["for_review"]),
                                 ("ok", "346.7500", "346.7500", "0.0000", "no"), r)
        # Tile 0_0: plane 0 near-black is rejected (20 % <= 25 %), leaving plane 1, the sharpest, as
        # the lowest accepted z: EDGE; its pick is not a stack end, so the row is marked for review.
        r = next(r for r in rows if r["stack"] == DARK_TILE and r["metric"] == "brenner")
        self.assertEqual((r["status"], r["reason"], r["rejected"], r["pick_at_end"],
                          r["for_review"]), ("edge", "best_at_end", "1", "no", "yes"))

    def test_reference(self):
        rows = self.rows("reference-focus.csv")
        # every stack of the index
        self.assertEqual(len(rows), 22)
        by = {(r["stack"], r["tile_x"], r["tile_y"]): r for r in rows}
        # zea/8: the by-eye pick, plane 2: z 6935 steps = 346.7500 um (the index's text).
        self.assertEqual((by[("zea/8", "0", "0")]["z_um"], by[("zea/8", "0", "0")]["rule"]),
                         ("346.7500", "by_eye_pick"))
        # Blood tile i = 7 (x 2000, y 800): lowest z -1570, sharpest plane 1 + 7 % 3 = 2:
        # all four metrics agree, so the consensus is z -1550 steps = -77.5000 um.
        r = by[("tile_example", "2000", "800")]
        self.assertEqual((r["z_um"], r["rule"]), ("-77.5000", "four_metric_consensus"))
        # A blood tile not among the 20 chosen still gets a row.
        self.assertEqual(sum(1 for r in rows if r["rule"] == "four_metric_consensus"), 20)

    # analyse.py reads the table without complaint.
    def test_reference_read_by_analyse(self):
        import analyse
        ref = self.out / "reference-focus.csv"
        text = ref.read_text()
        text = re.sub(r"git_commit: ([0-9a-f]{40})-dirty", r"git_commit: \1", text)
        ref.write_text(text)
        refs = analyse.References(self.frames, ref)
        self.assertEqual(refs.rules(), {"by_eye_pick": 2, "four_metric_consensus": 20})


# ---------------------------------------------------------------- the blind sheets

# dark_frame stubbed to a contrast-150 stripe (above any TEST DATA plane's 120) for zea/8 only,
# and the real near-black frame for every other stack.
class InsertedFrameIsSharpest(Fixture):

    def test_fooled_is_counted(self):
        write_picks(self.picks, self.stacks, self.chosen)
        m6.MIN_TIMED_FRAMES = 1
        real = m6.dark_frame

        def stub(frame, stack_no):
            return stripe_frame(150) if stack_no == 0 else real(frame, stack_no)

        with mock.patch.object(m6, "dark_frame", stub):
            files, failed, rule_line = m6.run(self.frames, self.picks, log=lambda *a: None)
        # The stub frame (mean 100 + 150/2 = 175) passes the guard, so the program's own check
        # fails for zea/8 only; main() would then write nothing (rule 8).
        self.assertEqual(len(failed), 1, failed)
        self.assertIn("zea/8: the inserted dark frame", failed[0])
        text = files["m6-offline.csv"]
        lines = [l for l in text.splitlines() if l and not l.startswith("#")]
        rows = [dict(zip(lines[0].split(","), l.split(","))) for l in lines[1:]]
        # zea/8 inserts between planes 2 and 3 (index 3 of 6, z 6945 steps); contrast 150 > 120, so
        # the inserted frame is the sharpest for all four C metrics: fooled == 1.
        self.assertEqual(m6.dark_frame_plan(0, PLANES), (1, 2))
        for m in m6.C_METRICS:
            r = next(r for r in rows if r["stack"] == "zea/8" and r["metric"] == m
                     and r["condition"] == "dark_frame")
            self.assertEqual((r["fooled"], r["sharpest_z_steps"]), ("1", "6945.0"), m)
            others = [r for r in rows if r["stack"] != "zea/8" and r["metric"] == m
                      and r["condition"] == "dark_frame"]
            self.assertEqual(len(others), 19)
            self.assertTrue(all(r["fooled"] == "0" for r in others), m)
            self.assertIn(f"| {m} | 0 | 0 | 1 | 1 |", files["m6-offline.md"])
        # The rule's test 2 totals count it: each challenger fooled once, Brenner once.
        self.assertEqual(files["m6-rule.md"].count(
            "(near-black, dimmed, noisy; SYNTHETIC): 1 times; Brenner 1: PASS"), 3)


# make m6-check: the rule's time test uses the timings stored in the committed m6-rule.md.
class RuleTimingsFromFile(Fixture):

    def setUp(self):
        super().setUp()
        write_picks(self.picks, self.stacks, self.chosen)
        m6.MIN_TIMED_FRAMES = 1
        rc, err = self.main()
        self.assertEqual(rc, 0, err)
        self.first = {n: (self.out / n).read_text() for n in m6.OUTPUT_FILES}
        self.stored = self.tmp / "committed-m6-rule.md"
        self.stored.write_text(self.first["m6-rule.md"])

    @staticmethod
    def compared(text):
        return [l for l in text.splitlines() if "git_commit:" not in l and m6.TIMING_MARK not in l]

    def test_stored_line_round_trips(self):
        ms = m6.read_rule_timings(self.stored)
        self.assertEqual(sorted(ms), sorted(m6.C_METRICS))
        line = next(l for l in self.first["m6-rule.md"].splitlines()
                    if l.startswith(m6.RULE_TIMINGS_PREFIX))
        self.assertIn("(measured on this run)", line)
        self.assertIn(m6.TIMING_MARK, line)

    def test_rerun_matches_apart_from_timing_lines(self):
        shutil.rmtree(self.out)
        rc, err = self.main("--rule-timings-from", str(self.stored))
        self.assertEqual(rc, 0, err)
        for n in m6.OUTPUT_FILES:
            self.assertEqual(self.compared((self.out / n).read_text()),
                             self.compared(self.first[n]), n)
        self.assertIn(f"(read from {self.stored})", (self.out / "m6-rule.md").read_text())

    def test_stored_timings_decide_the_time_test(self):
        # Stored: Brenner 1 ms, Tenengrad 2.5 (ratio 2.5, PASS), Laplacian 3 (exactly the
        # limit, PASS), normvar 3.5 (ratio 3.5, FAIL), whatever this run measures.
        text = "\n".join(m6.RULE_TIMINGS_PREFIX + " brenner=1.0 tenengrad=2.5 laplacian=3.0 "
                         "normvar=3.5 (measured on this run)" if l.startswith(
                             m6.RULE_TIMINGS_PREFIX) else l
                         for l in self.first["m6-rule.md"].splitlines())
        self.stored.write_text(text + "\n")
        shutil.rmtree(self.out)
        rc, err = self.main("--rule-timings-from", str(self.stored))
        self.assertEqual(rc, 0, err)
        rule = (self.out / "m6-rule.md").read_text()
        self.assertIn("2.5000 ms; Brenner 1.0000 ms; ratio 2.500 (limit 3): PASS", rule)
        self.assertIn("3.0000 ms; Brenner 1.0000 ms; ratio 3.000 (limit 3): PASS", rule)
        self.assertIn("3.5000 ms; Brenner 1.0000 ms; ratio 3.500 (limit 3): FAIL", rule)
        self.assertIn("brenner=1.0 tenengrad=2.5 laplacian=3.0 normvar=3.5", rule)

    def test_missing_or_bad_timings_refuse(self):
        for body in ("no timings here\n",
                     m6.RULE_TIMINGS_PREFIX + " brenner=1.0 tenengrad=2.0 laplacian=3.0\n",
                     m6.RULE_TIMINGS_PREFIX + " brenner=0 tenengrad=2.0 laplacian=3.0 "
                     "normvar=1.0\n"):
            self.stored.write_text(body)
            shutil.rmtree(self.out, ignore_errors=True)
            rc, err = self.main("--rule-timings-from", str(self.stored))
            self.assertEqual(rc, 1, body)
            self.assertIn("nothing written", err)
            self.assertFalse(self.out.exists(), body)
        shutil.rmtree(self.out, ignore_errors=True)
        rc, err = self.main("--rule-timings-from", str(self.tmp / "absent.md"))
        self.assertEqual(rc, 1)
        self.assertFalse(self.out.exists())

    def test_not_with_results(self):
        with self.assertRaises(m6.M6Error):
            m6.run(self.frames, self.picks, results_mode=True, log=lambda *a: None,
                   rule_timings_from=self.stored)


class Sheets(Fixture):
    def test_sheets_have_no_scores(self):
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(m6_sheet.main(["--frames", str(self.frames), "--out",
                                            str(self.out)]), 0)
        sheets = sorted((self.out / "sheets").glob("*.html"))
        self.assertEqual(len(sheets), 20)
        for s in sheets:
            text = s.read_text()
            low = text.lower()
            for word in ("score", "brenner", "tenengrad", "laplacian", "normvar", "variance",
                         "jpeg", "sharpness", "metric"):
                self.assertNotIn(word, low, s.name)
            # Only plane numbers and z appear as labels.
            for cap in re.findall(r"<figcaption>(.*?)</figcaption>", text):
                self.assertRegex(cap, r"^plane \d+, z -?\d+ steps \(-?\d+\.\d\d um\)$")
            self.assertEqual(text.count("<figure>"), PLANES)
        template = (self.out / "picks-template.csv").read_text().splitlines()
        self.assertEqual(template[0], "stack,sharpest_plane_z_steps,notes")
        self.assertEqual([l.split(",")[0] for l in template[1:]], self.chosen)
        self.assertTrue(all(l.endswith(",,") for l in template[1:]))


# ---------------------------------------------------------------- stack options

class StackOptions(Fixture):
    CHOICE = m6.StackChoice(("USAF/11", "zea/8"), "tile_example", 3, 7)
    ARGS = ("--fixed-stacks", "USAF/11,zea/8", "--n-blood", "3", "--stack-seed", "7")

    def expected(self):
        tiles = sorted(s for s in self.index if s.startswith("tile_example/"))
        return ["USAF/11", "zea/8"] + sorted(random.Random(7).sample(tiles, 3))

    def test_defaults_are_todays_values(self):
        self.assertEqual(m6.DEFAULT_CHOICE, m6.StackChoice(("zea/8", "USAF/11"), "tile_example", 18, 19))
        self.assertEqual(m6.DEFAULT_CHOICE.describe(),
                         "zea/8, USAF/11 and 18 blood tiles drawn with seed 19")
        with contextlib.redirect_stdout(io.StringIO()):
            m6_sheet.main(["--frames", str(self.frames), "--out", str(self.out)])
        self.assertEqual((self.out / "stacks.txt").read_text().splitlines()[:2],
                         ["# measurement 6 test stacks: zea/8, USAF/11 and 18 blood tiles drawn "
                          "with seed 19 (tools/m6_offline.py, choose_stacks)", "zea/8"])

    def test_non_default_choice_picks_the_expected_stacks(self):
        chosen = m6.choose_stacks(self.index, self.CHOICE)
        self.assertEqual(chosen, self.expected())
        self.assertEqual(len(chosen), 5)
        self.assertNotEqual(chosen[2:], m6.choose_stacks(self.index)[2:5])

    def test_another_tiled_stack_name(self):
        root = self.tmp / "other"
        root.mkdir()
        lines = ["# um_per_step: 0.1"]
        for name, x, y in (("scan", 0, 0), ("scan", 5, 0), ("scan", 9, 9), ("slide/1", 0, 0)):
            for k in range(3):
                lines.append(f"{name} {x} {y} {k} {10 * k} {k:.4f} {W} {H} f.raw")
        (root / "index.txt").write_text("\n".join(lines) + "\n")
        _, idx = m6.read_index(root, "scan")
        self.assertEqual(sorted(idx), ["scan/0_0", "scan/5_0", "scan/9_9", "slide/1"])
        choice = m6.StackChoice(("slide/1",), "scan", 2, 3)
        tiles = ["scan/0_0", "scan/5_0", "scan/9_9"]
        self.assertEqual(m6.choose_stacks(idx, choice),
                         ["slide/1"] + sorted(random.Random(3).sample(tiles, 2)))
        # no fixed stacks: tiles only
        self.assertEqual(m6.choose_stacks(idx, m6.StackChoice((), "scan", 3, 1)), tiles)
        # a blood stack that is not in the index has no tiles to draw
        with self.assertRaisesRegex(m6.M6Error, "only 0 tiles of mosaic to draw from"):
            m6.choose_stacks(idx, m6.StackChoice(("slide/1",), "mosaic", 1, 3))

    def test_a_fixed_tile_is_not_drawn_again(self):
        tiles = sorted(s for s in self.index if s.startswith("tile_example/"))
        chosen = m6.choose_stacks(self.index, m6.StackChoice((tiles[0],), "tile_example", 19, 1))
        self.assertEqual(len(chosen), 20)
        self.assertEqual(len(set(chosen)), 20)
        with self.assertRaisesRegex(m6.M6Error, "only 19 tiles"):
            m6.choose_stacks(self.index, m6.StackChoice((tiles[0],), "tile_example", 20, 1))

    def stopped(self, args, needle):
        rc, err = self.main(*args)
        self.assertEqual(rc, 1, err)
        self.assertIn("stopped, nothing written", err)
        self.assertIn(needle, err)
        self.assertFalse(self.out.exists(), "an output folder was written")

    def test_bad_options_stop(self):
        cases = {
            "missing fixed": (("--fixed-stacks", "zea/8,maize/2"), "index.txt has no stack maize/2"),
            "repeated fixed": (("--fixed-stacks", "zea/8,USAF/11,zea/8"), "names zea/8 twice"),
            "n-blood below 0": (("--n-blood", "-1"), "--n-blood is -1, below 0"),
            "n-blood too many": (("--n-blood", "21"),
                                 "--n-blood is 21, but index.txt has only 20 tiles of tile_example"),
            "wrong blood stack": (("--blood-stack", "scan"),
                                  "stack tile_example has two planes with the same z (it has 20 "
                                  "tiles; is it the tiled stack? --blood-stack is scan)"),
            "no stacks": (("--fixed-stacks", "", "--n-blood", "0"), "no test stacks"),
        }
        for label, (args, needle) in cases.items():
            with self.subTest(label):
                self.stopped(args, needle)

    def test_bad_option_values_are_usage_errors(self):
        for args in (("--fixed-stacks", "zea/8,,USAF/11"), ("--n-blood", "two"),
                     ("--stack-seed", "1.5")):
            with self.subTest(args):
                with contextlib.redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit):
                    self.main(*args)

    def test_sheets_with_options(self):
        with contextlib.redirect_stdout(io.StringIO()):
            rc = m6_sheet.main(["--frames", str(self.frames), "--out", str(self.out), *self.ARGS])
        self.assertEqual(rc, 0)
        lines = (self.out / "stacks.txt").read_text().splitlines()
        self.assertEqual(lines[0], "# measurement 6 test stacks: USAF/11, zea/8 and 3 blood tiles "
                                   "drawn with seed 7 (tools/m6_offline.py, choose_stacks)")
        self.assertEqual(lines[1], "# stack_options: --fixed-stacks USAF/11,zea/8 --blood-stack "
                                   "tile_example --n-blood 3 --stack-seed 7")
        self.assertEqual(lines[2:], self.expected())
        self.assertEqual(len(list((self.out / "sheets").glob("*.html"))), 5)

    def test_sheets_refuse_bad_options(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = m6_sheet.main(["--frames", str(self.frames), "--out", str(self.out),
                                "--n-blood", "99"])
        self.assertEqual(rc, 1)
        self.assertIn("--n-blood is 99", err.getvalue())
        self.assertFalse(self.out.exists())

    def test_picks_checked_against_the_chosen_stacks(self):
        chosen = self.expected()
        # picks for the default 20 stacks include stacks outside this choice
        write_picks(self.picks, self.stacks, self.chosen)
        rc, err = self.main(*self.ARGS)
        self.assertEqual(rc, 1)
        self.assertIn("is not one of the 5 test stacks", err)
        write_picks(self.picks, self.stacks, chosen, drop=1)
        rc, err = self.main(*self.ARGS)
        self.assertIn("has 4 of the 5 stacks", err)
        self.assertFalse(self.out.exists())

    def test_whole_run_with_options(self):
        chosen = self.expected()
        write_picks(self.picks, self.stacks, chosen)
        m6.MIN_TIMED_FRAMES = 1
        rc, err = self.main(*self.ARGS)
        self.assertEqual(rc, 0, err)
        opts = ("stack_options: --fixed-stacks USAF/11,zea/8 --blood-stack tile_example "
                "--n-blood 3 --stack-seed 7")
        for name in m6.OUTPUT_FILES:
            text = (self.out / name).read_text()
            self.assertIn(opts, text, name)
            self.assertIn("seeds: stacks=7 ", text, name)
        md = (self.out / "m6-offline.md").read_text()
        self.assertIn(f"Stacks: 5 ({', '.join(chosen)})", md)
        self.assertIn("stacks out of 5", md)
        self.assertIn("on the 5 stacks", (self.out / "m6-fit.csv").read_text())
        ref = (self.out / "reference-focus.csv").read_text()
        self.assertIn("by_eye_pick = the by-eye pick (USAF/11, zea/8)", ref)
        rows = [l.split(",") for l in ref.splitlines() if l and not l.startswith(("#", "stack,"))]
        self.assertEqual([r[0] for r in rows[:2]], ["USAF/11", "zea/8"])
        self.assertEqual({r[4] for r in rows[:2]}, {"by_eye_pick"})
        self.assertEqual({r[4] for r in rows[2:]}, {"four_metric_consensus"})
        self.assertEqual(len(rows), len(self.index))

    def test_default_run_has_no_stack_options_line(self):
        write_picks(self.picks, self.stacks, self.chosen)
        m6.MIN_TIMED_FRAMES = 1
        rc, err = self.main()
        self.assertEqual(rc, 0, err)
        for name in m6.OUTPUT_FILES:
            self.assertNotIn("stack_options", (self.out / name).read_text(), name)


if __name__ == "__main__":
    unittest.main()
