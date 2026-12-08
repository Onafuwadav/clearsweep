#!/usr/bin/env python3
# Every Python reader of index.txt reads the header convert.py writes now and the older one
# (with method, source and path lines) the same way.
import os
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import analyse  # noqa: E402
import m6_offline  # noqa: E402
import neighbour_check  # noqa: E402

COMMIT = "a" * 40
NEW_HEAD = [
    "# ClearSweep frame index, written by tools/convert.py",
    f"# git_commit: {COMMIT}",
    "# options: --um-per-step 0.05",
    "# um_per_step: 0.05",
    "# frame_format: 832x624 bytes, 8-bit grey, row by row from the top, no header",
]
OLD_HEAD = [
    "# ClearSweep frame index, written by tools/convert.py",
    f"# git_commit: {COMMIT}",
    "# options: --raw /old/place/raw --out /old/place/frames --um-per-step 0.05",
    "# um_per_step: 0.05",
    "# frame_format: 832x624 bytes, 8-bit grey, row by row from the top, no header",
    "# method tile_example: full-resolution JPEG -> grey -> box filter to 832x624",
    "# source tile_example: tile_example.zip tile_example/<x>_<y>/<z>.jpeg",
    "# method zea/8: OpenFlexure's own <z>_SD.jpeg -> grey, no resize",
    "# source zea/8: zea.zip 8/<z>_SD.jpeg",
    "# method USAF/11: OpenFlexure's own <z>_SD.jpeg -> grey, no resize",
    "# source USAF/11: USAF.zip 11/<z>_SD.jpeg",
]
# Three planes for each of two blood tiles, zea/8 and USAF/11.
STACKS = [("tile_example", 0, 0, -100, 10), ("tile_example", 10, 0, -80, 10),
          ("zea/8", 0, 0, 100, 20), ("USAF/11", 0, 0, 1000, 50)]
ROWS = []
for _stack, _x, _y, _z0, _dz in STACKS:
    for _p in range(3):
        _z = _z0 + _p * _dz
        _dir = f"{_stack}/{_x}_{_y}" if _stack == "tile_example" else _stack
        ROWS.append(f"{_stack} {_x} {_y} {_p} {_z} {_z * 0.05:.4f} 832 624 {_dir}/{_z}.raw")
TAIL_HEAD = [f"# planes: {len(ROWS)}",
             "# columns: stack tile_x tile_y plane z_steps z_um width height file"]


class IndexHeaderTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dirs = {}
        for name, head in (("new", NEW_HEAD), ("old", OLD_HEAD)):
            d = os.path.join(self.tmp.name, name)
            os.makedirs(d)
            Path(d, "index.txt").write_text("\n".join(head + TAIL_HEAD + ROWS) + "\n")
            self.dirs[name] = d

    def tearDown(self):
        self.tmp.cleanup()

    def both(self, read):
        return read(self.dirs["new"]), read(self.dirs["old"])

    def test_neighbour_check(self):
        new, old = self.both(neighbour_check.read_index)
        self.assertEqual(new, old)
        self.assertEqual(new[0], 0.05)
        self.assertEqual(len(new[1]), 6)
        self.assertEqual(self.both(neighbour_check.index_commit), (COMMIT, COMMIT))

    def test_m6_offline(self):
        new, old = self.both(m6_offline.read_index)
        self.assertEqual(new, old)
        self.assertEqual(len(new[1]), 4)

    def test_analyse(self):
        def planes(d):
            refs = analyse.References(d, os.path.join(d, "no-reference.csv"))
            return refs.order, refs.planes
        new, old = self.both(planes)
        self.assertEqual(new, old)
        self.assertEqual(len(new[0]), 4)


if __name__ == "__main__":
    unittest.main()
