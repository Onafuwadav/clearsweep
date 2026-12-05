# 10: shared header and the stage server          (branch: m10-staged)

## Needs
m04, m05, m07, m08 and m09 merged.

## Goal
`staged`, the simulated focus stage, as a QNX resource manager built on `lib/motion/`, and the
first version of `include/clearsweep.h` with the stage's commands.

## Read first
- docs/plan.md: "The processes" (table), "`staged` works from a motion plan", "`staged` keeps a
  true and a reported position", "`staged` has two paths", "The current tile lives in `staged`",
  "The camera and the stage do not share a perfect clock", "Every message, in one table" (the
  `staged` rows), "Every tile sits at its real stage height"
- docs/results-format.md (config keys), docs/notes/camera-and-stage.md (speed, acceleration,
  µm per step), docs/notes/decisions.md
- results/bench/checks.txt (what the QNX checks found)

## Build
- `include/clearsweep.h`, first version: the `devctl` command numbers and structs for MOVE, SWEEP,
  GET_POS and MOVE_XY on `/dev/focus`, and POS_AT on `/dev/focus_sim`. Times in nanoseconds as
  64-bit integers from CLOCK_MONOTONIC; z in µm as `double` with the step size stated. A tile is
  identified by its number in the tile list sorted by y, then x; zea/8 and USAF/11 each count as one
  tile, numbered after the blood tiles, zea/8 before USAF/11. Use exactly the numbering in
  `tools/analyse.py` (task 17), including whether it counts from 0 or 1; if they differ, stop and
  ask. Say so in a comment.
- `src/staged/`: a resource manager registering `/dev/focus` (moves; replies with the commanded
  plan or reported z) and `/dev/focus_sim` (true z and tile at time t). Base priority 10, runs at
  its caller's priority. MOVE_XY sets the tile and waits a fixed delay (parameter, ASSUMPTION).
  Reads the tile list from the frames' `index.txt`. Reads its keys from the config file
  (backlash, drift and drift seed, command delay, speed, acceleration, step size, XY delay).
- `tests/test_motion.c`: add a pinned drift test (from the m04 review). For seed 1234567 and
  `drift_um_s` 0.01, if the code turns the first splitmix64 output into a rate as
  `0.01 × (2u − 1)` with `u = (x >> 11) / 2^53`, the hand-worked rate is −0.0029984092 µm/s
  (x = 6457827717110365317, u = 0.3500795420). If the code maps differently, work the value out
  by hand for that mapping instead. Check to 1e-9.
- `lib/motion/`: support "no ramp" (the firmware default: full speed from the first step), chosen
  in the config, with hand-worked tests. Defaults from `docs/notes/decisions.md`: speed 10 µm/s,
  acceleration 100 µm/s², 0.05 µm per step.
- `staged`'s own log rows stay in memory and go to disk only when no request is being answered.
- A QNX test program (run with `make qnx-test`) that sends every command and checks the replies:
  a sweep's commanded plan, reported z rounded to steps, true z lagging by the command delay,
  backlash after a reversal, and tile changes.

## Rules for this task
- This task may change `lib/motion/` for the no-ramp setting.
- This task may create `include/clearsweep.h`. Later tasks add their own sections; changing an
  entry this task creates needs David's approval.
- Who may open which path (secpol, file permissions) is a later task; write the intended access
  in a comment next to each path.

## David decides
- Nothing expected.

## Done when
- [ ] The QNX test program passes in the guest, through `make qnx-test`, and its output is in the handoff.
- [ ] The pinned drift test passes, with its value worked out in a comment.
- [ ] `staged` refuses an unknown config key under `staged.`.
- [ ] `make test` and `make qnx` pass with 0 warnings.
