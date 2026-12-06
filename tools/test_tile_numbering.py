"""The tile numbering in tools/analyse.py must equal lib/tiles' (and include/clearsweep.h's).

Both are checked against the same made-up index, tests/fixtures/tiles/index.txt, with the same
expected list (worked out by hand in tests/fixtures/README.md); tests/test_tiles.c checks
lib/tiles. If either side changes its numbering, one of the two tests fails.
"""
import os
import sys
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyse  # noqa: E402

REPO = Path(__file__).resolve().parent.parent
FIXTURE_DIR = REPO / "tests" / "fixtures" / "tiles"

EXPECTED = [
    ("tile_example", -4000, 800),
    ("tile_example", 500, 800),
    ("tile_example", 1000, 800),
    ("tile_example", -4000, 1000),
    ("tile_example", 500, 1000),
    ("tile_example", 1000, 1000),
    ("zea/8", 0, 0),
    ("USAF/11", 0, 0),
]


class TileNumbering(unittest.TestCase):
    def test_analyse_numbers_tiles_like_lib_tiles(self):
        refs = analyse.References(FIXTURE_DIR, FIXTURE_DIR / "no-reference-file.csv")
        self.assertEqual(refs.order, EXPECTED)
        # Tile numbers count from 0: tile 0 is the first in the list.
        self.assertEqual(sorted(refs.planes), list(range(len(EXPECTED))))


if __name__ == "__main__":
    unittest.main()
