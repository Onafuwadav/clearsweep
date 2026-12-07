# inspectd: the stand-in AI load (SYNTHETIC)

`inspectd` is the middle-priority load that measurement 3 needs (docs/plan.md, "`inspectd` sits
above `camd`'s own priority", Flow D). It is **synthetic**: its "inspection" is repeated 3 × 3
box-filter passes over each frame, a set amount of busy computing per frame, not a real AI model
(plan item 40). Every line it prints says so, and measurement 3's config files say so on their
first line, which every CSV's stamp copies.

How it works, its options and every QNX call it makes: the comment at the top of `inspectd.c`.

```
inspectd -c <config file> [-s <store name>] [-o <log folder> -r <run-info.txt> -p <counters name>]
```

- Priority 20, `SCHED_FIFO`: above `camd`'s own 10, below `focusd`'s 50.
- Loops: CAPTURE_LATEST from `camd` (deadline `inspectd.deadline_periods` frame periods), then
  one burst of filter passes on that frame lasting `inspectd.load_t` × T on CLOCK_MONOTONIC,
  then again at once. T comes from `camd`'s GET_CLOCK.
- Reconnects only when `camd` is gone (ESRCH or EBADF): close, reopen with backoff (10 ms,
  doubling up to 1 s), GET_CLOCK again; for ever. A timeout or late frame just asks again.
- Writes `inspectd-burst.csv` (one row per burst: `seq`, `t_start_ns`, `t_end_ns`;
  docs/results-format.md) when it is stopped (SIGTERM or SIGINT), never during a run, and
  prints its longest burst, which must stay well below `superd`'s 2 s ping deadline.
- `tools/run_matrix` starts it after `focusd` when `inspectd.load_t` is above 0, and does not
  start it at all when it is 0 (measurement 3's "no `inspectd`" condition).

## Config keys

Any other `inspectd.*` or `run.*` key is refused at start, with its name.

| Key | Default | Range | Meaning | Source |
| --- | --- | --- | --- | --- |
| `inspectd.load_t` | 1 | 0.25 to 100 | compute per frame, as a multiple of T. 0 means "not started", so `inspectd` refuses it | plan, measurement 3: 0.5, 1, 2 and 4 × T |
| `inspectd.deadline_periods` | 2 | above 0, up to 100 | CAPTURE_LATEST's `TimerTimeout()` deadline, in frame periods | plan: about two frame periods, as `focusd` |
| `inspectd.clock_deadline_ms` | 66.7 | above 0, up to 10000 | GET_CLOCK's deadline, before T is known | as `focusd.clock_deadline_ms` |
| `inspectd.pin_core0` | on | on, off | on pins the working thread to core 0 (`ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)`), the core `focusd` and `camd` are pinned to | plan, "`focusd`, `camd` and `inspectd` share one core" |

Not keys: priority 20 (plan); the burst log's size, 120 × 60 × `INSPECTD_LOG_MAX_MINUTES` rows
(at most 4 bursts per frame period at the smallest load, for the longest time `tools/run_matrix`
gives a config; `tools/test_run_matrix.py` checks the minutes agree). If the log fills anyway,
the rows that did not fit are counted and `inspectd` exits 1 when stopped.

## What a burst's length means

The burst ends when `inspectd.load_t` × T has passed on CLOCK_MONOTONIC since it began (the
clock is read after every filtered row). It is wall time: if `focusd` (priority 50) takes the
core in the middle of a burst, that time counts towards the burst too. So with inheritance on,
a burst holds slightly less computing than `load_t` × T; `inspectd-burst.csv` records what ran.
