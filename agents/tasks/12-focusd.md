# 12: the focus controller          (branch: m12-focusd)

## Needs
m05, m06, m11 and m19 merged, and the loop's metric recorded in `docs/notes/decisions.md`.

## Goal
`focusd`, the focus controller, with all four methods: ClearSweep (Flow A), the OpenFlexure-style
sweep (Flow B), Flow B with ramps dropped, and stop-and-go (Flow C).

## Read first
- docs/plan.md: "`focusd` uses a fixed-priority channel", "`focusd` takes one request at a time",
  "`focusd` learns the frame clock from `camd`", "Every call to `camd` has a deadline",
  "A slow frame is a missed frame, not a camera fault", "Every process uses one clock",
  "`focusd` never touches the disk or the network mid-sweep", "Clients reconnect only when `camd`
  is gone", "Flow A", "Flow B", "Flow C", "Backlash is taken up before every sweep",
  "Camera crash", "Camera hang"
- docs/notes/flowb-method.md, docs/notes/stop-and-go.md, docs/notes/decisions.md,
  docs/results-format.md, results/bench/checks.txt

## Build
- `src/focusd/`: priority 50 `SCHED_FIFO`, registered with `name_attach()`, channel created with
  `_NTO_CHF_FIXED_PRIORITY`. One request at a time; a second gets BUSY at once.
  - Before every sweep, in all methods: the backlash take-up move, with no frames scored.
  - Flow A: SWEEP to `staged`, GET_CLOCK to `camd`, a timer pulse just after each frame time;
    drain extra pulses; skip frame numbers already seen; z from the camera timestamp and the
    commanded plan; lateness from the frame's age; stop on a server-gone error or 3 late frames
    in a row; dark-frame guard, the loop's metric (as recorded in `docs/notes/decisions.md`; a config key, default from `focus_params`) and peak fit from `lib/focus/`; final approach
    from below.
  - Every sweep method uses one speed, 10 µm/s, and the sweep centre and range given in the request.
  - Flow B and ramps-dropped: z as `docs/notes/flowb-method.md` describes, with the same camera
    timestamps; the peak is picked with the same parabola fit as Flow A.
  - Flow C: 9 images 0.5 µm apart around the sweep centre, a 0.05 s settle, the loop's metric and the
    same parabola fit (`docs/notes/decisions.md`); settle time and spacing stay config keys.
  - Reply: peak z, frames used, frames missed, timeouts, late frames, time taken, status.
  - Per-frame and per-sweep records kept in memory during the sweep; CSVs written after it, in
    the formats in `docs/results-format.md`.
- Add `focusd`'s request and reply structs to `include/clearsweep.h`.
- A QNX test program that asks `focusd` for each method on USAF/11 and on one blood tile, and
  checks the status and that the peak lies within one plane of the stack's reference focus
  (`results/reference-focus.csv`).
- Measure the time per tile for each method and write it, stamped, to `results/`.

## Rules for this task
- Do not read OpenFlexure's code. Flow B is written only from `docs/notes/flowb-method.md`.
- This task may add sections to `include/clearsweep.h`; it may not change other tasks' entries.

## David decides
- If `focus_params`' default metric differs from the one recorded in `decisions.md`, stop and ask.
- If the notes leave a choice open that changes a method's behaviour, ask; otherwise use the
  note's stated assumption.

## Done when
- [ ] All four methods return OK on USAF/11 and on one blood tile in the guest, with each peak
      within one plane of the stack's reference focus.
- [ ] A second request during a sweep gets BUSY.
- [ ] Killing `camd` mid-sweep gives CAMERA_FAULT, not a hang or a crash.
- [ ] Time per tile for each method is in a stamped file under `results/`.
- [ ] `make test` and `make qnx` pass with 0 warnings.
