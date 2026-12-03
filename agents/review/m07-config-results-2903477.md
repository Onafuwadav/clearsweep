Verdict: FIX FIRST

## Done when
- `docs/results-format.md` lists every column measurements 2 to 5 need, each traced to its measurement row: **Met.** Every column has a "Measurement" cell, and the "What each measurement needs" table covers every quantity in rows 2 to 5. One weak spot is Low finding 3.
- A misspelt key in a test config makes `lib/config` fail with the key's name: **Met.** `test_misspelt_key` fails with "misspelt-key.conf:4: unknown key 'scand.metod'". A misspelt process name ("scnad") is refused too.
- `make check-results` passes on the test fixtures, and `tools/check_results.py` rejects a CSV with a missing stamp line or column, in its tests: **Met.** `make check-results RESULTS=tests/fixtures/results` reports 8 files and 0 problems. `test_each_stamp_line_missing` and `test_each_column_missing` cover the rejections. The committed fixtures are byte-for-byte the same as the CSVs `test_stamp` writes fresh.
- `make test` passes with 0 warnings: **Met.** gcc runs with `-Werror` and no warning lines appeared.

## Findings

**[Medium] docs/results-format.md:216-223, camd and staged write their logs to disk inside the timed part of the next sweep**
- **What is wrong:** The doc picks when `camd` and `staged` save their in-memory logs:
  - `camd` saves "after it has replied to that GET_CLOCK and before it receives its next request".
  - `staged` saves after replying to SWEEP.

  But in the plan's Flow A, `focusd` sends SWEEP (step 3), then GET_CLOCK (step 4), then starts its frame timer. So both saves happen after the stage has started moving and `focusd` is already sweeping:
  - `camd` can save up to about 1,800 rows (the doc's own worst case) before it reads `focusd`'s first CAPTURE_LATEST, the request for the newest frame.
  - While `staged` is saving, it cannot answer `camd`'s POS_AT, the request for the stage's true height at a frame's time. Each capture depends on that answer.
- **Second gap:** The doc says "the next GET_CLOCK" without saying whose. `inspectd` sends GET_CLOCK as well, so a GET_CLOCK from `inspectd` could also start a save at any moment.
- **Why it matters:** This keeps the letter of David's decision ("only when no request is being answered"). But disk time lands right inside what measurement 3 measures (`focusd`'s wait per capture, missed frames) and measurement 2 (time to focus). It can also push the first capture past its deadline of about 67 ms. The plan's summary says "Nothing slow sits inside the loop."
- **Fix:**
  1. Choose save points outside the window from SWEEP to the end of the sweep. One way: swap to a second buffer and let a low-priority writer thread save the old one, so the write only runs when the loop is idle.
  2. State that only `focusd`'s GET_CLOCK counts as a save point.
  3. Record how long each save takes, so any overlap with a sweep shows up in the data.

  This touches David's m07 decision, so he should confirm the new save point.

**[Medium] Makefile:47, `make check-results` will fail on `main`'s existing results once merged**
- **What is wrong:** This branch was cut before m03 was merged. `main` now has `results/neighbour_check.csv`, and its first line is `# ClearSweep neighbouring-tile focus check…`, not `# stamp: 1`. After the merge, `make check-results`, which checks `results/` by default, will report that file as missing its stamp and exit non-zero.
- **Merge conflict:** The diff against `main` also shows this branch deleting `main`'s `neighbour-check` make target and its help line. That is just the old branch point, but the merge will conflict in the Makefile.
- **Why it matters:** `make check-results` is meant to be the gate that proves every result is stamped. If it fails on a known, legitimate file from day one, people learn to ignore it.
- **Fix:** Rebase onto `main`, or merge `main` into the branch, and keep the `neighbour-check` target. Then do one of these:
  - Have `check_results.py` check only files whose first line is `# stamp:`, and list the other files as "not a stamped run CSV".
  - Keep a short, named list of exempt files, with `neighbour_check.csv` on it.
  - Move host-analysis CSVs to their own folder.

  Add a test for whichever you choose.

**[Low] docs/results-format.md:432, 438, "peak error" is traced vaguely**
- **What is wrong:** For measurements 3 and 4 the doc says "`focusd-sweep.peak_z_um` against true z from `camd-frame`". But `peak_z_um` is in commanded coordinates, and `camd-frame.true_z_um` is where the stage was at each frame, not where focus really is. Neither the true focus height nor the conversion from commanded to true height is named.
- **Why it matters:** Peak error is in the claim rows of measurements 3 and 4, and the analysis task will have to guess the recipe.
- **Fix:** Spell out the recipe, for example: the reference focus z comes from the stack (the analysis task fixes which), and the commanded-to-true shift comes from `staged-move` or the matched `camd-frame` rows. This is the same wording as measurement 2's "the analysis task fixes the reference".

**[Low] lib/config/config.h:104-107, every process must call `config_seed()`, not only "a process that needs the seed"**
- **What is wrong:** `run.base_seed` and `run.repeat` are required in every config, and `config_finish()` refuses any `run.` key nobody asked for. A process that never calls `config_seed()` therefore fails with "unknown key 'run.base_seed'". `httpd`, for example, writes no CSV, so it has no reason to call it.
- **Why it matters:** That message is misleading, and the bug would surface later in tasks for other processes.
- **Fix:** Reword the comment to say every process must call `config_seed()`. Or have `config_finish()` treat these two keys as always asked for.

**[Low] tools/check_results.py:34, the list of process names is written in two places with no test tying them together**
- **What is wrong:** `PROCESSES` in the Python checker copies `config_processes[]` in `lib/config/config.c`. The doc lists the names a third time. The column lists have a cross-check: `make test` writes CSVs with the C lists and checks them against the doc. The process names have no such check.
- **Fix:** Have the checker read the list from the doc, the way it reads the columns. Or add a test that compares the C list with the doc.

## Test run
- `make`: built `lib/config`, `lib/motion`, `lib/stamp` and 4 C tests with `-Wall -Wextra -Werror`. No warnings.
- `make test`: exit 0.
  - C tests: `test_config` 122 passed, 0 failed; `test_motion` 163 passed, 0 failed; `test_smoke` 2 passed, 0 failed; `test_stamp` 119 passed, 0 failed.
  - Checker on the CSVs `test_stamp` writes: 8 files, 0 problems.
  - Python: 53 tests, OK.
- `make check-results`: 0 CSV files in `results/` on this branch, 0 problems.
- `make check-results RESULTS=tests/fixtures/results`: 8 files, 0 problems.
- `diff -r tests/fixtures/results build/stamp-out/csv`: identical.
- **Not run:** the checker against `main`'s `results/` folder (permission was refused). Medium finding 2 comes from reading `results/neighbour_check.csv` in the main checkout and the checker's code.
- **No problems found:** no protected paths changed beyond what the task allows (`docs/results-format.md` is what the task asks for; `agents/handoff/07.md` is the Builder's own). The handoff's latest test counts for `test_config`, `test_motion` and `test_smoke` match what I saw.
