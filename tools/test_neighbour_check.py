# Unit tests for tools/neighbour_check.py on synthetic stacks: one random pattern blurred more
# further from a chosen sharpest plane, so the answers are known in advance; no real data is read.
import contextlib
import io
import os
import re
import shutil
import tempfile
import unittest

import numpy as np

import neighbour_check as nc

# small frames keep the tests fast; the script reads sizes from the index
W, H = 40, 32
PLANES = 9
# steps between planes, as in the real blood tiles
SPACING = 10
UM_PER_STEP = 0.05

# Synthetic grid, listed in the snake order expected with rows sharing one y:
# (x, y, z of the tile's lowest plane in steps, index of the sharpest plane)
GRID = [
    # sharpest z -960
    (0, 0, -1000, 4),
    # -1000: lowest plane; dz -40 steps = -2.0 um, exactly the threshold
    (1000, 0, -1000, 0),
    # -820: highest plane; dz +180 = +9.0 um
    (2000, 0, -900, 8),
    # -830; dz -10 = -0.5 um
    (2000, 800, -900, 7),
    # -1470; dz -640 = -32.0 um
    (1000, 800, -1500, 3),
    # -1450; dz +20 = +1.0 um
    (0, 800, -1500, 5),
]
EXPECTED_DZ_UM = [None, -2.0, 9.0, -0.5, -32.0, 1.0]


# Blur img (float array) by averaging each pixel with its 4 neighbours, `times` times.
def box_blur(img, times):
    for _ in range(times):
        p = np.pad(img, 1, mode="edge")
        img = (p[1:-1, 1:-1] + p[:-2, 1:-1] + p[2:, 1:-1] + p[1:-1, :-2] + p[1:-1, 2:]) / 5.0
    return img


# PLANES synthetic frames (uint8, H x W); plane `best` is the sharp one.
def synthetic_stack(best, seed):
    sharp = np.random.default_rng(seed).integers(0, 256, size=(H, W)).astype(np.float64)
    return [np.clip(np.rint(box_blur(sharp, 2 * abs(i - best))), 0, 255).astype(np.uint8)
            for i in range(PLANES)]


