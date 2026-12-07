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

Not keys: base priority 10 (plan), t0 (the moment `camd` started), the log's size (162,000
rows: 3 rows per frame period at 30 fps for 30 minutes; ASSUMPTION until task 14 sets the time
limit per config), at most 32 connections open at once. Turning priority inheritance off for
measurement 3 is task 14.

Because the jitter depends only on (seed, frame number), two clients asking for the same frame
get the same timestamp, and a run can be repeated exactly.

## Replies

- `GET_CLOCK`: t0 and T.
- `CAPTURE_LATEST`: frame number k = floor((now − t0) / T) when the request arrived, camera
  timestamp (t_k + offset + jitter), age (camd's clock just before the reply − t_k), this
  connection's missed count (frames skipped since its previous capture), and the store slot.
  Errors: `EINVAL` for a bad client number or non-zero padding, `ENODATA` when the stage is on
  a tile that has no stack in the store, and `staged`'s own error if POS_AT fails.
- `PING`: answered at once.

Outside a tile's stack the nearest edge plane is served; the out-of-stack flag goes only into
`camd`'s log.

## Log

One row per frame handed out, in format `camd-frame` (`docs/results-format.md`), kept in memory
and written only when `camd` is stopped with SIGTERM or SIGINT, to a new file
`<log folder>/camd-frame-<t0 ns>.csv`. Each start has its own t0, so a restarted `camd` never
reopens an old file. If more rows come than fit, the rest are counted and
`<log folder>/fault-log-camd-<t0 ns>.csv` gets one `log_rows_dropped` row. Without `-o`,
nothing is written. A `camd` killed with SIGKILL writes nothing.

The ping count for the closing `# pings:` line is read from `-p` with the same layout
ASSUMPTION as `staged` (the first 8 bytes are a `uint64_t` count) until task 13.

## Test

`tests/qnx/test_camd.c`, run in the guest by `make qnx-test`. It writes its own small frames
folder, so it does not need the real frames in the guest.
