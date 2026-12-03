# 11: frame store and the camera server          (branch: m11-camd)

## Needs
m02 and m10 merged.

## Goal
`camd`, the simulated camera, serving frames from a shared-memory frame store that `superd`
builds, with the frame clock, the timing knobs and per-client missed-frame counts.

## Read first
- docs/plan.md: "`camd` runs a frame clock and knows nothing about position", "The camera and
  the stage do not share a perfect clock", "Frames sit in shared memory, built once by `superd`",
  "`camd` has one receiving thread", "`camd` counts missed frames per client", "Every message,
  in one table" (the `camd` rows), "What a sweep sees outside a tile's stack", "Flow E"
- docs/results-format.md, results/bench/checks.txt, docs/notes/decisions.md

## Build
- `src/superd/`, loader part only: read `stacks.conf`, load those stacks' frames (from the
  frames folder copied into the guest's data area) into a named shared-memory object with the
  header the plan describes (magic number, format version, frame count and size, ready flag set
  last), plus each frame's stack, tile and z from `index.txt`, then start `camd` with `posix_spawn()`. Supervision is task 13.
- `src/camd/`: a resource manager at `/dev/cam0`, one receiving thread, base priority 10.
  - Frame clock t_k = t_0 + k × T, with T = 1/30 s from the config.
  - GET_CLOCK replies t_0 and T. CAPTURE_LATEST asks `staged` (POS_AT on `/dev/focus_sim`) for
    true z and tile at t_k, picks the nearest plane in that tile's stack, and replies with frame
    number, camera timestamp (t_k plus the offset and seeded jitter from the config), age when
    handled, missed count for this client, and slot. No z in the reply.
  - Outside the stack: the nearest edge plane is served, and the out-of-stack flag goes only into
    `camd`'s own log.
  - Missed counts are kept per open connection.
  - PING (replies at once) for task 13.
  - Log rows stay in memory and go to disk only when no request is being answered; each `camd`
    start writes a new log file, never reopening an old one.
- Add `camd`'s commands and structs to `include/clearsweep.h`.
- `deploy` support: a script that copies the frames folder and `stacks.conf` into the guest's
  data area once.
- A QNX test program that maps the store read-only, checks the header, and requests frames
  while `staged` sweeps: frame numbers rise, a request after a pause reports the right missed
  count, timestamps show the configured jitter, and slots point at the right planes.

## Rules for this task
- This task may add sections to `include/clearsweep.h`; it may not change `staged`'s entries.
- `camd` never writes the store; the store is mapped read-only everywhere except in the loader.

## David decides
- Nothing expected.

## Done when
- [ ] The QNX test program passes in the guest and its output is in the handoff.
- [ ] With jitter and offset at zero, the test shows timestamps exactly at t_k.
- [ ] Killing `camd` and starting it again leaves the store intact and usable (checked by the test).
- [ ] `make test` and `make qnx` pass with 0 warnings.
