# 14: AI load, core pinning and the unattended run matrix          (branch: m14-inspectd-runs)

## Needs
m09 and m13 merged.

## Goal
`inspectd` (the stand-in AI load), the switches that measurement 3 flips, and the scripts that
run every measurement condition overnight without anyone watching.

## Read first
- docs/plan.md: "`inspectd` sits above `camd`'s own priority", "`focusd`, `camd` and `inspectd`
  share one core", "Flow D", "Measurements" (all of it, especially "Repeats", "Runs are
  unattended", "One stuck run cannot waste a night", "Guest setup for every run")
- docs/results-format.md, docs/notes/decisions.md, results/bench/ (the micro-benchmark's result)

## Build
- `src/inspectd/`: priority 20; loops CAPTURE_LATEST from `camd` (with deadlines and the reconnect
  rule), then repeated filtering passes over the frame for a configured multiple of T (0.5, 1, 2
  or 4). Labelled synthetic in its output. Logs its longest burst.
- Config switches: inheritance on or off on `camd`'s channel (`_NTO_CHF_FIXED_PRIORITY`), and the
  runmask pinning `focusd`, `camd` and `inspectd` to core 0.
- `tools/make_configs.py`: writes one config per condition for measurements 2 to 5 into
  `configs/`, with the repeats' seeds, exactly as the "Measurements" table lists them.
  Make target: `make configs`. Accelerations, speed, settle time and the timing-knob values come
  from `docs/notes/decisions.md`. Every config's first line is `# mN: <condition>` (N = the
  measurement), and every key that names its condition is written out in full, never left to a
  default, because `tools/analyse.py` (task 17) reads both.
- `tools/run_matrix`: a shell script run in the guest. Before each config, check every key in the
  whole file is known, so a typo under a process that is not started still fails. For each config: restart all processes,
  run the sweeps or scan, stamp and collect the CSVs; kill and log a config that runs past its
  time limit; skip configs that already have stamped CSVs; print a progress line on the serial
  console after each sweep.
- `qnx/watchdog.sh`: on the host, restarts the guest if the serial console shows no new line for
  10 minutes.

## Rules for this task
- This task may change `src/camd/` (the inheritance switch only) and each process's start-up (the
  runmask only).
- No measurement runs yet beyond the dry run; the real runs are started by David.

## David decides
- If the full-stack on-vs-off run does not show the micro-benchmark's difference: what to change.

## Done when
- [ ] `make configs` writes the configs for measurements 2 to 5, and their count matches
      the plan's table.
- [ ] A dry run with one sweep per config gets through every config, and its time per config is
      reported.
- [ ] One full-stack run at load 2× T with inheritance on and off, and its summary, are in the handoff.
- [ ] Killing QEMU during the dry run: the watchdog restarts it and `run_matrix` skips finished configs.
- [ ] `make test` and `make qnx` pass with 0 warnings.
