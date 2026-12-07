# scand: the scan runner

Runs one scan: the tiles of one stack in snake order, one AUTOFOCUS call to `focusd` per tile,
progress saved after every tile so that a killed `scand` resumes where it stopped, and the
camera fault handled by waiting for `superd` and repeating the tile. How it works, its options
and every QNX call it makes: the comment at the top of `scand.c`. The scan order, the decision
after each reply and the progress file: `lib/scan/scan.h`.

```
scand -c <config file> -f <frames folder> -P <progress file>
      [-o <log folder> -r <run-info.txt> -p <counters name>] [-N <tiles>]
```

`-N <tiles>` stops the scan by itself once that many scan positions have been finished (done or
flagged) in this run, the same way as a stop by SIGTERM: progress saved, exit code 0, and the
next start resumes at the next position. `tools/run_matrix`'s dry run uses it.

Usually started by `csctl start` (`src/csctl/`). `staged`, `focusd` and `superd` must be
running (start order: `src/superd/README.md`).

## Config keys

| Key | Default | Meaning |
| --- | --- | --- |
| `scand.method` | `clearsweep` | the method `focusd` uses: `clearsweep`, `flowb`, `flowb_ramps` or `stopgo` |
| `scand.tiles` | 100 | how many tiles to scan, the first ones in snake order |
| `scand.stack` | `tile_example` | the stack whose tiles are scanned: `tile_example` (blood), `zea/8` or `USAF/11` |
| `scand.drift_tracking` | `off` | `on`: each sweep is centred on its stack middle plus the drift-tracking offset (below); `off`: on the stack middle alone. Off by default: at the measurement drift (staged's default 0.001 µm/s) task 24's scan test found 4 of 20 sweeps with an out-of-stack frame with tracking on, 0 of 20 with it off (`docs/notes/decisions.md`, "Tracking stays on unless ...") |

Any other `scand.*` key, or an unknown `run.*` key, is refused at start (exit 1).

## Per tile

1. MOVE_XY to the tile on `staged`'s `/dev/focus`.
2. AUTOFOCUS to `focusd`, covering all of that tile's own stack, centred on its middle plus the
   drift-tracking offset (`docs/notes/decisions.md`, "Option 1 is dropped", "Drift tracking
   (m24)" and "Drift tracking subtracts the scan's baseline"). For an OK tile, e = its fitted
   peak minus its stack middle; the first OK tile since a reset sets the baseline, and the
   offset is the last OK tile's e minus the baseline. Resets (offset 0, baseline cleared): the
   start, a resume, any tile that did not end OK, and an offset that would be more than half
   the tile's stack range (2 µm on a blood tile), which also writes an `offset_reset` row to
   the fault log. A fault repeat or EDGE retry keeps the tile's starting offset. The rule is
   `scan_next_offset()` in `lib/scan`.
3. By the reply: OK → done; LOW_SIGNAL → flagged; EDGE → flagged on a blood tile, widened and
   tried once more on zea or USAF; CAMERA_FAULT → WAIT_CAMERA_OK to `superd`, then the tile
   again from the start (reason `fault_repeat`); BUSY → the same call again after 100 ms;
   ERROR or `focusd` gone → the scan stops (exit 1).
4. After a done or flagged tile, the progress file is saved (temporary file, `fsync()`,
   rename, `fsync()` of the folder), so it is always whole.

## Progress file

A short text file: which scan it is (config file name and a hash of its text, seed, stack,
method, tile count) and `next_pos`, the first unfinished scan position. A `scand` started with
the progress file of an unfinished scan resumes at `next_pos` (that first call has reason
`resume`); with another scan's file it refuses to start; with a finished scan's file it says so
and exits 0. `csctl status` prints it.

## Logs

With `-o`: `scand-tile.csv` (one row per AUTOFOCUS call) and `fault-log-scand.csv`
(`camera_fault`, `wait_ok_sent`, `wait_ok_returned`, `scan_resumed`, and `offset_reset` with
the dropped offset in µm as its `detail`), formats in
`docs/results-format.md`. Both are rewritten whole between calls, never during a sweep. A
resumed `scand` keeps the earlier rows, so a scan has one file of each; it refuses a
`scand-tile.csv` whose column line is not the current one (one written before task 24 added
`centre_offset_um`). Each `scand-tile` row's `centre_offset_um` is the offset its call used.

## Tests

`tests/test_scan.c` (`make test`): snake order, the decision table, the drift-tracking offset
rule, the progress file.
`tests/qnx/test_superd.c` (`make qnx-test`): the progress-file refusals.
`make scan-test`: whole 20-tile scans with each fault, a `scand` killed and resumed, and two
scans at `staged.drift_um_s` 0.01 with drift tracking on and off.
