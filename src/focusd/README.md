# focusd: the focus controller

Takes AUTOFOCUS requests (from `scand`, task 13, or `httpd`) by the name `clearsweep-focusd`,
runs one sweep by the method asked for, and replies with the fitted peak. It drives the stage
through `staged`'s `/dev/focus` and asks `camd`'s `/dev/cam0` for frames; it never sees true z
and never opens `/dev/focus_sim`. Request and reply layouts: `include/clearsweep.h` ("focusd").
How it works, its options and every QNX call it makes: the comment at the top of `focusd.c`.

```
focusd -c <config file> [-s <store name>] [-o <log folder> -r <run-info.txt> -p <ping shm>]
```

It runs at priority 50, SCHED_FIFO, on a fixed-priority channel, so a request from a lower
priority never lowers it. It runs one request at a time; a second request during a sweep gets
BUSY at once. It stops on SIGTERM or SIGINT, between requests.

## Config keys

Read from the run's config file. Any other `focusd.*` or `run.*` key is refused at start, with
its name, and `focusd` exits 1. A value outside its range is refused the same way.

| Key | Default | Range | Meaning | Source |
| --- | --- | --- | --- | --- |
| `focusd.sweep_speed_um_s` | 10 | over 0, up to 1000 | the one speed of every sweep (ClearSweep, Flow B, ramps dropped) | `docs/notes/decisions.md` (one speed) |
| `focusd.takeup_um` | 10 | over 0, up to 1000 | backlash take-up: how far below the start (and below the peak, for the final approach) the stage goes first | plan ("more than the backlash below the start"); ASSUMPTION: 10, more than `staged`'s default 6.9 |
| `focusd.stopgo_step_um` | 0.5 | over 0, up to 100 | Flow C: spacing of the 9 stops | decisions.md (9 images 0.5 µm apart) |
| `focusd.settle_ms` | 50 | 0 to 10000 | Flow C: wait after each stop's arrival before the first frame counts | decisions.md (0.05 s) |
| `focusd.deadline_periods` | 2 | over 0, up to 100 | CAPTURE_LATEST's `TimerTimeout()` deadline, and the age past which a frame is late, in frame periods | plan ("A slow frame is a missed frame": about two periods) |
| `focusd.clock_deadline_ms` | 66.7 | over 0, up to 10000 | GET_CLOCK's deadline, before the period is known | ASSUMPTION: two periods at 30 fps |
| `focusd.pulse_margin_ms` | 1 | 0 to 100 | how long after each frame time the frame timer's pulse comes | plan ("a timer pulse just after each frame time"); ASSUMPTION: 1 ms |
| `focusd.reconnect_max_ms` | 10000 | 0 to 600000 | how long one request keeps trying to reopen `/dev/cam0` after `camd` went away | ASSUMPTION: 10 s |
| `focusd.metric` | `brenner` | `brenner`, `tenengrad`, `laplacian`, `normvar` | the focus metric | decisions.md (the loop uses Brenner); default from `lib/focus`'s `focus_params_default()` |
| `focusd.pin_core0` | on | on, off | on pins `focusd`'s working thread to core 0 at start-up (`ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)`), the core `camd` and `inspectd` are pinned to (task 14) | plan, "`focusd`, `camd` and `inspectd` share one core" |

Not keys: priority 50 (plan), 3 late frames or timeouts in a row abandon a sweep (plan), 9
stops in Flow C (decisions.md), the dark-frame guard and the parabola fit (`lib/focus`'s own
defaults), at most 512 captures per sweep, 4,000 sweep rows and 200,000 frame rows in memory.

For the USAF/11 stop-and-go check, `tests/qnx/test_focusd.c` starts a second `focusd` with
`focusd.stopgo_step_um = 6`, so the 9 stops span USAF's stack (`docs/notes/decisions.md`,
"Stop-and-go step on USAF/11 for the m12 bring-up test only: 6 µm"; blood tiles keep 0.5).

## Requests and replies

A request gives the method (`clearsweep`, `flowb`, `flowb_ramps`, `stopgo`), the centre and the
range. Sweeps run from centre − range/2 to centre + range/2; stop-and-go ignores the range and
stops at centre + (i − 4) × step, i = 0 … 8. A bad request (unknown method, non-finite or huge
numbers, range not over 0 for a sweep) gets the error EINVAL and writes no row.

| Status | When |
| --- | --- |
| `OK` | the fit found a peak inside the range; the stage has made the final approach to it |
| `EDGE` | `lib/focus`'s fit says EDGE: the highest score is on the first or last frame, the scores are too flat, the fitted parabola does not open downwards, or its top lies outside the frames' z |
| `LOW_SIGNAL` | `lib/focus`'s fit says LOW_SIGNAL: too many frames failed the dark-frame guard, or fewer than 3 passed it |
| `CAMERA_FAULT` | `camd` went away during the sweep (ESRCH or EBADF), 3 frames in a row were late or timed out, or `camd` could not be reached or did not answer GET_CLOCK before the sweep (after the reconnect tries) |
| `BUSY` | a request was already running |
| `ERROR` | anything else (`staged` refused a move, `camd` gave another error, the rows would not fit); `err` holds the error number. No row is written for it |

The reply also carries the sweep number (the same as `sweep_id` in the CSVs), the time taken
and the frame counts: captured, used, missed (late + timeouts), late, timeouts.

## CSVs

With `-o`, `focusd` writes `<log folder>/focusd-frame.csv` and `focusd-sweep.csv`
(`docs/results-format.md`) after each reply, never during a sweep. Each time it writes the whole
of both files to a temporary name and renames it over the old one. Neither file may exist
when `focusd` starts. Without `-o`, nothing is written.

- In `focusd-frame`, each capture attempt is one row: `scored`, `late`, `timeout`, `gone`,
  `repeat` (a frame number already seen), `dark` (failed the guard) or `ramp` (Flow B with
  ramps dropped: the frame's timestamp lies in the commanded plan's speed-up or slow-down).
- In `focusd-sweep`, `z_start_um` and `z_end_um` are always the requested range, centre ±
  range/2, for stop-and-go too (decisions.md, "`z_start_um` / `z_end_um` are always the
  requested range"); stop-and-go's stops themselves depend only on the centre and the step.
- The `pings` column is `superd`'s ping counter at the reply minus at the request, read from
  `-p` with the same layout ASSUMPTION as `staged` and `camd` (the first 8 bytes are a
  `uint64_t` count) until task 13.

## Test and measurement

- `tests/qnx/test_focusd.c`, run in the guest by `make qnx-test`. It uses the real frames, so
  run `make deploy-frames` first.
- `make focusd-time` runs the four methods on blood tiles 0 to 9 and writes the stamped CSVs to
  `results/focusd-time/`; `make focusd-time-summary` prints each method's time per tile.
  - Every method starts from the same height. Before each request, `af_client -z` moves the
    stage to the tile and z to the tile's stack middle, and waits until it has arrived. This
    happens outside the timed request (decisions.md, "Time-per-tile runs start every method
    from the same place").
  - Its ping counter is a stand-in, not `superd`'s (task 13). The run's config comment says
    "pings: stand-in, not superd; do not use", and that comment is in the stamp of both files.
    Their `pings` values are not a measurement.
- `tools/qnx/af_client` sends one request by hand:
  `af_client -f <frames folder> -t <tile> -m <method> [-C <centre>] [-R <range>] [-x] [-z]`.
