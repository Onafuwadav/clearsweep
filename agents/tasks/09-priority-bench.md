# 09: priority micro-benchmark and the QNX checks          (branch: m09-priority-bench)

## Needs
m07 and m08 merged.

## Goal
Answer the plan's riskiest question with three small programs before anything is built on it:
does turning priority inheritance off on a server's channel make a high-priority client wait
measurably longer when a middle-priority process is busy? And confirm the QNX behaviours the
design relies on. This code is also the start of the codelab, so keep it small and explained.

## Read first
- docs/plan.md: "Priority follows the work" (Summary), "QNX terms used in this plan",
  "`camd` has one receiving thread", "`inspectd` sits above `camd`'s own priority",
  "`focusd`, `camd` and `inspectd` share one core", "Camera hang" (the `_NTO_CHF_UNBLOCK`
  exception), "QNX behaviour to confirm with the priority micro-benchmark"

## Build
- `bench/server.c`: one receiving thread, base priority 10, does a fixed amount of work per
  request (parameter). A command-line switch creates its channel with `_NTO_CHF_FIXED_PRIORITY`
  (inheritance off) or without it (inheritance on).
- `bench/client.c`: priority 50, `SCHED_FIFO`, sends a request every T = 33.3 ms with a
  `TimerTimeout()` deadline, and records each wait (send to reply) or timeout.
- `bench/hog.c`: priority 20, busy for B ms, then sleeps for S ms, in a loop (parameters), so the
  server has gaps to run in.
- All three pinned to one core with a runmask.
- `bench/run.sh`: runs inheritance on and off, each with at least 1,000 requests, and writes
  stamped CSVs to `results/bench/`. `tools/bench_summary.py` prints median, p95, p99, max wait and
  timeouts for each, read from those CSVs. Make targets: `make bench` and `make bench-summary`.
- `bench/checks/`: one small program per item in "QNX behaviour to confirm with the priority
  micro-benchmark", each printing what it observed. `bench/checks/run.sh` runs them all and
  writes the output, stamped, to `results/bench/checks.txt`.
- `bench/README.md`: what each program does and what each QNX call means, in plain words.

## Rules for this task
- Every QNX call is checked in the SDP documentation and the page named in a comment.
- Report what happened, even if inheritance on and off look the same. Do not tune parameters
  until a difference appears; if you change a parameter, keep the earlier runs and say why.

## David decides
- If on and off show no clear difference: what to change. Stop and report; do not redesign.

## Done when
- [ ] Inheritance on and off each have a stamped CSV of at least 1,000 requests in `results/bench/`.
- [ ] `make bench-summary` prints the statistics for both from those files.
- [ ] Every item in "QNX behaviour to confirm…" has a program and a recorded observation in
      `results/bench/checks.txt`, including the exact error codes a client gets when its server dies.
- [ ] `make test` and `make qnx` pass with 0 warnings.
