# Decisions

The project owner's decisions on questions the plan or a review left open. Builders and Reviewers read this
file; only the project owner changes it.

## Settled
- **Colour copy of the frames (plan item 20): no.** Frames are grey only. A Flow B run with
  OpenFlexure's JPEG-size metric is not planned. (m02)
- **Data differences found while converting: accepted.** The heights lists in each tile's
  `data.json` hold 17–18 and 80–82 entries, not exactly 17 and 81; `image_index` cannot give
  OpenFlexure's scan order, so the optional comparison with it is dropped and snake order stands;
  only the last 9 listed heights have images, and those 9 are the stack. (m02)
- **Numbers in `docs/notes/dataset-layout.md`: accepted.** They describe the input files, not
  results, and were checked against the converter's index. (m02 review)
- **Stage drift is seeded per run**, as the plan's "Repeats" paragraph says: each run draws its
  drift rate from its seed. (m04 review)

- **Converter re-run disk use, about 1.05 GB: accepted.** The old frames are kept until the new
  ones are complete. Not fixed, as the output is correct and re-runs are rare: tile and plane
  counts are not checked, stray archive entries are ignored silently, a clean-up failure after a
  successful swap is reported as a failure. (m02 review)

- **Option 1 is dropped; each blood-tile sweep is centred on its own tile's stack middle.** The
  neighbour check found 93 of 99 neighbouring tiles more than 2 µm apart in focus, more than half
  a 4 µm stack. A quick, unstamped check of better predictors (a plane fit through earlier tiles;
  the tile above plus the last tile's offset) still missed 22 and 12 of 99. Centring on the stack
  middle borrows OpenFlexure's recorded focus; the README says so. Accuracy is judged only on zea.
  (m03 review)
- **µm per step: 0.05, confirmed** (50.06 ± 1.51 nm per step, `docs/notes/camera-and-stage.md`). (m05)
- **T stays 1/30 s.** v3's possible ~21 fps cap is an inference; the dataset's sweeps fit 30. (m05)
- **Acceleration: no ramp (the firmware default), 25 and 100 µm/s².** The last two are assumed;
  claims are made at 100 µm/s². (m05)
- **One sweep speed, 10 µm/s, for every sweep method**, so they differ only in how they assign z.
  OpenFlexure's own 50 µm/s default is noted in the README. (m05)
- **Flow B picks its peak with the same parabola fit as Flow A.** OpenFlexure's own top-frame pick
  is noted in the README. (m05)
- **Flow C: 9 images 0.5 µm apart (the smart stack's stepping), 0.05 s settle**, scored with
  Brenner and the same parabola fit. (m05)
- **`camd`'s and `staged`'s logs stay in memory for the whole run and go to disk only when the
  process is stopped** (by `run_matrix` between configs). Saving at any point inside a scan would
  put disk time inside the next sweep. A `camd` killed by an injected fault loses its frame log but
  writes its `fault_start` row first. (m07 reviews)
- **The `superd` ping count reaches every CSV through a read-only shared-memory counter**, written
  as a closing stamp line after any sweep; no message is added to `focusd`. (m07 review)

- **`results/m1-metrics.csv` is on the checker's exempt list.** It is a synthetic host test with no
  QEMU facts to stamp; its header records the git commit and labels it synthetic. Approved in chat
  when the m06 Builder asked. (m06)
- **Peak fit additions accepted:** frames are added on a side of the best frame that has none above
  the threshold; a fitted peak outside the frames' z range is EDGE; fewer than 3 frames passing the
  dark-frame guard is LOW_SIGNAL. The plan's Flow A step 7 says so. (m06 review)

- **The focus metrics: Brenner, Tenengrad, normalised variance, OpenFlexure's Laplacian and JPEG
  size.** This changes the handover's table, which had threshold pixel count and JPEG size in
  place of the Laplacian. The Laplacian is OpenFlexure's own stop-and-go metric (paper p. 5,
  eq. 1: squared and averaged, no mean subtracted); the handover dropped it for false peaks at
  full resolution, but the paper finds it works at 832 × 624, the size of every ClearSweep frame.
  Threshold pixel count is left out because it needs a brightness threshold set per sample.
  Vollath F4 (built in m06, in no agreed list) is removed. `lib/focus` holds the four C metrics
  (task 16). JPEG size is computed only in measurement 6, on the host from the grey frames, and
  labelled as an approximation of OpenFlexure's colour hardware encoder; it has no C version and
  no QNX timing. This is a different use from the Flow B run dropped at m02, which stays dropped.
  The loop still uses only Brenner. (m06 follow-up)
- **`qemu_args` in `run-info.txt` writes the home folder as `~`.** This keeps the username and
  home path out of a public repo. Every other character is QEMU's command line exactly as run;
  `docs/results-format.md`'s "full command line" is read with this exception. (m08 review)
- **QEMU's built-in (user-mode) networking, not bridge networking.** It needs no `sudo`, and only
  this computer can reach the guest. `httpd`'s port will be forwarded the same way as SSH. (m08)
- **The loop's metric is chosen by the offline test, before `focusd` is built, by this rule
  (fixed before any result exists).** Another C metric (Tenengrad, normalised variance or
  OpenFlexure's Laplacian) replaces Brenner only if it beats Brenner on all three:
  1. closer to the by-eye pick on more of the 20 stacks than Brenner is (ties count for
     Brenner);
  2. fooled by the near-black, dimmed or noisy frames no more often than Brenner;
  3. host time per frame at most 3 × Brenner's.
  Otherwise Brenner stays. JPEG size cannot win (no C version). If more than one metric passes,
  the one closer on more stacks wins. The QNX timing in measurement 6's later half is reported
  only. (Task 19 applies the rule; the result is recorded here.)
- **Reference focus for the analysis:** zea/8 and USAF/11 use the by-eye pick. Blood tiles use
  the consensus of the four C metrics: the median of their sharpest-plane z values, rounded to
  the nearest plane (the lower plane on a tie). Neither depends on the loop's own metric. Task 19
  writes the table (`results/reference-focus.csv`); task 17 reads it. Task 19's files
  under `results/` go on the checker's exempt list, like `m1-metrics.csv`. This approval covers
  adding their names to the exempt-list sentence in `docs/results-format.md`. (m19 review)
- **Timing knobs** (`camd.ts_offset_ms` / `camd.ts_jitter_ms` / `staged.cmd_delay_ms`): none
  0 / 0 / 0; moderate 10 / ±2 / 10; large 30 / ±5 / 30. Jitter is uniform within ± that size,
  seeded. All are ASSUMPTIONS with no source. At 10 µm/s, moderate shifts z by about 0.2 µm and
  large by about 0.6 µm, so a blood-tile sweep's end frames stay inside the 4 µm stack.
  Measurements 2, 3 and 5 run at moderate; measurement 4 runs all three.
- **Priority inheritance shows a clear difference** in the micro-benchmark (`results/bench/`), so
  the plan's centrepiece stands; `make bench-summary` gives the numbers. (m09)
- **`open()` on `/dev/cam0` is bounded by `superd`, not by `TimerTimeout()`.** The check showed
  the deadline is used up by `open()`'s first kernel call (the path lookup). Accepted, not worked
  around: the bound is ping interval + ping deadline + restart, `open()` never happens mid-sweep,
  and the plan and README say so. Tasks 11 to 14 still set `TimerTimeout()` before every other
  message to `camd`. (m09 review)
- **The micro-benchmark's inheritance switch is a config key (`bench.inheritance`)**, not a
  command-line flag, because the config is copied into every CSV's stamp. (m09)
- **`bench-request` gets a `server_prio` column** (the priority the server reports it ran at), so
  the evidence that inheritance happened is in the results files, not only in a console log.
  Approved change to `docs/results-format.md` and `lib/stamp`; `results/bench/` is rerun. (m09
  review)
- **A claim needs exactly 3 repeats per condition (5 runs per fault kind for measurement 5).**
  Fewer or more is refused, so no subset can be picked after the fact. Two files with the same
  config and seed (a rerun) are refused and named, not counted twice. (m17)
- **Analysis rules (m17 reviews):**
  - m4 claims are made at 100 µm/s² and the moderate timing setting (10 / ±2 / 10), checked
    against these values, not inferred.
  - m2 time to focus counts every sweep, including EDGE and fault sweeps; the claim text gives
    each side's count of sweeps that did not end OK.
  - m3 "cost with inheritance on", per load level: the median over the 3 repeats of (p95 wait
    with inheritance on − p95 wait with no `inspectd`).
  - m4 z-error claim: the p95 of the total absolute per-frame z error, named in the claim line;
    shift and remainder are reported separately.
  - m4 out-of-stack frames: kept in per-frame z error (it is about position, not the image);
    sweeps containing one are dropped from peak error, and the number dropped is reported.
  - m3 out-of-stack frames: as for m4, sweeps containing one stay in the wait, missed-frame and
    ping statistics (they are about timing, not the image) and are dropped only from peak error,
    with the number dropped shown in the m3 table. (m17 fix 1 review)
  - Statistics are given per repeat and per condition (all repeats pooled).
  - `make analysis-test` writes to its own folder, `build/analysis-test/out/`, so test tables can
    never sit beside real ones in `build/analysis/`.
- **Every `TimerTimeout()` return value is checked.** On -1 the caller reports `errno` and treats
  the request as an error; it never sends without a deadline. This applies to tasks 11 to 14 and
  the codelab, which also fixes `bench/`'s unchecked calls. (m09 review)
- **`make m6-check` and the rule's time test:** the check recomputes the rule from the timings
  stored in the committed `m6-rule.md` and compares everything else exactly, so a slower or busier
  machine cannot fail the check. The loop metric is the one recorded here from the
  committed `m6-rule.md`, not from any rerun. (m19 review)
- **The loop's metric is Brenner**, by the rule, from the committed `results/m6-rule.md`
  (commit 12e3d58, picks file bc450e0): no other C metric passed all three tests. Tenengrad
  passed tests 2 and 3 but was closer to the by-eye pick on 0 stacks (ties count for Brenner);
  OpenFlexure's Laplacian and normalised variance failed tests 1 and 2. Task 12 uses Brenner.
- **Dark-frame guard and peak-fit defaults stand.** On every real plane (1,020) the guard
  rejected none; Brenner's fit gave OK on all 20 stacks. The one flagged pair (OpenFlexure's
  Laplacian, EDGE on USAF/11) is not the loop's metric and is reported as measured. No
  `focus_params` default changes before task 12.
- **By-eye picks: whole frame.** On most blood tiles the centre is sharpest about one plane
  below the edges (field curvature or tilt); the pick is the plane with the most of the frame in
  focus, noted per tile. The README says the reference is one observer's whole-frame judgement.
- **Citations (m18 review):**
  - Qiu et al. 2013 is NOT CHECKABLE (abstract only) for "Brenner recommended for blood
    scanning", and its abstract points the other way (Brenner best for bone marrow, threshold
    pixel counting for blood). The README does not cite Qiu for Brenner on blood.
  - Claims that m18 did not re-check go once under a heading "Not checked in m18" in
    `docs/notes/citations.md`. That is accepted as a fourth status; none of them may be cited in
    the README until checked.
  - The plan's paragraph on merge request !106 is corrected: the frame rate is paraphrased, and
    the 832 × 624 resolution is cited to `camera/pi.py` at v2.11.0.
