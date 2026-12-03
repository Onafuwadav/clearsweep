# 13: scan runner, supervisor and fault injection          (branch: m13-scand-superd)

## Needs
m03 merged and David's option 1 decision recorded; m12 merged.

## Goal
The crash-safe scan: `scand` runs tiles and resumes after faults, `superd` restarts the camera,
and `csctl` starts scans and injects faults for measurement 5 and the demo.

## Read first
- docs/plan.md: "`scand` saves progress atomically", "`superd` is `camd`'s parent", "`superd` has
  one loop and two helper threads", "`superd`'s ping deadline is longer than any AI burst",
  "When things fail" (all of it), "`scand` scans in snake order", "EDGE means something different
  on a blood tile", "Measurements" (row 5)
- results/neighbour_check.md, docs/notes/decisions.md (David's decision on option 1),
  docs/results-format.md

## Build
- `src/scand/`: priority 30. Tiles in snake order; first tile from its stack's middle plane, then
  each sweep centred on the last tile's peak in absolute z. Calls `focusd` for each tile. Saves
  progress after every tile (temporary file, `fsync()`, rename) on the guest's data area, and
  resumes from it after a restart. On CAMERA_FAULT: WAIT_CAMERA_OK to `superd`, then repeat the
  tile. On EDGE: flag at once on a blood tile; on zea or USAF widen by half each side and retry
  once. Writes the per-tile CSV and the fault log.
- `src/superd/`, supervision: priority 60; a `waitid()` thread turns child exits into pulses; a
  ping thread pings `camd` every 500 ms with a 2 s deadline and reports misses as pulses; one
  receive loop handles them and WAIT_CAMERA_OK (always after a fresh ping). Kills and restarts a
  hung `camd`. Counts restarts and pings, and makes the ping count available for the CSVs as
  `docs/results-format.md` says. Logs the longest ping wait.
- `src/csctl/`: start a scan (tiles, method, config), `status`, and `fault crash`,
  `fault hang N before` and `fault hang N holding`, armable for a given tile. Add FAULT to
  `camd` (crash = `abort()`; the two hang kinds as the plan describes).
- Add the new commands and structs to `include/clearsweep.h`.
- Last, and first to drop if time is short: a test of EDGE's widen-and-retry on zea against
  blurred synthetic planes beyond the stack, labelled synthetic, never feeding a measurement.

## Rules for this task
- If `docs/notes/decisions.md` does not record David's decision on option 1, or records that it
  fails, stop and ask before building the scan order.
- This task may add sections to `include/clearsweep.h` and change `src/camd/` and `src/superd/`
  for FAULT and supervision only.

## David decides
- Whether option 1 holds (from the neighbour check), if not already recorded.

## Done when
- [ ] On a 20-tile blood scan in the guest: a crash, a hang before receive and a hang while holding
      a request, each at tile 10, finish with 0 lost tiles and exactly 1 fault repeat each.
- [ ] Killing `scand` mid-scan and starting it again resumes at the first unfinished tile.
- [ ] The fault log shows fault time, camera-back time and resume time for each fault.
- [ ] `make test` and `make qnx` pass with 0 warnings.
