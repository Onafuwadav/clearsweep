Verdict: FIX FIRST

All four "Done when" items are met, and `make test` passes with no warnings. Two places in `docs/results-format.md` go against `docs/plan.md`, though, and later tasks will build from that file. CLAUDE.md says plan disagreements go to David before anything changes. Both fixes are a few lines in the doc; one needs David to decide.

## Done when

- Met: `docs/results-format.md` lists every column measurements 2 to 5 need, and each one is traced to its measurement row. Every column has a "Measurement" cell, and the closing table "What each measurement needs" covers each quantity in plan rows 2 to 5. I checked each against the plan.
- Met: a misspelt key in a test config makes `lib/config` fail with the key's name. The test printed `misspelt-key.conf:4: unknown key 'scand.metod'`.
- Met: `make check-results RESULTS=tests/fixtures/results` passes (8 files, 0 problems). `tools/test_check_results.py` rejects every stamp line removed in turn (`test_each_stamp_line_missing`) and every column removed in turn for all 8 formats (`test_each_column_missing`).
- Met: `make test` passes with 0 warnings. gcc runs with `-Werror`, so any warning would stop the build.

## Findings

**[Medium] docs/results-format.md:268 and :285: the two new logs have no rule keeping disk writes out of a sweep**

- **What is wrong:** the Builder added two formats the task did not list: `camd-frame` (the camera's log) and `staged-move` (the stage's log). The doc only says each is "written in batches". It does not say when.
  - `camd` (the camera) and `staged` (the stage) don't run at their own priority. While they answer `focusd`, the focus controller, they run at its top priority, inside the capture-and-move path of every sweep.
  - If either one flushes a batch to disk mid-sweep, `focusd` waits for that disk write.
- **Why it matters:**
  - The plan says "Logs go to memory and are written to disk after each sweep" (plan:12, plan:89) and that nothing slow sits inside the loop.
  - A camera disk write in the middle of a capture would show up as extra wait per capture and extra missed frames. Those are exactly what measurement 3, one of the two headline results, measures. The disk would contaminate the result.
- **Fix:** add a rule under both formats: rows stay in memory and go to disk only when no sweep is running (for example, when the next GET_CLOCK or SWEEP arrives, or at shutdown), never while a request is being answered. Also state the memory bound for one sweep's rows.

**[Medium] docs/results-format.md:211 and :229: the `superd` ping count is in 3 of the 8 formats, but the plan says every CSV**

- **What is wrong:** the plan says "the ping count goes in every CSV so its effect on measurement 3 can be checked" (plan:95). The doc puts it only in `focusd-sweep`, `scand-tile` and the fault log.
- **A second gap:** filling `focusd-sweep.pings` means `focusd` must ask `superd` (the supervisor) for its ping count. The plan's table of messages has no message from `focusd` to `superd`. The handoff passes this on to task 13 without saying it is new.
- **Why it matters:** this is a plan disagreement, and CLAUDE.md says to stop and tell David. Adding a message to `focusd`, which runs the timing-critical loop, is a design change he should approve.
- **Fix:** ask David to pick one:
  - (a) Accept "the ping count is in the files measurement 3 reads" and have the plan reworded.
  - (b) Add a ping-count field to every format, or to a closing stamp line, and say how each writer gets it. Prefer a way that adds no message to `focusd` mid-sweep, such as reading a shared counter.

**[Low] docs/results-format.md:233 and :249: the camera's crash record can be lost, or overwritten after a restart**

- **What is wrong:**
  - For a crash fault, `camd` writes its `fault_start` row just before `abort()`. `abort()` kills the process without writing out text still waiting in its output buffer, so the row may never reach disk.
  - The doc also says each process writes "its own file", but `camd` is restarted after every fault. A new `camd` that opens the same file name for writing would wipe the old file, including the `fault_start` row.
- **Why it matters:** measurement 5's time to resume is `scan_resumed` minus `fault_start`. If that row is lost, a crash run has no start time.
- **Fix:** have the doc say that `camd` flushes the `fault_start` row to disk before `abort()` or before the hang starts. Also say that each `camd` instance writes a new file, for example named by its `clock_t0_ns` or start time, and never reopens an old one for writing.

**[Low] lib/config/config.c:231 against tools/check_results.py:43: the C reader and the checker disagree on a leading `+`**

- **What is wrong:**
  - The C library reads whole numbers with `strtoll`, which accepts `+5`. So `run.base_seed = +5` loads, and the stamp records seed 5.
  - The Python checker's pattern `^-?[0-9]+$` refuses `+5`, so it would reject a CSV that the C library wrote happily.
- **Why it matters:** this fails loudly, not silently. But it means a run could finish overnight and only then be rejected.
- **Fix:** refuse a leading `+` in `parse_int` (or allow it in `WHOLE`), and add a test for it.

**[Low] docs/results-format.md:80: a misspelt key is only caught if the process that owns it runs**

- **What is wrong:** a misspelt key is caught only by `config_finish()` in the process that owns that prefix. The doc says `inspectd.load_t = 0` means "`inspectd` is not run". In that condition, nothing ever checks the `inspectd.*` keys, so a typo there passes silently. The same goes for `csctl.*` and `bench.*` if those tools are not started for a condition.
- **Why it matters:** the task's goal is that "a typo cannot pass silently".
- **Fix:** either always start every process that has keys in the config (`inspectd` idling at load 0), or add a whole-file check that `tools/run_matrix` runs before each condition.

Nothing else turned up:
- **Hard rule 4 (no true z for `focusd`):** no `focusd` format carries true z, and the out-of-stack flag appears only in `camd`'s log.
- **C code:** buffers are size-checked, the seed sum cannot overflow, all errors are checked, and nothing is allocated.
- **Tests are not circular:**
  - The exact-stamp test compares against a stamp written out by hand.
  - `make test` checks the column lists in `stamp.h` against the doc's tables.
  - Each failing Python case breaks exactly one thing in a copy of a good file.
- **Protected files:** the only ones changed are `docs/results-format.md`, which the task asks for, and the Builder's own `agents/handoff/07.md`.

## Test run

Run in the review worktree at commit 2174f91.

- `make clean && make`: built 3 library objects and 4 test programs with `-Werror`. No warnings, no errors.
- `make test`: passed.
  - `test_config` 114 passed, `test_motion` 163 passed, `test_smoke` 2 passed, `test_stamp` 96 passed, all with 0 failed.
  - `check_results: 8 CSV files checked in build/stamp-out/csv, 0 problems`.
  - Python: `Ran 51 tests ... OK`.
- `make check-results RESULTS=tests/fixtures/results`: `8 CSV files checked ..., 0 problems`.
- `make check-results`: `0 CSV files checked in results, 0 problems`.

These match the numbers in the Builder's handoff.