- **`camd`'s in-memory log size comes from `run_matrix`'s per-config time limit** (task 14), not
  the 30-minute ASSUMPTION in `src/camd/camd.c`. (m11 review)
- **Stop-and-go step on USAF/11 for the m12 bring-up test only: 6 µm** (`focusd.stopgo_step_um`),
  so the nine stops span the 47.5 µm stack. Every measurement keeps the decided 0.5 µm step on
  blood tiles; stop-and-go is not run on USAF or zea in any measurement. (m12)
- **Time-per-tile runs start every method from the same place:** before each timed request the
  stage is moved, outside the timing, to the tile's stack middle, so no method's time includes
  another method's leftover height. In measurement 2 each config scans with one method only, so
  each method starts every tile from its own previous peak, as a real scan would. (m12 review)
- **A stand-in that is not a measurement is labelled in the stamp.** A run without the real
  `superd` ping counter says so in its config comment, and its `pings` values are not used. (m12
  review)
- **`z_start_um` / `z_end_um` are always the requested range**, for stop-and-go too, as
  `docs/results-format.md` defines them. (m12 review)
- **`camd`'s `dispatch_failed` event is approved** as a row in `docs/results-format.md`: it is the
  fault row the m11 review asked for when `dispatch_block` fails. (m13)
- **`superd` has a third helper thread** that turns SIGTERM/SIGINT into a message to its loop; the
  plan's wording is updated. Nothing is handled in a signal handler. (m13 review)
