"""Unit tests for tools/convert.py on small synthetic zips built inside each test.

No real data is read. Run with: python3 -m unittest discover -s tools -p "test_*.py"
"""
import contextlib
import io
import json
import os
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from unittest import mock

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


def tile(x, y, z0, zs=None, stacks=None):
    """One tile entry: 9 images 10 steps apart from z0, and a data.json whose successful
    stack lists two more heights below them (as in the real data)."""
    zs = zs if zs is not None else [z0 + 10 * i for i in range(9)]
    heights = [z0 - 20, z0 - 10] + [z0 + 10 * i for i in range(9)]
    stacks = stacks if stacks is not None else [good_stack(heights)]
    return (x, y), (zs, tile_json(x, y, stacks))


def default_tiles():
    return dict([
        tile(-1000, 600, -1564),
        tile(2000, -200, -950, stacks=[
            {"heights": "", "sharpness": "", "result": "Too close to peak"},
            good_stack([-950 + 10 * i for i in range(9)])]),
    ])


class Fixture:
    """Builds tile_example.zip, zea.zip and USAF.zip in <tmp>/<name>; --out is <tmp>/frames.

    tiles: {(x, y): (list of z with an image, data.json bytes)}
    sd_bad: {z: (w, h)} gives that zea/USAF _SD plane a wrong size.
    """

    def __init__(self, tmp, tiles, zea_z=(100, 120, 140), usaf_z=(50, 100), sd_bad=None,
                 tile_size=(2 * W, 2 * H), extra_tile_member=None, name="raw"):
        self.raw = os.path.join(tmp, name)
        self.out = os.path.join(tmp, "frames")
        os.makedirs(self.raw)
        sd_bad = sd_bad or {}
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
                    size = sd_bad.get(z, (W, H))
                    zf.writestr(f"{folder}/{z}_SD.jpeg", jpeg_bytes(*size, (10, 20, 30)))
                    zf.writestr(f"{folder}/{z}_HD.jpeg", jpeg_bytes(64, 48, (0, 0, 0)))
                zf.writestr(f"{folder}/graph.png", b"not used")


def quiet(*_):
    pass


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


class ConvertTestBase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp)

    def run_convert(self, fx, um=0.05):
        return convert.convert(fx.raw, fx.out, um, log=quiet)

    def assert_stops(self, fx, pattern):
        """The run must raise ConvertError matching pattern and leave no --out and no temp folder."""
        with self.assertRaisesRegex(convert.ConvertError, pattern):
            self.run_convert(fx)
        self.assertFalse(os.path.exists(fx.out), "nothing may be written when a check fails")
        self.assert_no_temp_folders()

    def assert_no_temp_folders(self):
        left = [n for n in os.listdir(self.tmp) if n.startswith(".")]
        self.assertEqual(left, [], "temporary folders left behind")

    def snapshot(self, folder):
        return {p: read(os.path.join(folder, p), "rb") for p in convert.files_under(folder)}


