Verdict: FIX FIRST

The branch was cut from `main` at 8a2a37d. Since then, 44ee828 on `main` rewrote this task file and `docs/notes/decisions.md`, and the change concerns the reference focus. The Builder followed the branch's older copy of the task. Judged against the trusted copy, the reference focus is done the wrong way. Everything else is in good shape.

## Done when
- `make test` passes with 0 warnings and runs `tools/test_analyse.py`: **Met.** It ran 125 Python tests, all OK, with no warnings. The tools/ test discovery picks up `test_analyse.py`. All C tests passed with 0 failures.
- Every statistic in rows 2 to 5 has a test with a hand-worked value in a comment: **Met.** I checked a sample of the worked values by hand (the m2 p95 of 138 and 0.46, the m3 p99 of 28.24 and the m4 shift p95 of 0.295) and they are right.
- Each claim rule has a MET test, a NOT MET test and a refusal with fewer than 3 repeats: **Met.** This holds for m2, m3, both m4 rules and m5.
- `make analysis-test` writes `build/analysis/tables.md`, and a test shows it stops, with a clear message and nothing written, if `check_results.py` fails: **Met.**
- `tables.md` starts with the git commit and lists its input files: **Met.** Line 1 is `git_commit: …`, followed by `input files: 204` and one `input:` line per file.
- `grep -rn "results/" tools/analyse.py` shows no path that writes under `results/`: **Met.** The grep returns nothing.

## Findings

**[High] tools/analyse.py:34-38, 193-246 and 1076: the reference focus does not follow the task or David's decision**
- **What is wrong:** The trusted task says the reference focus is read from a file given with `--reference FILE` (default `results/reference-focus.csv`, written by task 19). If that file is missing, peak and final focus errors are skipped with a clear message. The tool has no `--reference` option. Instead it works out its own reference for every tile: the z of the sharpest plane by Brenner.
- **This also contradicts `docs/notes/decisions.md`, "Reference focus":**
  - zea/8 and USAF/11 should use David's by-eye pick.
  - Blood tiles should use the median of the four C metrics' sharpest planes.
  - "Neither depends on the loop's own metric". Brenner is the loop's default metric, so the tool's reference is the very kind David ruled out.
- **Why it matters:** Every peak error (m3, m4) and final focus error (m2) in the README would be measured against a reference built from the loop's own metric. That flatters the loop, and the decision was made to prevent exactly that. The handoff's question to David about a sub-plane reference is also out of date: the trusted task says the matter is settled.
- **Fix:**
  - Rebase `m17-analysis` onto the current `main` so the branch holds the current task and decisions.
  - Replace the `References.ref()` Brenner computation with a reader for `--reference FILE`.
  - Skip peak and final focus errors, with a clear message in `tables.md` and on stderr, when the file is missing.
  - Add tests that use a made-up reference file and a missing one.
  - The `check_plane` tile-numbering guard can still use `index.txt`.

**[Medium] tools/analyse.py:398-446: measurement 3's "cost with inheritance on" is not computed**
- **What is wrong:** The plan's m3 claim column says "the cost with inheritance on is reported either way". No statistic or line computes that cost. The handoff admits this under "Noticed, not done", but the task's Build list asks for every statistic in the plan's table.
- **Why it matters:** Rule 2 says README numbers come only from scripts. If the README states this cost, someone would have to work it out by hand from two table rows.
- **Fix:** For each load level, compute the difference between the inheritance-on p95 (and median) wait and the no-`inspectd` p95 wait. Put it in `summary.csv` and next to the m3 claim line, and add a hand-worked test.

**[Low] tools/analyse.py:703-720: the timing settings are guessed instead of read from the decision**
- **What is wrong:** `timing_names()` works out "moderate" by comparing settings. It needs exactly two settings that are not all zero, or it refuses both m4 claims. `decisions.md` now fixes the values: moderate is 10 / ±2 / 10 and large is 30 / ±5 / 30.
- **Why it matters:** If the "large" runs fail overnight, the m4 claims are refused even though the moderate data is complete. A wrongly typed config could also be labelled moderate without anyone noticing.
- **Fix:** Match the decided values exactly, and refuse the claim only if the moderate condition itself is missing.

**[Low] tools/analyse.py:482-510 and 758-776: m5 does not check that every fault was followed by a resume**
- **What is wrong:** A `fault_start` with no later `scan_resumed` is quietly left out of the time-to-resume list. The claim never compares the `resumes` count with the `faults` count.
- **Why it matters:** A run whose scan never moved again would still show an m5 maximum time to resume, computed from the other runs only.
- **Fix:** Require `resumes == faults` in each run, both for the claim and for the time statistics, and add a test.

**[Low] tools/analyse.py:67: hard-coded personal data path**
- **What is wrong:** `DEFAULT_FRAMES` is a fixed absolute path that includes the user's home folder.
- **Why it matters:** The tool breaks on any other machine.
- **Fix:** Take the default from the Makefile's `FRAMES` variable only, or make `--frames` required.

**Note, not a finding against the code:** the m3 claim needs exactly 3 repeats at every load level, or the whole claim is refused. More than 3 repeats also refuses. The handoff asks David about this; it is a strict reading but it is safe.

## Test run
- `make`: built the libraries and the 5 C test programs with `-Wall -Wextra -Werror`, with no errors.
- `make test`:
  - test_config: 128 passed, 0 failed.
  - test_focus: 4456 passed, 0 failed.
  - test_motion: 163 passed, 0 failed.
  - test_smoke: 2 passed, 0 failed.
  - test_stamp: 119 passed, 0 failed.
  - `check_results`: 8 files checked, 0 problems.
  - Python: `Ran 125 tests … OK`, no warnings.
- `make analysis-test`:
  - It wrote 204 TEST DATA CSVs to `build/analysis-test/`.
  - It printed `m2: MET`, `m3: MET`, `m4: MET`, `m4: MET`, `m5: MET`.
  - It wrote `build/analysis/summary.csv` and `tables.md`.
  - `tables.md` line 1 is `git_commit: cdf03fb…-dirty`. The `-dirty` comes from the reviewer's untracked `.review-input/`, not from the Builder.
  - Line 5 is the TEST DATA warning, and the `input:` lines follow.
- `grep -rn "results/" tools/analyse.py`: no output.
- I compared the branch's task and decisions files with the trusted copies. Both differ: the branch has the copies from before 44ee828.
