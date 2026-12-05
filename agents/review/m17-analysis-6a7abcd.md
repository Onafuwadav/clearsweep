Verdict: FIX FIRST

## Done when
- `make test` passes with 0 warnings and runs `tools/test_analyse.py`: **Met.** All C tests passed with 0 failures. Python ran 128 tests, OK. No warnings in the output. The `unittest discover -s tools -p "test_*.py"` line picks up `test_analyse.py`.
- Every statistic in rows 2 to 5 has a test with a hand-worked value in a comment: **Met.** Each of `TestM2`, `TestM3`, `TestM4` and `TestM5` has a `test_statistics`, and its comment works out every value by hand, including the percentile steps. I checked the m2, m3 and m4 working by hand and it matches.
- Each claim rule has a MET test, a NOT MET test, and refuses a condition with fewer than 3 repeats: **Met.** `TestClaims` covers m2, m3, m4 (both comparisons) and m5. Each refused case uses 2 repeats.
- `make analysis-test` writes `build/analysis/tables.md`, and a test shows it stops with a clear message and writes nothing if `check_results.py` fails: **Met.** I ran it and it wrote `tables.md`, `summary.csv` and the 4 PNGs. `TestRefusals.test_failed_check_writes_nothing` checks exit 1, the message, the file's name, and that `--out` does not exist afterwards.
- `tables.md` starts with the git commit and lists its input files: **Met.** Line 1 is `git_commit: 6a7abcd…-dirty`. The `-dirty` is only because of the untracked `.review-input/`. There are 204 `input:` lines for 204 files.
- `grep -rn "results/" tools/analyse.py` shows no path that writes under `results/`: **Met.** It finds 2 lines, both about reading the reference file. `run()` also refuses an `--out` inside `results/`, and a test covers that.

The only protected file changed is `agents/handoff/17.md`, which the task allows.

## Findings

**[Medium] tools/analyse.py:192-197 and 544-572: a rerun of a measurement 5 run is quietly merged into the original, not refused**
- **What is wrong:** `docs/notes/decisions.md` (m17) says: "Two files with the same config and seed (a rerun) are refused and named, not counted twice." The tool treats all files with the same config file, seed and config lines as one run, and simply adds their rows together. For measurements 2 to 4 a copy happens to be caught, because a repeated `sweep_id` stops the tool (line 357). Measurement 5 has no such check. A second copy of an m5 run, for example the same folder collected twice by `run_matrix` after a restart, gives one run with:
  - 2 `fault_start` rows;
  - 2 `fault_repeat` rows;
  - 1 time to resume, because the second `scan_resumed` finds nothing to pair with.

  The claim test is "fault repeats equal faults, and 0 tiles lost". Both still hold, so the claim stays MET while the per-run counts are doubled.
- I worked this out by reading the code. I could not run it: the Reviewer may only run make targets, and no test covers a rerun for any measurement.
- **Why it matters:** measurement 5 carries the pitch. This is exactly the double counting David's rule forbids, and the "exactly 1 fault repeat per fault" claim could pass on doubled data.
- **Fix:** while grouping in `load_runs`, refuse any run that holds two files with the same format and identical contents. Name both paths in the error. Do not refuse a run just because it has several files of one format, since a run that restarted `camd` legitimately writes several `fault-log` and `camd-frame` files. Add a test that copies one m5 run folder and one m2 run folder and expects an `AnalysisError` naming both files.

**[Low] tools/analyse.py:765-782: the measurement 4 claim needs the "large" timing runs to exist**
- **What is wrong:** `timing_names` decides which setting is "moderate" by comparing settings. It only works if exactly two non-zero timing settings are present. If the large-timing configs failed overnight, which the plan expects can happen, both m4 claims are REFUSED, even though every condition the claim needs (moderate timing, 100 µm/s²) is there.
- **Why it matters:** the claim could be lost for a reason unrelated to the claim. `decisions.md` already fixes moderate as 10 / ±2 / 10.
- **Fix:** recognise moderate by those values from `decisions.md` and keep the comparison only as a cross-check. Alternatively, accept a single non-zero setting when it matches those values.

**[Low] tools/analyse.py:427-433: m2 time to focus leaves out sweeps that did not end "ok"**
- **What is wrong:** EDGE and fault sweeps are counted in a column but left out of the time median and p95 that the claim compares.
- **Why it matters:** a method with more EDGE sweeps looks faster, and the claim can be MET on that basis.
- **Fix:** add a "not ok" count per side to the claim's "Compared:" text. Alternatively, ask David whether non-ok sweeps belong in time to focus.

**[Low] tools/analyse.py:236 (m3): the plan's "cost with inheritance on" is not computed**
- **What is wrong:** the plan's m3 claim column says the cost with inheritance on "is reported either way". The handoff says openly that no separate number is computed; only the on/off rows sit side by side. The "under 1,000 captures" check is also not done, which the handoff also says.
- **Why it matters:** the README would have to work this number out by hand, which hard rule 2 forbids.
- **Fix:** add, per load level, the median of (on p95 − no-inspectd p95) to the table and `summary.csv`. Also add a line flagging any repeat with fewer than 1,000 captures.

**[Low] tools/analyse.py:1117-1135: when the tool stops, old output from an earlier run is left in place**
- **What is wrong:** when the tool stops, it writes nothing, but files in `build/analysis/` from an earlier successful run stay there.
- **Why it matters:** after a failed `make analysis`, someone could copy numbers from the old `tables.md`.
- **Fix:** when stopping, delete the `OUT_FILES` in `--out` (or rename them `*.stale`) and say so in the message.

The handoff also mentions an assumed tile numbering, because `include/clearsweep.h` does not exist yet. That is acceptable: every joined frame's plane is checked against its tile, so a wrong numbering stops the tool instead of passing, and a test covers it.

## Test run
- `make`: built 4 library objects and 5 C test programs with `-Wall -Wextra -Werror`. Exit 0.
- `make test`:
  - test_config 128, test_focus 4456, test_motion 163, test_smoke 2 and test_stamp 119 passed, 0 failed in each;
  - `check_results` found 0 problems in 8 files;
  - Python `Ran 128 tests … OK`;
  - running it again and counting "warn" gave 0.
- `make analysis-test`: printed `m2: MET`, `m3: MET`, `m4: MET`, `m4: MET`, `m5: MET`. It wrote `tables.md`, `summary.csv` and 4 PNGs. Line 1 is the git commit, then a TEST DATA warning for 204 of 204 files, then 204 `input:` lines.
- `grep -rn "results/" tools/analyse.py`: 2 lines, both about reading the reference file.
- I could not run the m5 rerun check: running a script outside the make targets was refused under the Reviewer's command limits. That finding comes from reading the code.
