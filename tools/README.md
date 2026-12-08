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

## m6_sheet.py, m6_offline.py, focuslib.py (measurement 6, offline half; task 19)

- `make m6-sheets FRAMES=<dir>`: `m6_sheet.py` writes `build/m6/sheets/<stack>.html` for the 20
  test stacks (zea/8, USAF/11, 18 blood tiles drawn with seed 19), each plane labelled only with
  its plane number and z, and `build/m6/picks-template.csv`. The picker fills the template in and
  commits it as `docs/notes/by-eye-picks.csv`.
- `make m6-offline FRAMES=<dir>`: `m6_offline.py` into `build/m6/`. It refuses, and writes
  nothing, without a complete picks file. The four C metrics come from `build/libfocus.so`
  (built by `make`) through `focuslib.py` (ctypes); JPEG size is Pillow at quality 75, labelled
  as an approximation of OpenFlexure's colour hardware encoder. Sun et al.'s criteria, the
  SYNTHETIC conditions and every ASSUMPTION are described at the top of `m6_offline.py`.
- `make m6-results FRAMES=<dir>`: the same into `results/`, only from a clean worktree with the
  picks file committed, and only if every check passed.
- `make m6-check FRAMES=<dir>`: reruns into `build/m6/` and compares with `results/`, leaving out
  the `git_commit` line and the lines marked `[host timing, not QNX]`.

## The run matrix (task 14): make_configs.py, config_keys.py, run_matrix, matrix.sh, matrix_summary.py

- `make configs`: `make_configs.py` writes `configs/`, one file per run of measurements 2 to 5
  (105: m2 18, m3 27, m4 45, m5 15). Each file starts `# mN: <condition>, repeat R` and writes
  out every condition key and the decided values (`docs/notes/decisions.md`); why each value
  is what it is, and the seeds, are at the top of `make_configs.py`. `test_run_matrix.py`
  checks the committed `configs/` is exactly what the tool writes.
- `config_keys.py`: every key the programs know, read from the `config_get_*()` calls in
  `src/*/*.c` (a key that is not a plain string literal is an error). `make_configs.py` and
  `run_matrix` check every key of every config against it.
- `run_matrix` (a `sh` script that runs in the guest): runs configs one by one; restarts every
  process for each; runs the scan (m2, m3, m5; `csctl fault` first for m5) or 10 `af_client`
  sweeps on zea/8 (m4); prints a line on the serial console after each sweep, and a "still
  running" line at least once a minute while it waits; kills a config that passes its time
  limit; moves a config's folder to `runs/` only if every step passed; skips configs that are
  already in `runs/`. A config cut off by a guest restart (its `work/<config>/started` file is
  still there) is moved to `failed/` and not run again unless `-R`. The dry run (`-n N`) passes
  `-N N` to `scand`, which stops by itself after N tiles. Its own comment has the details.
- `matrix.sh` (host): `deploy`, `launch`, `run` (deploy, then `qnx/watchdog.sh`), `collect`
  (into a host folder, never `results/`; then `check_results.py` and `matrix_summary.py`),
  `status`. `make matrix BATCH=<name> [SWEEPS=1] [CONFIGS=...]`, `make matrix-dry`,
  `make matrix-collect BATCH=<name>`; output in `build/matrix/<name>/`.
- `matrix_summary.py`: the time each finished config took, and from a dry run each config's
  estimated full length and the time limit (3 × the longest estimate) per measurement.
