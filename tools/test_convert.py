"""Unit tests for tools/convert.py on small synthetic zips built inside each test.

No real data is read. Run with: python3 -m unittest discover -s tools -p "test_*.py"
"""
import contextlib
import io
import json
import os
import shutil
import tempfile
import unittest
import zipfile

import numpy as np
from PIL import Image

import convert

W, H = convert.WIDTH, convert.HEIGHT


def jpeg_bytes(w, h, rgb):
    """A flat-colour JPEG of size w x h, in memory."""
    buf = io.BytesIO()
    Image.new("RGB", (w, h), rgb).save(buf, "JPEG", quality=95)
    return buf.getvalue()


def read(path, mode="r"):
    with open(path, mode) as f:
        return f.read()


def tile_json(x, y, stacks):
    d = {"overall": {"failed stacks": len(stacks) - 1, "image_index": -4,
                     "location": [x, y], "time taken": 50}}
    for i, s in enumerate(stacks):
        d[f"stack_{i}"] = s
    return json.dumps(d).encode()


def good_stack(heights):
    return {"a_heights": [], "a_sizes": [], "c_heights": [], "c_sizes": [],
            "heights": heights, "lag": 0, "result": "success",
            "sharpness": [1] * len(heights)}


class Fixture:
    """Builds tile_example.zip, zea.zip and USAF.zip in a temp folder.

    tiles: {(x, y): (list of z with an image, data.json bytes)}
    """

    def __init__(self, tmp, tiles, zea_z=(100, 120), usaf_z=(50, 100), sd_size=(W, H),
                 tile_size=(2 * W, 2 * H), extra_tile_member=None):
        self.raw = os.path.join(tmp, "raw")
        self.out = os.path.join(tmp, "frames")
        os.makedirs(self.raw)
        full = jpeg_bytes(*tile_size, (200, 100, 50))
        with zipfile.ZipFile(os.path.join(self.raw, "tile_example.zip"), "w") as zf:
            zf.writestr("tile_example/", b"")
            for (x, y), (zs, js) in tiles.items():
                zf.writestr(f"tile_example/{x}_{y}/", b"")
                for z in zs:
                    zf.writestr(f"tile_example/{x}_{y}/{z}.jpeg", full)
                zf.writestr(f"tile_example/{x}_{y}/data.json", js)
            if extra_tile_member:
                zf.writestr(extra_tile_member, b"x")
        for archive, folder, zs in (("zea.zip", "8", zea_z), ("USAF.zip", "11", usaf_z)):
            with zipfile.ZipFile(os.path.join(self.raw, archive), "w") as zf:
                zf.writestr(f"{folder}/", b"")
                for z in zs:
                    zf.writestr(f"{folder}/{z}_SD.jpeg", jpeg_bytes(*sd_size, (10, 20, 30)))
                    zf.writestr(f"{folder}/{z}_HD.jpeg", jpeg_bytes(64, 48, (0, 0, 0)))
                zf.writestr(f"{folder}/graph.png", b"not used")


def default_tiles():
    return {
        (-1000, 600): ([-1504, -1494, -1484], tile_json(-1000, 600, [good_stack([-1524, -1514, -1504, -1494, -1484])])),
        (2000, -200): ([-950, -940, -930], tile_json(2000, -200, [
            {"heights": "", "sharpness": "", "result": "Too close to peak"},
            good_stack([-950, -940, -930])])),
    }


class BoxDownscaleTest(unittest.TestCase):
    def test_exact_2x_blocks(self):
        src = np.zeros((4, 4), np.uint8)
        src[0:2, 0:2] = [[0, 1], [2, 3]]       # mean 1.5 -> 2 (half up)
        src[0:2, 2:4] = 10                     # mean 10
        src[2:4, 0:2] = [[0, 0], [0, 1]]       # mean 0.25 -> 0
        src[2:4, 2:4] = [[255, 255], [255, 254]]  # mean 254.75 -> 255
        out = convert.box_downscale(src, 2, 2)
        self.assertEqual(out.tolist(), [[2, 10], [0, 255]])
        self.assertEqual(out.dtype, np.uint8)

    def test_uneven_blocks_cover_every_pixel_once(self):
        # 7 -> 3 columns: edges 0, 2, 4, 7, so blocks of 2, 2 and 3 columns.
        src = np.array([[1, 3, 5, 7, 9, 11, 13]], np.uint8)
        out = convert.box_downscale(src, 3, 1)
        self.assertEqual(out.tolist(), [[2, 6, 11]])

    def test_real_sizes(self):
        src = np.full((2464, 3280), 77, np.uint8)
        out = convert.box_downscale(src)
        self.assertEqual(out.shape, (H, W))
        self.assertTrue((out == 77).all())

    def test_too_small_is_refused(self):
        with self.assertRaises(convert.ConvertError):
            convert.box_downscale(np.zeros((10, 10), np.uint8))


class ConvertTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp)

    def run_convert(self, fx, um=0.05):
        return convert.convert(fx.raw, fx.out, um, log=lambda *a: None)

    def test_frames_and_index(self):
        fx = Fixture(self.tmp, default_tiles())
        header, rows = self.run_convert(fx)
        self.assertEqual(header["counts"], {"tile_example": 6, "zea/8": 2, "USAF/11": 2})
        self.assertEqual(len(rows), 10)

        # Every frame is exactly 832 x 624 bytes and the flat colour survives.
        grey_tile = round(200 * 0.299 + 100 * 0.587 + 50 * 0.114)
        grey_sd = round(10 * 0.299 + 20 * 0.587 + 30 * 0.114)
        for r in rows:
            data = read(os.path.join(fx.out, r["file"]), "rb")
            self.assertEqual(len(data), W * H, r["file"])
            want = grey_tile if r["stack"] == "tile_example" else grey_sd
            self.assertLessEqual(abs(int(np.frombuffer(data, np.uint8).mean().round()) - want), 2)

        # z is absolute, never renumbered; x, y from the folder; planes ordered by z.
        t = [r for r in rows if r["tile_x"] == -1000]
        self.assertEqual([(r["plane"], r["z_steps"]) for r in t], [(0, -1504), (1, -1494), (2, -1484)])
        self.assertEqual({r["tile_y"] for r in t}, {600})
        self.assertEqual(t[0]["z_um"], -75.2)
        zea = [r for r in rows if r["stack"] == "zea/8"]
        self.assertEqual([r["z_steps"] for r in zea], [100, 120])
        self.assertEqual(zea[0]["file"], "zea/8/100.raw")

    def test_index_txt_matches_json(self):
        fx = Fixture(self.tmp, default_tiles())
        header, rows = self.run_convert(fx, um=0.1)
        lines = read(os.path.join(fx.out, "index.txt")).splitlines()
        head = [l for l in lines if l.startswith("#")]
        body = [l.split() for l in lines if not l.startswith("#")]
        self.assertIn("# um_per_step: 0.1", head)
        self.assertTrue(any(l.startswith("# git_commit: ") for l in head))
        self.assertTrue(any("--um-per-step 0.1" in l for l in head))
        for s in ("tile_example", "zea/8", "USAF/11"):
            self.assertTrue(any(l.startswith(f"# method {s}: ") for l in head), s)
        self.assertIn("# columns: stack tile_x tile_y plane z_steps z_um width height file", head)
        self.assertEqual(len(body), len(rows))
        self.assertEqual(body[0], ["tile_example", "-1000", "600", "0", "-1504", "-150.4000",
                                   "832", "624", "tile_example/-1000_600/-1504.raw"])
        js = json.loads(read(os.path.join(fx.out, "index.json")))
        self.assertEqual(js["planes"], rows)
        self.assertEqual(js["header"]["um_per_step"], 0.1)
        self.assertIn("box filter", js["header"]["stacks"]["tile_example"]["method"])
        self.assertIn("_SD", js["header"]["stacks"]["zea/8"]["method"])

    def test_only_frames_and_index_written(self):
        fx = Fixture(self.tmp, default_tiles())
        before = sorted(os.listdir(fx.raw))
        self.run_convert(fx)
        self.assertEqual(sorted(os.listdir(fx.raw)), before)
        found = []
        for root, _, files in os.walk(fx.out):
            found += [os.path.relpath(os.path.join(root, f), fx.out) for f in files]
        self.assertTrue(all(f.endswith(".raw") or f in ("index.txt", "index.json") for f in found), found)
        self.assertEqual(len(found), 10 + 2)

    def test_file_z_not_in_data_json_stops(self):
        tiles = default_tiles()
        tiles[(0, 0)] = ([10, 20], tile_json(0, 0, [good_stack([10, 30])]))
        fx = Fixture(self.tmp, tiles)
        with self.assertRaisesRegex(convert.ConvertError, r"tile 0_0: file name z \[20\]"):
            self.run_convert(fx)
        self.assertFalse(os.path.exists(fx.out), "nothing may be written when the check fails")

    def test_location_mismatch_stops(self):
        tiles = default_tiles()
        tiles[(0, 0)] = ([10], tile_json(5, 0, [good_stack([10])]))
        fx = Fixture(self.tmp, tiles)
        with self.assertRaisesRegex(convert.ConvertError, "location"):
            self.run_convert(fx)

    def test_no_success_stack_stops(self):
        tiles = default_tiles()
        tiles[(0, 0)] = ([10], tile_json(0, 0, [{"heights": [10], "result": "too far"}]))
        fx = Fixture(self.tmp, tiles)
        with self.assertRaisesRegex(convert.ConvertError, "found 0"):
            self.run_convert(fx)

    def test_missing_data_json_stops(self):
        fx = Fixture(self.tmp, default_tiles(), extra_tile_member="tile_example/7_7/10.jpeg")
        with self.assertRaisesRegex(convert.ConvertError, "7_7 has no data.json"):
            self.run_convert(fx)

    def test_wrong_sd_size_stops(self):
        fx = Fixture(self.tmp, default_tiles(), sd_size=(800, 600))
        with self.assertRaisesRegex(convert.ConvertError, "800x600, expected 832x624"):
            self.run_convert(fx)

    def test_out_inside_raw_refused(self):
        fx = Fixture(self.tmp, default_tiles())
        with self.assertRaisesRegex(convert.ConvertError, "inside --raw"):
            convert.convert(fx.raw, os.path.join(fx.raw, "frames"), 0.05, log=lambda *a: None)

    def test_main_returns_1_and_reports(self):
        fx = Fixture(self.tmp, default_tiles(), sd_size=(800, 600))
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            code = convert.main(["--raw", fx.raw, "--out", fx.out])
        self.assertEqual(code, 1)
        self.assertIn("STOPPED", err.getvalue())


if __name__ == "__main__":
    unittest.main()
