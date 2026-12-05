Verdict: ACCEPT

## Done when
- **Met.** `make test` passes with 0 warnings. The build uses `-Werror`, and no line of `make` output contains a warning or error. Every C and Python test passed (see Test run).
- **Met.** `make m1-check` prints "m1-check: rerun matches results/m1-metrics.csv (201 lines, git_commit line ignored)".
- **Met.** In `main`, `write_csv` can't be reached when `test_failed` is not 0 (`tests/test_focus.c:933-937`). `write_csv` is only called in the `else if` branch, and that branch runs only when `test_failed` is 0. When a check has failed, the program prints how many failed, leaves any old file alone, and reaches `TEST_DONE()`, which returns 1 because `test_failed` is not 0 (`tests/test.h:30`).
- **Met.** In `measurement_1`, no `return` skips the frees. Both early exits (lines 701 and 762) are now `goto done`. The normal path also falls through to `done:` (line 818), which frees all cache entries plus `sharp`, `ta`, `tb` and `frame`. Every pointer starts as either a `malloc` result or NULL (`cache` is set to all zeros), so each `free` is safe. The `goto` skips some variable declarations, but none are variable-length arrays, so this is valid C.
- **Met.** The "Sources" comment in `lib/focus/focus.c:11-16` no longer says the citations are unchecked. It also says that "each formula here matches the papers' own text" has not yet been checked.
- **Met.** `results/m1-metrics.csv` is unchanged on the branch: it does not appear in `diffstat.txt` or `full.diff`. The rerun matches it on every line except `git_commit`.

**Protected paths:** the branch's only protected change is `agents/handoff/15.md`, which the task allows. The working copy of `CLAUDE.md` is the same as the trusted copy. No finding.

## Findings

- **[Low] lib/focus/focus.c:11-14: the citation check is claimed but not recorded**
  - **What is wrong:** the comment says that on 2026-12-05 every citation was checked against "publisher and library index records" and that "all matched". Neither the comment nor the handoff names a single record that was used. That includes the Tenenbaum 1970 Stanford thesis, which ordinary journal indexes don't list. I can't confirm the check happened or what it compared.
  - **Why it matters:** rule 3 says never claim a result that can't be backed up. The plan also requires every citation to be checked before the README uses it. If the check isn't recorded, the README step will have to either trust this sentence or do the check again.
  - **Fix:** before the README uses these citations, add a short note in the handoff or `docs/notes/` with one line per citation: the record used (for example a DOI or library catalogue entry) and what was compared. That needs David's approval if it goes under `docs/`. This doesn't block this task.

Nothing else found. I also checked these and found them correct:
- **`m1-check` writes only under `build/m1/`.** If the rerun has a failed check, `test_focus` exits 1, so make stops before comparing. If the files differ, the target prints the first differences and runs `exit 1`.
- **The fix answers the m06 finding.** A failed check during `make m1` now leaves `results/m1-metrics.csv` as it was. That covers both parts of rule 8: "writes nothing under `results/`" and "prints how many failed and exits non-zero".
- **The new comment at line 815 is accurate.** After a failed allocation, `m1_n_rows` is not increased. Also, the failed allocation is itself already recorded as a failed check.

## Test run
- `make`: built with no warnings or errors. My first count found 9 matching lines, but those were compile commands containing the `-Werror` flag. A second `make` printed nothing matching.
- `make test`: everything passed. Exit status was 0 (stated by inference: the run reached the last step, Python's unittest, which only runs after every earlier test exits 0).
  - `tests/test_config.c: 128 passed, 0 failed`
  - `tests/test_focus.c: 5204 passed, 0 failed`
  - `tests/test_motion.c: 163 passed, 0 failed`
  - `tests/test_smoke.c: 2 passed, 0 failed`
  - `tests/test_stamp.c: 119 passed, 0 failed`
  - `check_results: 8 CSV files checked in build/stamp-out/csv (0 exempt), 0 problems`
  - Python: `Ran 85 tests … OK`
- `make m1-check`: `test_focus: wrote build/m1/m1-metrics.csv`, `5204 passed, 0 failed`, `m1-check: rerun matches results/m1-metrics.csv (201 lines, git_commit line ignored)`.
- **Not run:** I couldn't repeat the handoff's forced-failure test (an added `CHECK(0)`) or its failed-allocation tests with AddressSanitizer. Both need code changes, which a reviewer may not make. I checked those code paths by reading the code instead (see Done when).
