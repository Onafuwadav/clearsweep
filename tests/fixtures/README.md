# Test fixtures

Inputs for the host tests. None of these are results.

- `config/`: config files for `tests/test_config.c` and `tests/test_stamp.c`.
- `run-info.txt`: a made-up `run-info.txt` (the git commit is not a real commit).
- `results/`: one stamped CSV per format in `docs/results-format.md`, written by
  `tests/test_stamp.c` with `lib/stamp` from `config/good.conf` and `run-info.txt`. Their rows
  are placeholder numbers (1, 2, 3, ...) and empty fields, not measurements.
  `tools/test_check_results.py` checks them, then breaks copies of them to test that
  `tools/check_results.py` rejects each problem. `make check-results RESULTS=tests/fixtures/results`
  checks them directly.
- `results-older/scand-tile.csv`: the `scand-tile` fixture as committed before task 24 added
  the `centre_offset_um` column (moved here unchanged). `tools/check_results.py` must still
  accept it (`OLDER_COLUMNS`); `make check-results RESULTS=tests/fixtures/results-older` checks
  it, and `tools/test_check_results.py` (`OlderColumns`) too.
- `tiles/index.txt`: a made-up frames index (8 tiles) for the tile numbering. Expected tile
  numbers, from 0: blood tiles by y then x: (-4000, 800) 0, (500, 800) 1, (1000, 800) 2,
  (-4000, 1000) 3, (500, 1000) 4, (1000, 1000) 5; zea/8 6; USAF/11 7. `tests/test_tiles.c`
  checks `lib/tiles`, `tools/test_tile_numbering.py` checks `tools/analyse.py`, and
  `tests/qnx/test_staged.c` uses it as `staged`'s tile list.
