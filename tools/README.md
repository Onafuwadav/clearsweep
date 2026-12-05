# tools

Host-side Python 3 tools (frame conversion, analysis plots, README table generator) and their tests (`test_*.py`).

## analyse.py

`make analysis RESULTS=<dir>` turns the stamped CSVs of measurements 2 to 5 into
`build/analysis/` (`summary.csv`, `tables.md`, plots). It runs `check_results.py` first and writes
nothing if any input fails (and removes its own output files of an earlier run from the output
folder), and it never writes under `results/`. `make analysis-test` does the same on made-up test
data from `test_analyse.py`, into its own folder `build/analysis-test/out/`.

- Files are grouped by their stamp: a run is one `config_file` + `seed` + config lines; a
  condition is the runs whose settings differ only in `run.repeat`; the measurement is read from
  the config's first line, `# m2:` to `# m5:`.
- Refused copies: two files of one run with identical contents; two files of one run with the
  same format and file name (apart from camd's files named by start time); and two runs of one
  condition that share a seed or `run.repeat`. Claims need exactly 3 repeats (5 runs per fault kind).
- Statistics are given per repeat and per condition (all repeats' values pooled).
- Reference focus: read from `--reference` (default `results/reference-focus.csv`, written by
  task 19; `docs/notes/decisions.md`, "Reference focus for the analysis"), the same for every
  method. It is a plane's z, so it is limited to the stack's plane spacing. If the file is
  missing, peak and final focus errors are skipped and `tables.md` says so.
- Shift sources: measurement 2's final focus error uses `staged-move` (no shift); measurements 3
  and 4's peak error use the matched `camd-frame` rows of the sweep's in-fit frames.