- **Core files are off for `camd`.** A crash fault otherwise writes a 538 MB core file each time
  (measurement 5 alone has 5 crash runs, more than the free disk can take over a night of runs)
  and delays `superd` learning of the death by about 2 s, which would measure disk writing, not
  recovery. The README states that core files are off for `camd`. (m13)
- **Two error paths are correct on reading only:** `superd`'s timer on its ping thread's `open()`
  and `camd`'s `dispatch_block` failure path. The README must not say they were tested. (m13
  review)
- **Any client can arm a FAULT on `/dev/cam0`.** With secpol dropped, this stays as a README limit
  ("fault injection is not restricted to `csctl`; a real system would restrict it"). `superd`'s
  `ping_wait_max` race is accepted: the value is logged only and used in no claim. (m13 review)
- **Drift tracking (m24):** each tile's sweep is centred on its stack middle plus an offset
  carried from the last OK tile (its fitted peak minus its stack middle), so the window follows
  the stage's drift as a real scanner's would. The offset starts at 0. It is reset to 0:
  - after any result that is not OK;
  - when `scand` starts or resumes;
  - when its size would exceed half the stack range (logged as `offset_reset`).
  
  A fault repeat or an EDGE retry keeps the tile's starting offset. All three methods get the
  same centre, so the comparison stays fair. `scand-tile` gains a `centre_offset_um` column; this
  is an approved change to `docs/results-format.md`.
