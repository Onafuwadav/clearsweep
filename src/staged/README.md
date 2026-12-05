# staged: the simulated focus stage

A QNX resource manager at `/dev/focus` (moves) and `/dev/focus_sim` (true position), built on
`lib/motion/`. Commands and message layouts: `include/clearsweep.h`. How it works, its options
and every QNX call it makes: the comment at the top of `staged.c`.

```
staged -c <config file> -f <frames folder> [-o <log folder> -r <run-info.txt> -p <ping shm>]
```

## Config keys

Read from the run's config file. Any other `staged.*` or `run.*` key is refused at start, with
its name, and `staged` exits 1. `run.base_seed` and `run.repeat` are required; their sum is the
seed that draws the run's drift rate.

| Key | Default | Meaning | Source |
| --- | --- | --- | --- |
| `staged.speed_um_s` | 10 | top speed; a move asking for 0 gets this; above it is refused | `docs/notes/decisions.md` |
| `staged.accel_um_s2` | 100 | acceleration and deceleration; **0 = no ramp** (full speed from the first step, the firmware default) | decisions.md (100 is ASSUMED; no ramp is the firmware's) |
| `staged.step_um` | 0.05 | one motor step; reported z is rounded to it | decisions.md (confirmed) |
| `staged.backlash_um` | 6.9 | backlash taken up after a reversal | OpenFlexure paper, via `docs/plan.md` |
| `staged.drift_um_s` | 0.001 | size of the drift: the run's rate is drawn evenly between minus and plus this | ASSUMPTION (`lib/motion`) |
| `staged.cmd_delay_ms` | 0 | true motion starts this long after the command (timing knob) | decisions.md: none 0, moderate 10, large 30 (ASSUMED) |
| `staged.xy_delay_ms` | 1000 | how long a move to another tile takes | ASSUMPTION: about one tile pitch (800 to 1000 steps) at the firmware's default 1000 steps/s |

Not keys: base priority 10 (plan), the start position (tile 0, middle of its stack, rounded to a
whole step; ASSUMPTION), the log's size (13,000 rows: 13 moves per AUTOFOCUS call × 1,000 calls).

## Log

One row per move command (MOVE, SWEEP, MOVE_XY) in format `staged-move`
(`docs/results-format.md`), kept in memory and written to `<log folder>/staged-move.csv` only
when `staged` is stopped with SIGTERM or SIGINT. If more than 13,000 rows come, the rest are
counted and `<log folder>/fault-log-staged.csv` gets one `log_rows_dropped` row. Neither file
may exist already. Without `-o`, nothing is written.

The ping count for the closing `# pings:` line is read from `-p`, a shared-memory object whose
first 8 bytes are taken as a `uint64_t` count. That layout is an ASSUMPTION until task 13 builds
`superd`'s counter.

## Test

`tests/qnx/test_staged.c`, run in the guest by `make qnx-test`.