# Write synthetic frames and an index.txt in the converter's format under root.
def write_frames(root, grid, um_per_step=UM_PER_STEP, extra_rows=()):
    lines = ["# ClearSweep frame index, written by tools/convert.py",
             "# git_commit: " + "a" * 40,
             f"# um_per_step: {um_per_step}",
             "# columns: " + " ".join(nc.INDEX_COLUMNS)]
    for n, (x, y, z0, best) in enumerate(grid):
        folder = os.path.join(root, "tile_example", f"{x}_{y}")
        os.makedirs(folder, exist_ok=True)
        for i, frame in enumerate(synthetic_stack(best, seed=n)):
            z = z0 + i * SPACING
            rel = f"tile_example/{x}_{y}/{z}.raw"
            frame.tofile(os.path.join(root, rel))
            lines.append(f"tile_example {x} {y} {i} {z} {z * um_per_step:.4f} {W} {H} {rel}")
    lines.extend(extra_rows)
    with open(os.path.join(root, "index.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")


def read(path):
    with open(path) as f:
        return f.read()


class TempDirTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.frames = os.path.join(self.tmp, "frames")
        self.out = os.path.join(self.tmp, "out")
        os.makedirs(self.frames)

    def tearDown(self):
        shutil.rmtree(self.tmp)


class BrennerTest(unittest.TestCase):
    def test_hand_worked(self):
        # Row [0 0 3 3]: (3-0)^2 + (3-0)^2 = 18; row [1 2 3 4]: (3-1)^2 + (4-2)^2 = 8; frame 26.
        img = np.array([[0, 0, 3, 3], [1, 2, 3, 4]], dtype=np.uint8)
        self.assertEqual(nc.brenner(img), 26)

    def test_no_8_bit_overflow(self):
        # [0 0 255]: one term, (255-0)^2 = 65025. With 8-bit arithmetic it would wrap.
        self.assertEqual(nc.brenner(np.array([[0, 0, 255]], dtype=np.uint8)), 65025)

    def test_vertical_detail_is_ignored(self):
        # Every row is flat, so every horizontal difference is 0, though rows differ.
        img = np.array([[0, 0, 0], [255, 255, 255]], dtype=np.uint8)
        self.assertEqual(nc.brenner(img), 0)

    def test_synthetic_stack_peaks_at_known_plane(self):
        for best in range(PLANES):
            with self.subTest(best=best):
                scores = [nc.brenner(f) for f in synthetic_stack(best, seed=best)]
                self.assertEqual(nc.sharpest(scores), (best, 1))


class SharpestAndOrderTest(unittest.TestCase):
    def test_tie_takes_lowest_z_and_counts(self):
        self.assertEqual(nc.sharpest([5, 7, 7, 1]), (1, 2))
        self.assertEqual(nc.sharpest([9, 7, 7, 1]), (0, 1))

    def test_snake_rows_share_y(self):
        keys = [(x, y) for x in (0, 1, 2) for y in (10, 20, 30)]
        self.assertEqual(nc.snake_order(keys, "y"), [
            (0, 10), (1, 10), (2, 10),
            (2, 20), (1, 20), (0, 20),
            (0, 30), (1, 30), (2, 30)])

    def test_snake_rows_share_x(self):
        keys = [(x, y) for x in (0, 1, 2) for y in (10, 20)]
        self.assertEqual(nc.snake_order(keys, "x"), [
            (0, 10), (0, 20),
            (1, 20), (1, 10),
            (2, 10), (2, 20)])

    def test_snake_with_negative_coordinates(self):
        keys = [(-4000, -3400), (-3000, -3400), (-4000, -2600), (-3000, -2600)]
        self.assertEqual(nc.snake_order(keys, "y"), [
            (-4000, -3400), (-3000, -3400), (-3000, -2600), (-4000, -2600)])

    def test_threshold_boundary_is_exact(self):
        # 40 steps x 0.05 must be exactly 2.0, not 2.0000000000000004.
        self.assertEqual(nc.um(40, 0.05), 2.0)
        self.assertEqual(nc.um(-40, 0.05), -2.0)
        # 3 x 0.1 is 0.30000000000000004 in floating point; um() must give 0.3.
        self.assertEqual(nc.um(3, 0.1), 0.3)

    def test_pair_exactly_at_threshold_is_not_over(self):
        # Two 2-plane tiles, sharpest z 0 and 3 steps; 3 x 0.1 um = 0.3 um = the threshold.
        rows = lambda x, zs: [{"tile_x": x, "tile_y": 0, "z_steps": z} for z in zs]
        tiles = {(0, 0): rows(0, [-10, 0]), (1, 0): rows(1, [3, 13])}
        scores = {(0, 0): [1, 2], (1, 0): [2, 1]}
        records, counts = nc.analyse(tiles, scores, 0.1, "y", 0.3)
        self.assertEqual(records[1]["dz_um"], 0.3)
        self.assertEqual(counts["pairs_over_threshold"], 0)


class EndToEndTest(TempDirTest):
    def run_check(self, **kw):
        return nc.run(self.frames, self.out, **kw)

    def test_known_sharpest_planes_and_differences(self):
        write_frames(self.frames, GRID)
        records, counts = self.run_check(commit="c" * 40)
        self.assertEqual([(r["tile_x"], r["tile_y"]) for r in records],
                         [(x, y) for x, y, _, _ in GRID])
        self.assertEqual([r["sharpest_plane"] for r in records], [b for *_, b in GRID])
        self.assertEqual([r["sharpest_z_steps"] for r in records],
                         [z0 + b * SPACING for _, _, z0, b in GRID])
        self.assertEqual([r["dz_um"] for r in records], EXPECTED_DZ_UM)
        self.assertEqual([r["edge"] for r in records],
                         ["", "lowest", "highest", "", "", ""])
        self.assertEqual([r["over_threshold"] for r in records], [None, 0, 1, 0, 1, 0])
        self.assertEqual(counts["tiles"], 6)
        self.assertEqual(counts["pairs"], 5)
        self.assertEqual(counts["sharpest_at_lowest_z"], 1)
        self.assertEqual(counts["sharpest_at_highest_z"], 1)
        self.assertEqual(counts["sharpest_at_lowest_or_highest_z"], 2)
        self.assertEqual(counts["tiles_with_tied_maximum"], 0)
        self.assertEqual(counts["pairs_over_threshold"], 2)
        self.assertEqual(counts["abs_dz_um_median"], 2.0)
        self.assertEqual(counts["abs_dz_um_max"], 32.0)

    def test_other_stacks_are_ignored(self):
        write_frames(self.frames, GRID[:2], extra_rows=[
            f"zea/8 0 0 0 6895 344.7500 {W} {H} zea/8/6895.raw"])
        records, _ = self.run_check(commit="c" * 40)
        self.assertEqual(len(records), 2)

    def test_threshold_option(self):
        write_frames(self.frames, GRID)
        _, counts = self.run_check(commit="c" * 40, threshold_um=0.75)
        # 2.0, 9.0, 32.0, 1.0
        self.assertEqual(counts["pairs_over_threshold"], 4)

    def test_um_per_step_override(self):
        write_frames(self.frames, GRID)
        records, _ = self.run_check(commit="c" * 40, um_per_step=0.1)
        self.assertEqual(records[1]["dz_um"], -4.0)
        self.assertIn("# um_per_step: 0.1", read(os.path.join(self.out, "neighbour_check.csv")))
        self.assertIn("um_per_step_source: --um-per-step",
                      read(os.path.join(self.out, "neighbour_check.md")))

    def test_files_start_with_header(self):
        write_frames(self.frames, GRID)
        self.run_check(commit="c" * 40)
        for name, first in (("neighbour_check.csv", nc.FIRST_LINE_CSV),
                            ("neighbour_check.md", nc.FIRST_LINE_MD)):
            with self.subTest(name=name):
                text = read(os.path.join(self.out, name))
                self.assertTrue(text.startswith(first + "\n"))
                self.assertIn("git_commit: " + "c" * 40, text)
                self.assertIn("options: --row-axis y --threshold-um 2.0\n", text)
                self.assertNotIn(self.frames, text)
                self.assertNotIn(self.out, text)
                self.assertIn("um_per_step: 0.05", text)
                self.assertIn("um_per_step_source: index.txt header", text)
                self.assertIn("frames_index_git_commit: " + "a" * 40, text)
                self.assertIn("host check", text)
        self.assertFalse([n for n in os.listdir(self.out) if n.endswith(".tmp")])

    def test_csv_rows(self):
        write_frames(self.frames, GRID)
        self.run_check(commit="c" * 40)
        lines = read(os.path.join(self.out, "neighbour_check.csv")).splitlines()
        body = [l for l in lines if not l.startswith("#")]
        cols = body[0].split(",")
        self.assertEqual(cols[:11], ["order", "tile_x", "tile_y", "sharpest_plane",
                                     "tied_planes", "sharpest_z_steps", "sharpest_z_um",
                                     "edge", "dz_steps", "dz_um", "over_threshold"])
        self.assertEqual(cols[11:], [f"brenner_plane{i}" for i in range(PLANES)])
        rows = [dict(zip(cols, l.split(","))) for l in body[1:]]
        self.assertEqual(len(rows), 6)
        self.assertEqual(rows[0]["dz_um"], "")
        self.assertEqual(rows[1]["dz_um"], "-2.0000")
        self.assertEqual(rows[1]["dz_steps"], "-40")
        self.assertEqual(rows[2]["edge"], "highest")
        self.assertEqual(rows[2]["sharpest_z_um"], "-41.0000")
        # The stored scores are the Brenner scores of the frames on disk.
        frame = np.fromfile(os.path.join(self.frames, "tile_example/0_0/-960.raw"),
                            dtype=np.uint8).reshape(H, W)
        self.assertEqual(int(rows[0]["brenner_plane4"]), nc.brenner(frame))

    def test_md_has_counts_and_no_verdict(self):
        write_frames(self.frames, GRID)
        self.run_check(commit="c" * 40)
        md = read(os.path.join(self.out, "neighbour_check.md"))
        self.assertIn("| Consecutive pairs more than 2.0 µm apart | 2 |", md)
        self.assertIn("| Tiles whose sharpest plane is their lowest-z plane | 1 |", md)
        self.assertIn("| Tiles whose sharpest plane is their highest-z plane | 1 |", md)
        self.assertIn("(µm) | 32.0000 |", md)
        for word in ("pass", "fail", "holds"):
            self.assertNotIn(word, md.lower())

    def test_real_git_commit_in_header(self):
        write_frames(self.frames, GRID[:2])
        self.run_check()
        csv = read(os.path.join(self.out, "neighbour_check.csv"))
        self.assertRegex(csv, re.compile(r"^# git_commit: [0-9a-f]{40}(-dirty)?$", re.M))

    def test_main_writes_both_files(self):
        write_frames(self.frames, GRID)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = nc.main(["--frames", self.frames, "--out", self.out])
        self.assertEqual(rc, 0)
        self.assertIn("pairs over 2.0 um: 2", buf.getvalue())
        # The temporary folder is outside the repo, so only the file name is printed.
        self.assertIn("wrote neighbour_check.csv and neighbour_check.md", buf.getvalue())
        self.assertTrue(os.path.isfile(os.path.join(self.out, "neighbour_check.csv")))
        self.assertTrue(os.path.isfile(os.path.join(self.out, "neighbour_check.md")))


    def test_shown_path_is_repo_relative(self):
        inside = os.path.join(str(nc.cs_paths.REPO), "build", "neighbour", "neighbour_check.csv")
        self.assertEqual(nc.shown_path(inside), os.path.join("build", "neighbour",
                                                             "neighbour_check.csv"))
        self.assertEqual(nc.shown_path("/elsewhere/x/neighbour_check.csv"), "neighbour_check.csv")


class StopsTest(TempDirTest):
    def stopped(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = nc.main(["--frames", self.frames, "--out", self.out])
        self.assertEqual(rc, 1)
        self.assertIn("neighbour_check.py: STOPPED:", err.getvalue())
        self.assertFalse(os.path.exists(self.out))

    def test_missing_index(self):
        self.stopped()

    def test_no_um_per_step_header(self):
        write_frames(self.frames, GRID[:2])
        path = os.path.join(self.frames, "index.txt")
        text = read(path).replace("# um_per_step: 0.05\n", "")
        with open(path, "w") as f:
            f.write(text)
        self.stopped()

    def test_wrong_frame_size(self):
        write_frames(self.frames, GRID[:2])
        with open(os.path.join(self.frames, "tile_example/0_0/-1000.raw"), "wb") as f:
            f.write(b"\0" * (W * H - 1))
        self.stopped()

    def test_no_tile_rows(self):
        write_frames(self.frames, [])
        self.stopped()


if __name__ == "__main__":
    unittest.main()
