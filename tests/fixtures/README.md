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
