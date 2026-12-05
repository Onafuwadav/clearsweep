# 17: analysis, README tables and plots          (branch: m17-analysis)

## Needs
Nothing (host only; never uses the QNX guest).

## Goal
One host tool that turns the stamped CSVs from the measurement runs into the README's results
tables and plots, and checks each measurement's claim rule, so no number in the README is typed
by hand. It is built and tested now on made-up test CSVs, before any real run exists.

## Read first
- docs/plan.md: "Measurements" (all of it: "Repeats", the table's "Statistics" and "A claim is
  allowed if" columns, "What carries the pitch"), "Peak error on blood tiles is limited by the
  plane spacing"
- docs/results-format.md: "The stamp", every "Format" section, "What each measurement needs",
  "Peak error and final focus error"
- tools/check_results.py and tests/fixtures/README.md (how stamped CSVs are read and checked)
- CLAUDE.md rules 2, 3 and 8

## Build
- `tools/analyse.py` (Python 3, numpy):
  - `--results DIR`: reads every stamped CSV under DIR, at any depth. It groups files by their
    stamp (`format`, `config_file`, `seed`, and the `config:` lines), never by folder names,
    because `tools/run_matrix` (task 14) has not fixed the folder layout yet. It runs
    `tools/check_results.py` first and stops if any file fails.
  - Measurements 2 to 5: every statistic in the plan's table, per condition and per repeat,
    using the columns in "What each measurement needs".
  - Peak and final focus error, as in "Peak error and final focus error":
    - Measurement 2's final focus error comes from `staged-move` (no shift needed).
    - Measurements 3 and 4's peak error uses the matched `camd-frame` rows as the shift source.
    - The reference focus is the stack's sharpest plane by Brenner. The Brenner function is
      imported from `tools/neighbour_check.py`, not rewritten. The output says that this limits
      the reference to plane spacing.
  - Measurement 4 splits each sweep's per-frame z error into the constant shift (the sweep's mean
    error) and the remainder.
  - Claim rules: one function per measurement that applies exactly the plan's rule to the named
    comparison and returns MET or NOT MET, with the numbers it compared:
    - m2: time to focus, ClearSweep vs stop-and-go, backlash on.
    - m3: p95 wait, inheritance off vs on, at 2 or more load levels.
    - m4: z error, ClearSweep vs plain Flow B; usable frames, ClearSweep vs ramps-dropped. Both
      only at the moderate timing setting and the middle acceleration.
    - m5: 0 lost tiles and exactly 1 fault repeat per fault, in every run.
  - Output to `--out DIR` (default `build/analysis/`), never `results/`:
    - `summary.csv`: one row per measurement, condition and statistic.
    - `tables.md`: the README-ready tables. Each claim line says MET or "NOT MET, reported as
      measured". Every file starts with the git commit and the list of input files.
    - Plots, if matplotlib is available (see David decides):
      - m3: missed frames per sweep against load, inheritance on vs off
      - m3: wait-per-capture histogram, on vs off, at 2× T
      - m4: z error by method, shift and remainder
      - m5: time to resume by fault kind
- `tools/test_analyse.py`: unit tests that write small made-up stamped CSVs into a temp folder.
  Every one is labelled "TEST DATA, not a measurement" in its `config:` lines. The numbers are
  chosen so each statistic and each claim rule can be worked out by hand in a comment. There is
  at least one MET and one NOT MET case per claim rule, plus a case with 2 repeats instead of 3
  (must be refused, not passed).
- `Makefile`: `make analysis RESULTS=<dir>` runs it into `build/analysis/`, and
  `make analysis-test` runs it on the test CSVs. `make test` includes `tools/test_analyse.py`.

## Rules for this task
- Never write under `results/`. Never commit a made-up CSV outside `tools/` test code or
  `tests/fixtures/`.
- No result is computed from real runs in this task: none exist yet.
- No protected file changes apart from `agents/handoff/17.md`.

## David decides
- If `import matplotlib` fails on the host, ask whether to install it (`sudo apt install
  python3-matplotlib`). Do not wait: build tables first, with plots skipped and a clear message.
- The reference focus (sharpest plane by Brenner) is the default. Put in the handoff whether a
  sub-plane reference (a parabola through the stack's Brenner scores) would change any claim
  rule's outcome on the test data. David decides later whether to switch.

## Done when
- [ ] `make test` passes with 0 warnings, and it runs `tools/test_analyse.py`.
- [ ] Every statistic in the plan's measurement table rows 2 to 5 has a test with a hand-worked
      value in a comment.
- [ ] Each claim rule has a MET test and a NOT MET test, and refuses a condition with fewer than
      3 repeats.
- [ ] `make analysis-test` writes `build/analysis/tables.md` from the test CSVs. A test shows it
      stops with a clear message, and writes nothing, if `check_results.py` fails on any input.
- [ ] `tables.md` starts with the git commit and lists its input files.
- [ ] `grep -rn "results/" tools/analyse.py` shows no path that writes under `results/`.
