Verdict: ACCEPT

## Done when
- `docs/results-format.md` lists every column measurements 2 to 5 need, each traced to its measurement row in the plan: **Met.** Every column in the eight format tables names the measurement it serves. The "What each measurement needs" table covers each quantity in plan rows 2 to 5: time and frames to focus, final focus error, wait per capture, missed frames (late and timeouts apart), peak error, ping count, naive tagging error, per-frame z error, usable frames, time to resume, tiles lost and fault repeats. The stamp covers what Flow E step 7 and "Guest setup for every run" ask for.
- A misspelt key in a test config makes `lib/config` fail with the key's name: **Met.** I saw it in the test output: `misspelt-key.conf:4: unknown key 'scand.metod'`, and for a misspelt process name `misspelt-process.conf:4: unknown process in key 'scnad.method'`. `tests/test_config.c:62-82` checks both messages.
- `make check-results` passes on the test fixtures, and `tools/check_results.py` rejects a CSV with a missing stamp line or column, in its tests: **Met.** `make check-results RESULTS=tests/fixtures/results` reported 8 files and 0 problems. `tools/test_check_results.py:77-116` removes each stamp line, and each column of every format, one at a time, and expects a rejection that names it. These tests can fail.
- `make test` passes with 0 warnings: **Met.** The C code is compiled with warnings treated as errors, so any warning would stop the build. All four C test programs and the 84 Python tests passed, with no warnings printed.

## Findings

No High or Medium findings.

**Plan and rules.** The task says to write `docs/results-format.md`, so that change to `docs/` is allowed. The other protected change is the Builder's own `agents/handoff/07.md`. True z appears only in `camd`'s and `staged`'s own logs, and the out-of-stack flag only in `camd`'s log (hard rule 4). `focusd` writes its files only after it has replied, never during a sweep (hard rule 5). The two m07 decisions in `decisions.md` are followed as written: logs are kept in memory until the process stops, and the ping count is read from a shared-memory counter.

**[Low] tools/check_results.py:38, the `neighbour_check.csv` exemption is not recorded as David's decision**
- **What is wrong:** The checker skips `results/neighbour_check.csv`. That file only has to carry a git commit line, not the full stamp. This was one of three fixes the previous review offered. The doc's own rule (results-format.md, "Exempt host-analysis files") says a file joins this list only "when its task says so or David approves it". Neither has happened: task 07 does not mention the file, and `docs/notes/decisions.md` has no entry for it.
- **Why it matters:** The task says the checker checks "every CSV under a folder". The plan's "93 of 99" figure comes from this file. Loosening the results gate is a choice for David, not for the Builder or the Reviewer.
- **Fix:** David confirms the exemption in the chat and it is recorded in `decisions.md`. If he declines, use one of the other two options from the last review: a separate folder for host-analysis CSVs, or checking only files that start with `# stamp:`.

**[Low] agents/handoff/07.md:116-119, part of the handoff is out of date**
- **What is wrong:** The handoff still says `make check-results` "will fail" once `results/neighbour_check.csv` lands. Fix 2 exempts that file, so this is no longer true. The rest of that warning still holds: task 06's `results/m1-metrics.csv` and task 12's time-per-tile file have no format and are not exempt, so `make check-results` will fail when they land.
- **Why it matters:** Whoever reads the handoff next gets a wrong picture of which files will break the check.
- **Fix:** Update the paragraph. Better still, add a line to tasks 06 and 12 saying their CSVs need either a format in `docs/results-format.md` or an approved exemption.

I found no C bugs in `lib/config` or `lib/stamp`:
- Every buffer copy has its length checked first.
- Adding the base seed and the repeat cannot overflow.
- Read errors, files that are too large and NUL bytes are all caught.
- `stamp_write` checks its inputs before writing anything.

The C library and the Python checker split lines, count config lines and handle `#` comments the same way. `make test` runs the checker on the CSVs that the C test writes, so if the C column lists and the doc ever differ, the tests fail.

## Test run
- `make -C <review folder>`: built all library files and the four C test programs with no errors or warnings.
- `make -C <review folder> test`:
  - `test_config`: 128 passed, 0 failed
  - `test_motion`: 163 passed, 0 failed
  - `test_smoke`: 2 passed, 0 failed
  - `test_stamp`: 119 passed, 0 failed
  - `check_results: 8 CSV files checked in build/stamp-out/csv (0 exempt), 0 problems`
  - Python: `Ran 84 tests in 16.192s, OK`
- `make -C <review folder> check-results`: `1 CSV files checked in results (1 exempt), 0 problems`, exit 0.
- `make -C <review folder> check-results RESULTS=tests/fixtures/results`: `8 CSV files checked ... (0 exempt), 0 problems`.
- My first `make` attempt was blocked by the permission system and did not run. For a while the shell's working folder was the main checkout, but every `make` above used `-C` on the review folder, so nothing ran in the main repository. Nothing was written outside `build/`.
