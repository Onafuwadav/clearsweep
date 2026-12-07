# camd: the simulated camera

A QNX resource manager at `/dev/cam0` that hands out frames from the shared-memory frame store
`superd` builds (`src/superd/`). It runs a frame clock, asks `staged` where the stage truly was
at each frame's exposure time, and replies with the slot of the nearest plane, never with z.
Commands and message layouts: `include/clearsweep.h` ("The frame store" and "camd"). How it
works, its options and every QNX call it makes: the comment at the top of `camd.c`.

```
camd -c <config file> [-s <store name>] [-o <log folder> -r <run-info.txt> -p <ping shm>]
```

`camd` refuses to start unless the store exists, has its ready flag set and passes
`lib/store`'s `store_check()`, and unless `staged`'s `/dev/focus_sim` can be opened. It maps the
store read-only, so killing it never harms the store; a new `camd` maps the same store again.

## Config keys

Read from the run's config file. Any other `camd.*` or `run.*` key is refused at start, with its
name, and `camd` exits 1. `run.base_seed` and `run.repeat` are required; their sum is the seed
for the timestamp jitter.

| Key | Default | Range | Meaning | Source |
| --- | --- | --- | --- | --- |
| `camd.fps` | 30 | 1 to 1000 | frame rate; the period T is 10⁹ / fps ns, rounded to the nearest ns | `docs/notes/decisions.md` ("T stays 1/30 s") |
| `camd.ts_offset_ms` | 0 | -1000 to 1000 | fixed amount added to every frame's camera timestamp | decisions.md, timing knobs (ASSUMED: none 0, moderate 10, large 30) |
| `camd.ts_jitter_ms` | 0 | 0 to 1000 | each timestamp also gets a jitter drawn evenly within ± this, from the seed and the frame number only | decisions.md, timing knobs (ASSUMED: none 0, moderate ±2, large ±5) |
| `camd.inheritance` | on | on, off | off creates `camd`'s channel with `_NTO_CHF_FIXED_PRIORITY`, so `camd` stays at its own priority 10 whoever it serves; on keeps QNX's priority inheritance | plan, Flow D; measurement 3 |
| `camd.pin_core0` | on | on, off | on pins `camd`'s receiving thread to core 0 at start-up (`ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)`), the core `focusd` and `inspectd` are pinned to | plan, "`focusd`, `camd` and `inspectd` share one core" |

Not keys: base priority 10 (plan), t0 (the moment `camd` started), the log's size (172,800
rows: 3 rows per frame period at 30 fps for `LOG_MAX_MINUTES` = 32 minutes, the longest time
limit `tools/run_matrix` gives a config; `tools/test_run_matrix.py` checks they agree), at most
32 connections open at once.

Because the jitter depends only on (seed, frame number), two clients asking for the same frame
get the same timestamp, and a run can be repeated exactly.

## Replies

- `GET_CLOCK`: t0 and T.
- `CAPTURE_LATEST`: frame number k = floor((now − t0) / T) when the request arrived, camera
  timestamp (t_k + offset + jitter), age (camd's clock just before the reply − t_k), this
  connection's missed count (frames skipped since its previous capture), and the store slot.
  Errors: `EINVAL` for a bad client number or non-zero padding, `ENODATA` when the stage is on
  a tile that has no stack in the store, and `staged`'s own error if POS_AT fails.
- `PING`: answered at once (`superd`'s liveness check).
- `FAULT` (task 13; sent by `csctl fault`): arms one injected fault, `struct cs_fault_in`. It
  fires on `focusd`'s n-th capture (`after_captures`) on the armed tile (or on any tile), so it
  lands mid-sweep, while `camd` holds `focusd`'s request:
  - `crash`: `camd` calls `abort()` (the process dies at once, as a real crash would);
  - `hang_before`: `camd` answers that capture, then sleeps for the hang length before it
    receives again, so the next request waits unreceived;
  - `hang_holding`: `camd` sleeps for the hang length while holding that capture, unanswered.
  A hang lasts 1 ms to 1 h; after it `camd` carries on, unless `superd` has killed it first
  (it does once a ping misses its 2 s deadline). Errors: `EINVAL` for an unknown kind, a hang
  length on a crash or outside the range, `after_captures` below 1, or non-zero padding. A
  restarted `camd` has no fault armed, so one FAULT gives one fault.

Outside a tile's stack the nearest edge plane is served; the out-of-stack flag goes only into
`camd`'s log.

## Log

One row per frame handed out, in format `camd-frame` (`docs/results-format.md`), kept in memory
and written only when `camd` is stopped with SIGTERM or SIGINT, to a new file
`<log folder>/camd-frame-<t0 ns>.csv`. Each start has its own t0, so a restarted `camd` never
reopens an old file. If more rows come than fit, the rest are counted and
`<log folder>/fault-log-camd-<t0 ns>.csv` gets one `log_rows_dropped` row. Without `-o`,
nothing is written. A `camd` killed with SIGKILL writes nothing.

The fault log `<log folder>/fault-log-camd-<t0 ns>.csv` (format `fault-log`) is made only when
there is something to say:
- `fault_start` (detail: the fault's kind): written to disk at once, before the crash or the
  hang begins, so it survives both;
- `dispatch_failed` (detail: the error name, for example `EFAULT`): waiting for the next
  message failed with an error other than an interruption (m11 review). `camd` then leaves its
  loop the normal way, writes its frame log and this row, and exits 1;
- `log_rows_dropped` (value: the count), as above.

`camd` sets its core-file size limit to 0 (`setrlimit(RLIMIT_CORE)`), so a `crash` fault never
makes the system write a core file. Otherwise the guest's dumper writes one of over 500 MB (it
includes the mapped frame store) to `/data`, and `superd` learns of the death about 2 s late.

The ping count for the closing `# pings:` line is read from `-p`: `superd`'s counters
(`include/clearsweep.h`, "superd"), whose first 8 bytes are the ping count.

## Test

`tests/qnx/test_camd.c`, run in the guest by `make qnx-test`. It writes its own small frames
folder, so it does not need the real frames in the guest. FAULT is tested by
`tests/qnx/test_superd.c` (`make qnx-test`) and, on whole scans, by `make scan-test`.
