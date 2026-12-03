Verdict: FIX FIRST

All four "Done when" items are met and the build and tests are clean. The problem is the new `make check-results` target: run as it is, with no folder given, it fails on this branch, and the handoff says it passes. The fix is small. The three other findings are minor.

## Done when

- **Met:** `docs/results-format.md` lists every column measurements 2 to 5 need, and each column is linked to its row in the plan. I checked the plan's rows 2–5 one by one, plus the crash log in "Camera crash" step 6 (time of fault, `camd` back, scan resumed, tile repeated). Nothing is missing. It also follows David's decision in `docs/notes/decisions.md` that `camd` and `staged` keep their logs in memory until they are stopped.
- **Met:** a misspelt key makes `lib/config` fail with the key's name. The test printed `misspelt-key.conf:4: unknown key 'scand.metod'`. A misspelt process name fails too: `unknown process in key 'scnad.method'`.
- **Met:** `make check-results RESULTS=tests/fixtures/results` passes (8 files, 0 problems). The checker's tests reject a CSV with any one stamp line missing, any one column missing, and a missing closing line. The bare `make check-results` fails; see finding 1.
- **Met:** `make test` passes with 0 warnings (the compiler runs with `-Werror`).

## Findings

**[Medium] `Makefile:50` and `agents/handoff/07.md:217`: `make check-results` fails on the branch, and the handoff says it passes**
- **What is wrong:** with no folder given, the target checks `results/`. Since main was merged in (dbd9385), `results/` holds `neighbour_check.csv`, a file made on the host by an earlier task, with no stamp. I ran it and got `results/neighbour_check.csv:1: missing stamp line '# stamp:'`, then `make: *** Error 1`. The handoff says `0 CSV files checked in results, 0 problems`. That was true before the merge and is false now. The handoff's own "Noticed, not done" (lines 116–119) predicted this would happen; it has.
- **Why it matters:** this is the tool meant to confirm that every result is stamped (hard rules 2 and 3). Right now it fails before any measurement exists. Once people get used to it failing, a real missing stamp will be ignored. The handoff also reports an outcome that is not true today.
- **Fix:** give guest results their own folder, for example `RESULTS ?= results/runs`, and say so in the doc. Or define a format for the host's own CSVs. Either way, correct the handoff. Which one to choose is David's call, since it touches the plan's layout of `results/`.

**[Low] `docs/results-format.md:242`: the stated limit of 13 stage moves per autofocus call looks one too small**
- **What is wrong:** the plan (line 272) says the backlash take-up is two moves: down below the start, then up to the start. The doc counts it as one. For stop-and-go that gives 1 (MOVE_XY) + 2 (take-up) + 9 (steps) + 2 (below the peak, then up to it) = 14 moves, not 13.
- **Why it matters:** task 10 is told to size `staged`'s memory from this number. If the array is too small, rows are dropped. The loss would be counted in a `log_rows_dropped` row rather than lost silently, but the data would still be gone.
- **Fix:** recount from the plan's own move list (14), or let task 10 add a margin.

**[Low] `tools/check_results.py:249`: an empty folder passes**
- **What is wrong:** if the folder has no CSVs, the checker prints "0 CSV files checked, 0 problems" and exits 0.
- **Why it matters:** a night in which `run_matrix` collected nothing would look clean.
- **Fix:** add a `--min-files N` option, or make 0 files an error unless asked otherwise. `run_matrix` (task 14) can then use it.

**[Low] `agents/handoff/07.md:136–238`: the handoff does not cover the last two commits**
- **What is wrong:** the "Fix round 1" section says `camd` writes its rows after GET_CLOCK and `staged` after SWEEP. The doc now says (1c4ad0b) that both write only when stopped. The seed-key change to `config_finish` (c839c59) is not mentioned at all. The test counts it gives (122 config tests, 53 Python) do not match what runs now (128 and 76).
- **Why it matters:** the handoff is David's record of what was done. Here it describes a design that was replaced.
- **Fix:** add a short section for 1c4ad0b and c839c59, with current outcomes.

Nothing else turned up:
- No protected files changed beyond `docs/results-format.md`, which the task asks for, and the Builder's own handoff.
- True z appears only in `camd-frame` and `staged-move`, and the out-of-stack flag only in `camd-frame`, as hard rule 4 requires.
- No QNX calls are made (the task asks for plain C only).
- In the C code: no unchecked buffer copies, the seed sum cannot overflow (it is tested at the largest values), and a failed `stamp_write` writes nothing (tested).
- The tests are real: they break correct files one thing at a time, and the stamp test compares against output worked out by hand.

## Test run

| Command | Outcome |
| --- | --- |
| `make` | Built cleanly with `-Werror`, no warnings |
| `make test` | Exit 0. C tests: config 128 passed, motion 163, smoke 2, stamp 119, all 0 failed. Checker on `build/stamp-out/csv`: 8 files, 0 problems. Python: 76 tests OK |
| `make check-results RESULTS=tests/fixtures/results` | 8 files checked, 0 problems, exit 0 |
| `make check-results` | **Failed**: 1 problem in `results/neighbour_check.csv`, `make` Error 1 |