class ConvertTest(ConvertTestBase):
    def test_frames_and_index(self):
        fx = Fixture(self.tmp, default_tiles())
        header, rows = self.run_convert(fx)
        self.assertEqual(header["counts"], {"tile_example": 18, "zea/8": 3, "USAF/11": 2})
        self.assertEqual(len(rows), 23)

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
        self.assertEqual([(r["plane"], r["z_steps"]) for r in t],
                         [(i, -1564 + 10 * i) for i in range(9)])
        self.assertEqual({r["tile_y"] for r in t}, {600})
        self.assertEqual(t[0]["z_um"], -78.2)
        zea = [r for r in rows if r["stack"] == "zea/8"]
        self.assertEqual([r["z_steps"] for r in zea], [100, 120, 140])
        self.assertEqual(zea[0]["file"], "zea/8/100.raw")
        self.assert_no_temp_folders()

    def test_index_txt_matches_json(self):
        fx = Fixture(self.tmp, default_tiles())
        header, rows = self.run_convert(fx, um=0.1)
        lines = read(os.path.join(fx.out, "index.txt")).splitlines()
        head = [l for l in lines if l.startswith("#")]
        body = [l.split() for l in lines if not l.startswith("#")]
        self.assertEqual(lines[0], convert.INDEX_FIRST_LINE)
        self.assertIn("# um_per_step: 0.1", head)
        self.assertRegex(lines[1], r"^# git_commit: [0-9a-f]{40}(-dirty)?$")
        self.assertTrue(any("--um-per-step 0.1" in l for l in head))
        # The header names no paths and no method or source lines, so it is the same on any
        # machine.
        self.assertFalse([l for l in head if l.startswith(("# method ", "# source "))])
        self.assertFalse([l for l in head if "/" + "home" in l or fx.raw in l or fx.out in l])
        self.assertIn("# columns: stack tile_x tile_y plane z_steps z_um width height file", head)
        self.assertEqual(len(body), len(rows))
        self.assertEqual(body[0], ["tile_example", "-1000", "600", "0", "-1564", "-156.4000",
                                   "832", "624", "tile_example/-1000_600/-1564.raw"])
        js = json.loads(read(os.path.join(fx.out, "index.json")))
        self.assertEqual(js["planes"], rows)
        self.assertEqual(js["header"]["um_per_step"], 0.1)
        self.assertNotIn("stacks", js["header"])
        self.assertEqual(js["header"]["options"], "--um-per-step 0.1")

    def test_only_frames_and_index_written(self):
        fx = Fixture(self.tmp, default_tiles())
        before = sorted(os.listdir(fx.raw))
        self.run_convert(fx)
        self.assertEqual(sorted(os.listdir(fx.raw)), before)
        found = convert.files_under(fx.out)
        self.assertTrue(all(f.endswith(".raw") or f in ("index.txt", "index.json") for f in found), found)
        self.assertEqual(len(found), 23 + 2)
        self.assertEqual(sorted(os.listdir(self.tmp)), ["frames", "raw"])

    def test_file_z_not_in_data_json_stops(self):
        tiles = default_tiles()
        zs = [10 * i for i in range(9)]
        tiles.update([tile(0, 0, 0, stacks=[good_stack(zs[:-1])])])
        self.assert_stops(Fixture(self.tmp, tiles), r"tile 0_0: file name z \[80\] not in data.json")

    def test_location_mismatch_stops(self):
        tiles = default_tiles()
        (_, (zs, _)) = tile(0, 0, 0)
        tiles[(0, 0)] = (zs, tile_json(5, 0, [good_stack(zs)]))
        self.assert_stops(Fixture(self.tmp, tiles), "location")

    def test_no_success_stack_stops(self):
        tiles = default_tiles()
        tiles.update([tile(0, 0, 0, stacks=[{"heights": [0], "result": "too far"}])])
        self.assert_stops(Fixture(self.tmp, tiles), "found 0")

    def test_missing_data_json_stops(self):
        fx = Fixture(self.tmp, default_tiles(), extra_tile_member="tile_example/7_7/10.jpeg")
        self.assert_stops(fx, "7_7 has no data.json")

    def test_out_inside_raw_refused(self):
        fx = Fixture(self.tmp, default_tiles())
        with self.assertRaisesRegex(convert.ConvertError, "inside --raw"):
            convert.convert(fx.raw, os.path.join(fx.raw, "frames"), 0.05, log=quiet)

    def test_main_returns_1_and_reports(self):
        fx = Fixture(self.tmp, default_tiles(), sd_bad={100: (800, 600)})
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            code = convert.main(["--raw", fx.raw, "--out", fx.out])
        self.assertEqual(code, 1)
        self.assertIn("STOPPED", err.getvalue())


