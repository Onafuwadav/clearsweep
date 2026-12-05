Verdict: FIX FIRST

## Done when
- `make test` passes with 0 warnings and runs `tools/test_analyse.py`: **Met.** All C tests passed with 0 failures. Python ran 132 tests, OK, with no warnings in the output. `make test` finds `tools/test_*.py` automatically, so the new test file is included.
- Every statistic in table rows 2 to 5 has a test with a hand-worked value in a comment: **Met.** `TestM2`, `TestM3`, `TestM4` and `TestM5.test_statistics` each show the working. I rechecked several by hand (m3 p99 = 28.24, the m3 peak error shift of 0.4, m4 |shift| p95 = 0.295) and they are right.
- Each claim rule has a MET test, a NOT MET test, and refuses fewer than 3 repeats: **Met.** `TestClaims` covers m2, m3, both m4 rules, and m5 (refused there with 2 runs instead of 5).
- `make analysis-test` writes `build/analysis/tables.md`, and a test shows a failed check stops the tool with a clear message and nothing written: **Met.** I ran it and it wrote `tables.md`, `summary.csv` and the 4 PNGs. `test_failed_check_writes_nothing` checks exit code 1, the message, the file name, and that no output folder exists.
- `tables.md` starts with the git commit and lists its input files: **Met.** Line 1 is `git_commit: bf857a9…-dirty`. "-dirty" is only because the untracked `.review-input/` folder is present. One `input:` line follows per file.
- `grep -rn "results/" tools/analyse.py` shows no write path: **Met.** It finds 2 lines, both naming the default reference file, which is only read. `under_repo_results()` also refuses an `--out` inside `results/`.

## Findings

**[Medium] tools/analyse.py:197 and :638, a copy of one repeat under another config file name counts as a new repeat**
- **What is wrong:** The tool counts a run as new if its config file name differs, even when its settings and seed are the same as another run's. The repeat count only checks that a condition has 3 runs; nothing checks that the 3 seeds differ. Take ClearSweep with backlash on: if repeat 3 is missing and a copy of repeat 1 sits under a renamed config file, the condition holds seeds 1001, 1001 and 1002. That counts as 3 repeats and the claim can come out MET. I worked this out from the code; the permission settings blocked my test script, so it is not confirmed by a run.
- **Why it matters:** The plan ("Repeats") says each repeat uses its own seed, and the no-overlap rule only means something with 3 independent repeats. `decisions.md` says "Two files with the same config and seed (a rerun) are refused". The duplicate check only catches files with the same config file name.
- **Fix:** In `build_conditions`, stop if two runs of one condition share a seed or `run.repeat`, naming both config files. Add a test with a renamed copy.

**[Medium] tools/analyse.py:920–947, no per-condition statistics for measurements 2 to 4**
- **What is wrong:** The task says "every statistic in the plan's table, per condition and per repeat". `summary.csv` and `tables.md` give m2, m3 and m4 statistics per repeat only. Only m5 gets a per-condition row (`m5_kind_stats`). For example, `tables.md` has no single "median and p95 of time" for ClearSweep with backlash on; it has three per-repeat rows.
- **Why it matters:** The README tables need per-condition numbers. If they are missing, someone will compute or type them by hand, which breaks hard rule 2.
- **Fix:** Add per-condition rows for m2 to m4: median, p95, p99 and max over all repeats' values pooled together, as `m5_kind_stats` does. Test them with hand-worked values.

**[Low] tools/analyse.py:95, the task and the plan name different accelerations for the m4 claim**
- **What is wrong:** The task says m4 claims are made "at the middle acceleration". Of the plan's three values (none, 25 and 100 µm/s²), the middle one is 25. The plan says the claims are made at 100 µm/s², and the code uses 100.
- **Why it matters:** The code follows the plan, which is the source of truth. But the task and plan disagree, and the handoff does not mention it.
- **Fix:** No code change. David should confirm 100 µm/s² and have the task wording corrected.

**[Low] tools/analyse.py:534–550, m4 neither drops nor flags sweeps with an out-of-stack frame**
- **What is wrong:** The plan ("camd never tells focusd…") says the analysis scripts drop or flag any scored sweep that contains a frame from outside the stack. m2 and m3 drop such sweeps and count them. m4 keeps them in z error and peak error without showing how many there were.
- **Why it matters:** An out-of-stack frame shows the nearest edge plane, so it can bias the peak fit, and the table gives no hint of it.
- **Fix:** Add a "sweeps with an out-of-stack frame" count to m4's statistics and table, or exclude those sweeps from peak error.

**[Low] tools/analyse.py:788–805, "moderate" and "large" are guessed from the data, not checked against decisions.md**
- **What is wrong:** `timing_names` calls whichever non-zero timing setting is smaller "moderate". It never compares it with the values fixed in `decisions.md` (10 / ±2 / 10 and 30 / ±5 / 30). A wrong config would still be labelled moderate and used for the claim.
- **Why it matters:** The claim could be judged at a setting that is not the one decided on.
- **Fix:** Refuse the m4 claims unless the "moderate" tuple equals (10, 10, 2) for (cmd_delay_ms, ts_offset_ms, ts_jitter_ms).

**[Low] tools/analyse.py:763, a missing m3 load level is ignored, while one with too few repeats is refused**
- **What is wrong:** The plan runs 4 load levels. A level with 2 repeats makes the claim REFUSED, but a level with no runs at all is not noticed. This cannot turn a failing claim into MET, since fewer levels can only lower the count. It is inconsistent with "fewer is refused", though.
- **Fix:** Require all of 0.5, 1, 2 and 4 × T, with on and off present, before judging.

**[Low] tools/analyse.py:1158–1166, a stopped run leaves the previous output in place**
- **What is wrong:** When the tool stops (a check fails, or there is a duplicate), it writes nothing. But it also leaves the previous run's `build/analysis/tables.md` there. `make analysis` and `make analysis-test` share that folder, so a stale test-data `tables.md` can sit next to a real run that failed.
- **Fix:** Remove the old `OUT_FILES` before loading the input, or give `analysis-test` its own output folder.

No protected-path problems: the only protected change is `agents/handoff/17.md`, which the task allows. The tool computes no focus metric and never writes under `results/`. Nothing in this task touches the QNX-side rules (true z, `camd` deadlines, CLOCK_MONOTONIC).

## Test run
- `make`: built with no errors (gcc with `-Wall -Wextra -Werror`).
- `make test`: test_config 128, test_focus 4456, test_motion 163, test_smoke 2 and test_stamp 119 passed, 0 failed each. `check_results` checked 8 files with 0 problems. Python `unittest`: Ran 132 tests, OK.
- `make analysis-test`: printed `m2: MET`, `m3: MET`, `m4: MET`, `m4: MET`, `m5: MET`. It wrote `tables.md`, `summary.csv` and 4 PNGs to `build/analysis/`. `tables.md` line 1 is the git commit, followed by the TEST DATA warning (204 of 204 files) and the `input:` lines.
- `grep -rn "results/" tools/analyse.py`: 2 lines, both the reference file, which is only read.
- The test script for the renamed-copy finding was blocked by the permission settings, so that finding comes from reading the code and was not run.
