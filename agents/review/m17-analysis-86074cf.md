Verdict: FIX FIRST

## Done when
- `make test` passes with 0 warnings and runs `tools/test_analyse.py`: **Met.** All C tests pass with 0 failures. The Python run says `Ran 128 tests … OK` and prints no warnings, and test discovery picks up `tools/test_analyse.py`.
- Every statistic in plan rows 2 to 5 has a test with a hand-worked value in a comment: **Met.** I checked several of the hand workings myself and they are right: m2 p95 138 and 0.46; m3 p99 28.24 and p95 21.2; m4 shift p95 0.295; m5 median 325. The values come from the stated percentile method, not copied from the output.
- Each claim rule has a MET test, a NOT MET test, and refuses a condition with fewer than 3 repeats: **Met.** `TestClaims` covers m2, m3, m4 (both comparisons) and m5, each with a 2-repeat REFUSED case.
- `make analysis-test` writes `build/analysis/tables.md`, and a test shows it stops with a clear message and writes nothing if `check_results.py` fails: **Met.** I ran the target and the file was written. `TestRefusals.test_failed_check_writes_nothing` checks exit code 1, the message, and that the output folder does not exist.
- `tables.md` starts with the git commit and lists its input files: **Met.** Line 1 is `git_commit: 86074cf…-dirty`. It is dirty only because of the untracked `.review-input/` folder. All 204 inputs are listed.
- `grep -rn "results/" tools/analyse.py` shows no path that writes under `results/`: **Met.** It finds 2 lines, both naming the default reference file, which is only read. `run()` also refuses an `--out` inside `results/`.

## Findings

**[Medium] tools/analyse.py:417–541 and 897–910: no per-condition statistics for measurements 2 to 4**
- **What is wrong:** The task's Build list asks for "every statistic in the plan's table, per condition and per repeat". For m2, m3 and m4 the tool only works out each statistic separately for each repeat. Nothing pools the 3 repeats into one per-condition value, such as the m2 median time to focus over all the condition's sweeps, or the m3 p95 wait over all captures. m5 is the only measurement with a per-condition summary (`m5_kind_stats`). The m4 plot makes up its own ad hoc number instead: the median of the per-repeat medians (line 1069).
- **Why it matters:** The README tables will need one value per condition. Without it, someone will have to pick or combine numbers by hand, which breaks hard rule 2 (no hand-typed numbers).
- **Fix:** For m2 to m4, also compute each statistic over the pooled rows of all repeats in a condition. Write those rows to `summary.csv` with `repeat_seed=all`, as m5 already does, and add a per-condition table to `tables.md`. Add a hand-worked test for at least one pooled value.

**[Medium] tools/analyse.py:516–527: m4 neither drops nor flags sweeps with an out-of-stack frame**
- **What is wrong:** The plan says the analysis scripts "drop or flag any scored sweep that contains such a frame". An out-of-stack frame is one taken while the true stage height was outside the recorded images. `camd` then shows the nearest edge image and records this only in its own log. m2 and m3 drop these sweeps and count them, but m4 does neither. Such sweeps still feed the m4 peak error and z-error numbers, and the m4 table has no count of them. Only the "usable frames" count leaves those frames out.
- **Why it matters:** A peak fitted on frames that show the edge image is not a real focus estimate, and m4 is the accuracy measurement. Nobody reading the table could tell this had happened.
- **Fix:** Add a `sweeps_with_out_of_stack_frame` count to m4. At minimum, leave those sweeps out of the m4 peak error. If per-frame z error is meant to keep them, say so in the table note. Add a test case with an `ok` m4 sweep containing an out-of-stack frame.

**[Low] tools/analyse.py:802: the m4 z-error claim uses a statistic the plan does not list for m4**
- **What is wrong:** The plan lists m4's statistics as median and p95 absolute error "for the shift and the remainder separately". The claim compares the p95 of the total error per frame, which is not in that list, and the claim line does not say which statistic it compared.
- **Why it matters:** The plan is ambiguous here, so the choice should be explicit rather than hidden in code (CLAUDE.md: when plan and code disagree, tell David).
- **Fix:** Name the statistic in the claim text, for example "p95 of the total absolute z error per frame". Ask David to confirm total versus shift or remainder.

**[Low] Plan item not computed: "the cost with inheritance on is reported either way" (m3)**
- **What is wrong:** No number is produced for this. The handoff says so openly.
- **Why it matters:** It is part of the plan's m3 claim cell.
- **Fix:** Ask David how the cost is defined (for example, the on p95 wait minus the no-`inspectd` p95 wait, per load), then compute it.

**[Low] tools/analyse.py:765–782: "moderate" timing is guessed from the configs, not taken from `decisions.md`**
- **What is wrong:** `timing_names` decides which setting is "moderate" by ordering the non-zero settings it finds. It does not check them against the values `decisions.md` fixes (moderate 10 / ±2 / 10, large 30 / ±5 / 30).
- **Why it matters:** A mis-set config could quietly become the claim's condition.
- **Fix:** Check that the inferred moderate and large tuples equal the `decisions.md` values, and REFUSE the claim otherwise.

**[Low] tools/analyse.py:546–563: m5 does not catch a run read twice**
- **What is wrong:** m2 to m4 stop if a run's files are present twice, because the same `sweep_id` appears twice. m5 has no such check. A duplicated m5 run counts 2 faults and 2 fault repeats, and still passes "exactly 1 fault repeat per fault". The m5 checks also never confirm the fault happened at `csctl.fault_scan_pos` 10.
- **Fix:** Stop on duplicate `(scan_pos, attempt)` rows in `scand-tile`. Check that `fault_repeat` rows sit at `csctl.fault_scan_pos`.

**[Low] tools/analyse.py:403–404: crash instead of a clear message**
- **What is wrong:** If a frame has `in_fit=1` but no matching `camd-frame` row (possible when its status is not `scored`), the code fails with a raw Python `TypeError` rather than a clear `AnalysisError` message.
- **Fix:** Check for the missing row and raise `AnalysisError` naming the sweep and frame.

**[Low] tools/analyse.py:980: misleading column title in the m5 table**
- **What is wrong:** The m5 per-run column is titled "time to resume (ms)" but holds that run's *maximum*.
- **Fix:** Title it "max time to resume (ms)".

Protected paths: only `agents/handoff/17.md` changed, which the task allows. I saw no hand-typed result numbers and no writes under `results/`.

## Test run
- `make`: built every library and C test with `-Wall -Wextra -Werror`. No warnings, exit 0.
- `make test`: test_config 128, test_focus 4456, test_motion 163, test_smoke 2 and test_stamp 119 passed, 0 failed in each. `check_results` found 0 problems in 8 files. Python: `Ran 128 tests … OK`.
- `make analysis-test`: printed `m2: MET`, `m3: MET`, `m4: MET`, `m4: MET`, `m5: MET` and wrote `build/analysis/summary.csv`, `tables.md` and the plots. I read `tables.md`: line 1 is the commit, followed by a TEST DATA warning and 204 `input:` lines.
- `grep -rn "results/" tools/analyse.py`: 2 lines (36 and 1154), both naming the reference file, which is only read.
- Not run: `python3 -W error -m unittest tools.test_analyse`. The permission request for it was not approved, so the "0 warnings" check rests on the `make test` output only.