- **Out-of-stack tolerance (m24):** a frame counts as out of stack only if its true z lies more
  than half the stack's plane spacing beyond the first or last plane. Up to that point, the edge
  plane is the nearest recorded plane, so the image shown is exactly right. Drift, timing knobs
  and sweep ranges are not changed.
- **`secpol` and `httpd` with the dashboard are back in scope** (tasks 22 and 23), built in the
  daytime between measurement runs, never during a timed run.
- **Drift tracking subtracts the scan's baseline (m24 follow-up).** The carried offset is the
  last OK tile's (peak minus stack middle) minus the first OK tile's (peak minus stack middle) in
  the same scan. So it tracks only how far focus has moved since the scan began, not each tile's
  fixed focus position relative to its stack, which made the window overshoot. The reset rules are
  unchanged; after a reset the next OK tile sets a new baseline.
- **The measurement drift is `staged`'s default, 0.001 µm/s** (the size of each run's seeded
  rate). It is an ASSUMPTION with no source, like the other stage values. The scan test's
  0.01 µm/s with seed 10 is a labelled stress test, not the measurement value; task 24's wording
  calling 0.01 "the measurement value" was wrong.
- **Tracking stays on** unless, at the measurement drift, it gives more sweeps with an
  out-of-stack frame than tracking off. Either way the counts are reported, not tuned.
- **`offset_reset` is approved as a fault-log event** in `docs/results-format.md`.

- **Repo tidy (m20):** `LICENSE` keeps the copyright holder's name, as the MIT licence needs.
  The empty `codelab/`, `dashboard/` and `secpol/` folders stay removed; their tasks create them.
  Results files that still carry a name or path are regenerated by reruns, never edited.
- **README citations:** Costa is dropped. Brenner is described in plain words with no citation.
  Normalised variance is unchanged and described as variance divided by mean; Sun et al. is cited
  for it only if the citation check confirms that source.
- **Agent files live outside the repo** in a private folder: prompts, tasks, handoffs, reviews,
  overseer scripts and the rules file. The public repo holds only the project.

- **Stopped scans are an m3 result.** In the first measurement batch, every repeat of m3 at
  4 x T load with inheritance off stopped early at `scand`'s camera-fault limit. The faults were
  `focusd`'s frame-clock deadline running out while `camd` was alive but starved: `superd` made
  no restarts and `camd` exited normally. The same load with inheritance on completed.
  - The stopped runs are kept as data, from the guest's `failed/` folder, and reported by script:
    how far each scan got, which faults stopped it, and `superd`'s ping waits. They are not rerun.
  - The fault limit, the immediate retries and the deadline are unchanged; changing them after
    seeing the data would be tuning.
  - The analysis counts a stopped scan as a result of its config, never drops it, and says
    plainly when the retries used up the limit before `superd`'s hang detection could act.

- **Live dashboard with a stats ring.** `focusd` writes each frame and sweep end into a shared
  memory ring that `httpd` reads without ever blocking it; the dashboard draws the focus curve
  live. `include/clearsweep.h` gains the ring's layout. The extra time per frame is measured and
  reported.
- **Secpol is built in full, on a separate guest.** Policy completed in open mode from what
  `secpolgenerate` records, then run in secure mode; the measurement guest is never rebuilt.
  How `/dev/focus_sim` is limited to `camd` is chosen from the QNX docs and approved before it is
  coded.
- **Measurements are rerun on the final code.** After `httpd` and secpol are merged, measurements
  2 to 5 and the host reruns are run again, so the submitted code is the code the results came
  from. The first batch stays as a backup until the rerun passes its checks.

## Open
- None.
