Verdict: ACCEPT

## Done when
- **Met.** Every metric is within 1 frame of the known best on every one of the 20 sweeps. All 200 rows in `results/m1-metrics.csv` are `ok,none`: 20 tuning sweeps plus 20 held-out sweeps, times 5 metrics. `make test` checks status OK and `frames_off <= 1.0` for every row (`tests/test_focus.c:802-803`), and it passes. The handoff gives the largest value as 0.8831 (normvar, held-out). I did not recompute that figure. I only checked that no row breaks the limit.
- **Met.** No repeated-plane sweep is wrongly called EDGE. Sweeps 1, 3, …, 19 repeat each plane in 1 to 2 frames, and the test checks this (`tests/test_focus.c:748-749`). Every one of their rows is `ok`, and the test fails if any of them is EDGE (line 805).
- **Met.** Hand-worked metric values on tiny images are worked out in comments. I redid the arithmetic for image A (Brenner 2100, Tenengrad 6800, variance of the Laplacian 5625, normalised variance 2025/330, Vollath F4 2700), the guard cases, the exact parabola, the tied-copy fits, the upward-opening parabola and the two-rejected-frames fit (peak 3.75). Every one matches the comment, and each comes from the formula, not from program output.
- **Met.** `results/m1-metrics.csv` exists, is stamped with the commit, and was written by the test. The stamp `# git_commit: 63251a13…` is on line 2, under a one-line description, so the file does not literally start with it. That does satisfy the "among its leading `#` lines" rule in `docs/results-format.md`. The earlier review raised this and it was not on the fix list. The stamped commit is the right one: only `agents/handoff/06.md` and the CSV itself changed after 63251a1.
- **Met.** `make test` passes with 0 warnings. The build uses `-Wall -Wextra -Werror` and every test passes (see Test run).

**Protected paths:** the branch changes `docs/results-format.md`, adding `m1-metrics.csv` to the list of files exempt from the normal results stamp. `docs/notes/decisions.md` on the trusted checkout records David's approval ("`results/m1-metrics.csv` is on the checker's exempt list … Approved in chat"). The fit additions are approved there too: frames added on a side of the best frame that has none above the threshold, `peak_outside`, and LOW_SIGNAL when fewer than 3 frames pass the guard. The other protected path changed is `agents/handoff/06.md`, which the Builder is allowed to write. No finding.

## Findings

- **[Low] tests/test_focus.c:927-934: the CSV is written even when checks failed**
  - **What is wrong:** `main` writes the CSV once measurement 1 finishes and only then returns the pass/fail result. If a check failed, `make m1` still replaces `results/m1-metrics.csv` and only afterwards exits with an error. The file has no line saying the run failed.
  - **Why it matters:** someone could commit a CSV from a failed run without noticing. The numbers would be real, but the file would look like a passing measurement.
  - **Fix:** check the failure count before `write_csv`. Either refuse to write when it is not zero, or add a `# checks_failed: N` header line.

- **[Low] tests/test_focus.c:759-762: early return leaks memory**
  - **What is wrong:** if `malloc` fails for a cache entry, `measurement_1` returns without freeing `sharp`, `ta`, `tb`, `frame` or the cache entries it already made. The same happens at line 701 when only some of the first four allocations succeeded.
  - **Why it matters:** only in this host test, and only when memory runs out. It does not affect results.
  - **Fix:** jump to a single cleanup block that frees everything (`free(NULL)` is safe to call).

- **[Low] lib/focus/focus.c:11-13: metric citations not checked**
  - **What is wrong:** the comment says the sources were written from memory and not checked against the papers. The handoff says the same.
  - **Why it matters:** the task asks for a source for each metric. The plan has every citation checked before the README uses it, so this is allowed for now, but it is still an open item.
  - **Fix:** check each citation when the README is written, or along with David's open decision on the metric table.

I found nothing else. I checked these and found them correct:
- The 64-bit bound that sets `FOCUS_MAX_PIXELS`, and the checkerboard test at that limit.
- The fit's seven status rules, which match the plan's Flow A step 7 plus the approved additions.
- The side rule always gives at least 3 frames at different z. Rule 4 guarantees a lower-scoring frame exists on each side.
- NaN and NULL inputs are rejected, and the parameter checks work.
- The library makes no QNX calls and allocates no memory.

## Test run
- `make`: every library and test built with `-Wall -Wextra -Werror` and no warnings.
- `make test`: everything passed.
  - `test_config.c: 128 passed, 0 failed`
  - `test_focus.c: 5204 passed, 0 failed`
  - `test_motion.c: 163 passed, 0 failed`
  - `test_smoke.c: 2 passed, 0 failed`
  - `test_stamp.c: 119 passed, 0 failed`
  - `check_results: 8 CSV files checked in build/stamp-out/csv (0 exempt), 0 problems`
  - Python: `Ran 85 tests … OK`
- `git show --stat fc49e76 f955960`: the only changes after 63251a1 are the handoff and the CSV, so the CSV's stamp matches the code under review.
- `grep -c ",ok,none," results/m1-metrics.csv` gave 200. The file has 200 data rows (201 non-`#` lines, including the column header), so every row is OK.
- Not run: I could not regenerate measurement 1 into `build/` or summarise it with a script, because the permission settings blocked running `test_focus --csv` and inline Python. The `make test` run above already checks every row against the same limits.
