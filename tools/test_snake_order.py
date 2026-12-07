"""scand's snake order (lib/scan, task 13) must equal tools/neighbour_check.py's.

Both are checked against the same made-up index, tests/fixtures/tiles/index.txt, with the same
expected list: tests/test_scan.c checks lib/scan's scan_snake_order(); this test checks
neighbour_check.snake_order() (rows share one y). Tile numbers come from tools/analyse.py's
numbering, which tools/test_tile_numbering.py ties to lib/tiles'.
"""
import os
import sys
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyse  # noqa: E402
import neighbour_check  # noqa: E402

REPO = Path(__file__).resolve().parent.parent
FIXTURE_DIR = REPO / "tests" / "fixtures" / "tiles"

# The same list as tests/test_scan.c: row y = 800 forwards, row y = 1000 backwards.
EXPECTED = [0, 1, 2, 5, 4, 3]


class SnakeOrder(unittest.TestCase):
    def test_neighbour_check_order_matches_scand(self):
        refs = analyse.References(FIXTURE_DIR, FIXTURE_DIR / "no-reference-file.csv")
        number = {(x, y): i for i, (stack, x, y) in enumerate(refs.order)
                  if stack == "tile_example"}
        order = neighbour_check.snake_order(number.keys(), row_axis="y")
        self.assertEqual([number[k] for k in order], EXPECTED)


if __name__ == "__main__":
    unittest.main()