class FixRound1Test(ConvertTestBase):
    # ---- finding 1: temporary folder, full check, then replace --out

    def test_wrong_sd_size_stops_before_any_decode_or_write(self):
        fx = Fixture(self.tmp, default_tiles(), sd_bad={50: (800, 600)})
        # The size must come from the JPEG header during the scan, before any image is decoded.
        with mock.patch.object(convert, "to_grey", side_effect=AssertionError("decoded")):
            self.assert_stops(fx, r"11/50_SD.jpeg is 800x600, expected 832x624")

    def test_rerun_removes_old_frames(self):
        fx1 = Fixture(self.tmp, default_tiles(), name="raw1")
        self.run_convert(fx1)
        self.assertTrue(os.path.isdir(os.path.join(fx1.out, "tile_example", "2000_-200")))
        fx2 = Fixture(self.tmp, dict([tile(3000, 3000, -700)]), zea_z=(100,), name="raw2")
        header, rows = self.run_convert(fx2)
        on_disk = convert.files_under(fx2.out)
        self.assertEqual(on_disk, {r["file"] for r in rows} | {"index.txt", "index.json"})
        self.assertFalse(os.path.exists(os.path.join(fx2.out, "tile_example", "2000_-200")))
        self.assertFalse(os.path.exists(os.path.join(fx2.out, "zea", "8", "120.raw")))
        self.assert_no_temp_folders()

    def test_failure_while_writing_keeps_previous_output(self):
        fx = Fixture(self.tmp, default_tiles())
        self.run_convert(fx)
        before = self.snapshot(fx.out)
        calls = {"n": 0}
        real = convert.write_frame

        def fail_on_fifth(path, grey):
            calls["n"] += 1
            if calls["n"] == 5:
                raise OSError("disk full (simulated)")
            real(path, grey)

        with mock.patch.object(convert, "write_frame", side_effect=fail_on_fifth):
            with self.assertRaisesRegex(OSError, "simulated"):
                self.run_convert(fx)
        self.assertEqual(self.snapshot(fx.out), before)
        self.assert_no_temp_folders()

    def test_failed_output_check_keeps_previous_output(self):
        fx = Fixture(self.tmp, default_tiles())
        self.run_convert(fx)
        before = self.snapshot(fx.out)
        with mock.patch.object(convert, "verify_output",
                               side_effect=convert.ConvertError("check failed (simulated)")):
            with self.assertRaisesRegex(convert.ConvertError, "simulated"):
                self.run_convert(fx)
        self.assertEqual(self.snapshot(fx.out), before)
        self.assert_no_temp_folders()

    def test_verify_output_finds_problems(self):
        fx = Fixture(self.tmp, default_tiles())
        header, rows = self.run_convert(fx)
        convert.verify_output(fx.out, header, rows)   # a good folder passes

        stray = os.path.join(fx.out, "tile_example", "9_9", "0.raw")
        os.makedirs(os.path.dirname(stray))
        with open(stray, "wb") as f:
            f.write(bytes(W * H))
        with self.assertRaisesRegex(convert.ConvertError, "unexpected files"):
            convert.verify_output(fx.out, header, rows)
        shutil.rmtree(os.path.dirname(stray))

        frame = os.path.join(fx.out, rows[3]["file"])
        with open(frame, "r+b") as f:
            f.truncate(W * H - 1)
        with self.assertRaisesRegex(convert.ConvertError, f"is {W * H - 1} bytes"):
            convert.verify_output(fx.out, header, rows)
        os.remove(frame)
        with self.assertRaisesRegex(convert.ConvertError, "missing files"):
            convert.verify_output(fx.out, header, rows)

    def test_index_that_does_not_read_back_is_found(self):
        fx = Fixture(self.tmp, default_tiles())
        header, rows = self.run_convert(fx)
        with open(os.path.join(fx.out, "index.txt"), "a") as f:
            f.write("tile_example 0 0 0 0 0.0000 832 624 extra.raw\n")
        with self.assertRaisesRegex(convert.ConvertError, "index.txt does not read back"):
            convert.verify_output(fx.out, header, rows)

    def test_refuses_to_replace_a_folder_it_did_not_write(self):
        fx = Fixture(self.tmp, default_tiles())
        os.makedirs(fx.out)
        with open(os.path.join(fx.out, "notes.txt"), "w") as f:
            f.write("keep me")
        with self.assertRaisesRegex(convert.ConvertError, "refusing to replace"):
            self.run_convert(fx)
        self.assertEqual(read(os.path.join(fx.out, "notes.txt")), "keep me")
        self.assert_no_temp_folders()

    def test_existing_empty_out_is_used(self):
        fx = Fixture(self.tmp, default_tiles())
        os.makedirs(fx.out)
        header, rows = self.run_convert(fx)
        self.assertEqual(len(convert.files_under(fx.out)), len(rows) + 2)

    # ---- finding 2: git must report the commit

    def test_git_failure_stops(self):
        cases = {
            "git error": subprocess.CalledProcessError(128, ["git", "rev-parse", "HEAD"]),
            "git missing": FileNotFoundError(2, "No such file or directory", "git"),
        }
        for label, exc in cases.items():
            with self.subTest(label):
                fx = Fixture(tempfile.mkdtemp(dir=self.tmp), default_tiles())
                with mock.patch.object(convert.subprocess, "run", side_effect=exc):
                    with self.assertRaisesRegex(convert.ConvertError, "git cannot report the commit"):
                        self.run_convert(fx)
                self.assertFalse(os.path.exists(fx.out))

    def test_git_printing_no_commit_id_stops(self):
        fx = Fixture(self.tmp, default_tiles())
        done = subprocess.CompletedProcess(["git"], 0, stdout="\n", stderr="")
        with mock.patch.object(convert.subprocess, "run", return_value=done):
            self.assert_stops(fx, "not a commit id")

    def test_git_commit_is_never_unknown(self):
        self.assertRegex(convert.git_commit(), r"^[0-9a-f]{40}(-dirty)?$")

    # ---- finding 3: malformed data.json is a ConvertError, not a traceback

    MALFORMED = {
        "not json": (b"{not json", "not valid JSON"),
        "not utf-8": (b"\xff\xfe\x00", "not valid JSON"),
        "top level list": (b"[]", "top level is not an object"),
        "no overall": (json.dumps({"stack_0": good_stack([0])}).encode(), "no 'overall' object"),
        "overall not object": (json.dumps({"overall": 5, "stack_0": good_stack([0])}).encode(),
                               "no 'overall' object"),
        "no location": (json.dumps({"overall": {}, "stack_0": good_stack([0])}).encode(),
                        "overall.location"),
        "location strings": (json.dumps({"overall": {"location": ["0", "0"]},
                                         "stack_0": good_stack([0])}).encode(), "overall.location"),
        "no stacks": (json.dumps({"overall": {"location": [0, 0]}}).encode(), "no stack_N"),
        "stack not object": (json.dumps({"overall": {"location": [0, 0]}, "stack_0": []}).encode(),
                             "stack_0 is not an object"),
        "no result": (json.dumps({"overall": {"location": [0, 0]}, "stack_0": {"heights": [0]}}).encode(),
                      r"stack_0.result is missing"),
        "heights string": (json.dumps({"overall": {"location": [0, 0]},
                                       "stack_0": {"result": "success", "heights": ""}}).encode(),
                           "heights is not a list of integers"),
        "heights missing": (json.dumps({"overall": {"location": [0, 0]},
                                        "stack_0": {"result": "success"}}).encode(),
                            "heights is not a list of integers"),
        "heights floats": (json.dumps({"overall": {"location": [0, 0]},
                                       "stack_0": {"result": "success", "heights": [0.5]}}).encode(),
                           "heights is not a list of integers"),
    }

    def test_malformed_data_json_stops(self):
        for label, (js, pattern) in self.MALFORMED.items():
            with self.subTest(label):
                tmp = tempfile.mkdtemp(dir=self.tmp)
                tiles = default_tiles()
                (_, (zs, _)) = tile(0, 0, 0)
                tiles[(0, 0)] = (zs, js)
                fx = Fixture(tmp, tiles)
                with self.assertRaisesRegex(convert.ConvertError, "tile 0_0: .*" + pattern):
                    self.run_convert(fx)
                self.assertFalse(os.path.exists(fx.out))

    def test_malformed_data_json_through_main_prints_stopped(self):
        tiles = default_tiles()
        (_, (zs, _)) = tile(0, 0, 0)
        tiles[(0, 0)] = (zs, b"{not json")
        fx = Fixture(self.tmp, tiles)
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            code = convert.main(["--raw", fx.raw, "--out", fx.out])
        self.assertEqual(code, 1)
        self.assertIn("convert.py: STOPPED: tile_example.zip: tile 0_0: data.json is not valid JSON",
                      err.getvalue())
        self.assertNotIn("Traceback", err.getvalue())

    # ---- finding 4: exactly 9 planes per tile, constant spacing per stack

    def test_tile_plane_count_stops(self):
        for n in (8, 10):
            with self.subTest(planes=n):
                tmp = tempfile.mkdtemp(dir=self.tmp)
                zs = [10 * i for i in range(n)]
                tiles = default_tiles()
                tiles.update([tile(0, 0, 0, zs=zs, stacks=[good_stack(zs)])])
                fx = Fixture(tmp, tiles)
                with self.assertRaisesRegex(convert.ConvertError, f"tile 0_0: has {n} images, expected 9"):
                    self.run_convert(fx)
                self.assertFalse(os.path.exists(fx.out))

    def test_tile_spacing_stops(self):
        zs = [0, 10, 20, 30, 40, 50, 60, 70, 90]
        tiles = default_tiles()
        tiles.update([tile(0, 0, 0, zs=zs, stacks=[good_stack(list(range(0, 100, 10)))])])
        self.assert_stops(Fixture(self.tmp, tiles), r"tile 0_0: planes must be 10 steps apart, found gaps \[10, 20\]")

    def test_zea_spacing_stops(self):
        fx = Fixture(self.tmp, default_tiles(), zea_z=(100, 120, 150))
        self.assert_stops(fx, r"zea.zip 8/: planes must be 20 steps apart, found gaps \[20, 30\]")

    def test_usaf_spacing_stops(self):
        fx = Fixture(self.tmp, default_tiles(), usaf_z=(50, 75))
        self.assert_stops(fx, r"USAF.zip 11/: planes must be 50 steps apart, found gaps \[25\]")


if __name__ == "__main__":
    unittest.main()
