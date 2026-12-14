# Config files and stamped results

This file fixes two formats that every ClearSweep process shares:

- the **config file**, one per condition, that every process reads its settings from;
- the **stamped CSV**, the only way a process writes results.

`lib/config/` reads config files, `lib/stamp/` writes the stamp and the closing line, and
`tools/check_results.py`
checks finished CSVs against this file. The checker reads the column tables below directly
(every table row whose first cell is a name in backticks, under a `### Format` heading), so
this file is the one place a column list lives. `lib/stamp/stamp.h` holds the same lists as C
strings; `make test` writes one CSV per format with them and runs the checker on the result, so
the two cannot drift apart.

Plan references: "Measurements" ("Repeats", "Runs are unattended", "Guest setup for every
run") and "Flow E" step 7.

## Config files

One file per condition, in `configs/`, named `<condition>.conf`. Example layout (values are
placeholders):

```
# m3: inspectd at 2 x T, inheritance off, repeat 1
run.base_seed   = <base seed>
run.repeat      = <repeat number>
camd.inheritance = off
inspectd.load_t  = <multiple of T>   # trailing comments are allowed
```

Rules (`lib/config/` enforces each one, and names the file, line and key in its error):

- One setting per line: `process.key = value`. Spaces around `=` and at either end are ignored.
- `#` starts a comment, on its own line or after a value. Values therefore never contain `#`.
- Blank lines are ignored.
- `process` is one of the known prefixes: `run`, `staged`, `camd`, `focusd`, `scand`, `superd`,
  `inspectd`, `httpd`, `csctl`, `bench`. Any other prefix is an error, so a misspelt process name
  cannot pass silently.
- `process` and `key` use only lower-case letters, digits and `_`, and start with a letter.
  Exactly one `.` separates them.
- A key may appear only once in a file.
- The value may not be empty.
- Each process asks for each of its keys by name, with a default used when the key is absent.
  When it has asked for all of them, it calls `config_finish()`: any key under its own prefix,
  or under `run.`, that it never asked for is an error naming that key. `run.base_seed` and
  `run.repeat` always count as asked for, since every config has them whether or not a process
  reads the seed. So a misspelt key
  cannot pass silently either.
- Value types: whole numbers (`int`: an optional `-`, then digits only; a leading `+` is
  refused), decimal numbers (`double`, must be finite), switches (`on` or `off`, nothing else),
  and text. A value that does not parse as the asked type is an error
  naming the key.
- Units are in the key name: `_ms`, `_ns`, `_um`, `_um_s`, `_um_s2`, `_s`.

### Checking the whole file before a condition runs

`config_finish()` checks only the keys under one process's prefix and `run.`, and only in a
process that starts. A key under the prefix of a process that does not run in a condition (for
example `inspectd.` when `inspectd.load_t` is 0, or `httpd.`) would therefore never be checked.
So `tools/run_matrix` checks every key in the whole config file before it starts any process
for that condition. A config with an unknown key is not run: it is logged as failed, with the
key's name, and `run_matrix` moves on to the next config. Task 14 builds `tools/run_matrix` and
decides how it gets the full list of keys; the list must come from the processes' own code, so
it is written in one place only.

### The seed

`run.base_seed` and `run.repeat` are required in every config; there is no default. The seed
every process uses, for `camd`'s jitter and `staged`'s drift alike, is
`run.base_seed + run.repeat` ("Repeats"). `run.base_seed` must be 1 or more and `run.repeat` 0
or more, so the seed is never 0. (In `lib/motion`, seed 0 means "no random draw", which is for
hand-worked tests only.)

### Keys that set a condition

These are the settings the plan says a condition changes ("Runs are unattended", the
measurement table and "Fault injection for the demo"). Each process's own task adds any further
keys under its prefix, with defaults, in its own code and README. Defaults are in each process's
code, not here, so they are written in one place only.

| Key | Type | Meaning | Plan |
| --- | --- | --- | --- |
| `run.base_seed` | int | the condition's base seed | Repeats |
| `run.repeat` | int | the repeat number | Repeats |
| `scand.method` | text | `clearsweep`, `flowb`, `flowb_ramps` or `stopgo` | measurements 2 and 4: method |
| `scand.tiles` | int | tiles in the scan | measurements 2 and 5: 20-tile scans |
| `staged.backlash_um` | double | backlash; 0 for "backlash off" | measurement 2: backlash on/off |
| `staged.accel_um_s2` | double | stage acceleration | measurement 4: 3 acceleration values |
| `staged.cmd_delay_ms` | double | delay before true motion starts (timing knob) | measurement 4: timing settings |
| `camd.ts_offset_ms` | double | fixed offset added to each frame timestamp (timing knob) | measurement 4: timing settings |
| `camd.ts_jitter_ms` | double | size of the seeded random jitter on each timestamp (timing knob) | measurement 4: timing settings |
| `camd.fps` | int | frames per second; T = 1 / fps | "The frame period T" |
| `camd.inheritance` | switch | `off` creates `camd`'s channel with `_NTO_CHF_FIXED_PRIORITY` | measurement 3: inheritance on/off |
| `inspectd.load_t` | double | `inspectd`'s compute per frame, as a multiple of T; 0 means `inspectd` is not run | measurement 3: no `inspectd`, 0.5× to 4× T |
| `csctl.fault` | text | `none`, `crash`, `hang_before` or `hang_holding` | measurement 5: the three faults |
| `csctl.fault_scan_pos` | int | scan position (from 1) the fault is armed for | measurement 5: at tile 10 of 20 |
| `csctl.hang_s` | double | how long a hang lasts | Fault injection for the demo |
| `bench.inheritance` | switch | the benchmark server's channel, as `camd.inheritance` | priority micro-benchmark |
| `bench.requests` | int | requests the client sends | priority micro-benchmark |
| `bench.work_us` | int | the server's work per request | priority micro-benchmark |
| `bench.hog_busy_ms` | double | the hog's busy time per loop | priority micro-benchmark |
| `bench.hog_sleep_ms` | double | the hog's sleep per loop | priority micro-benchmark |
| `bench.deadline_ms` | double | the client's `TimerTimeout()` deadline | priority micro-benchmark |

The benchmark programs read their settings from a config file too, so their CSVs carry the same
stamp as every other.

## run-info.txt

The host writes `run-info.txt` before each batch and copies it into the guest; every stamp
copies it. One `key = value` per line; lines starting with `#` and blank lines are ignored;
everything after the first `=` (trimmed) is the value, so a value may contain `=`. Every key
below is required, and any other key is an error.

| Key | Meaning |
| --- | --- |
| `git_commit` | the commit the guest binaries were built from: 40 lower-case hex characters. The host writes the file only from a clean worktree. |
| `qemu_version` | QEMU's version line |
| `qemu_args` | QEMU's full command line |
| `host_cpu` | the host CPU model name |
| `kvm` | `on` or `off` |
| `vcpus` | the guest's virtual CPU count, a whole number |
| `guest_ram_mb` | the guest's RAM in MB, a whole number |

## The stamp

Every CSV starts with these lines, in this order, each starting `# ` and then `name: value`:

```
# stamp: 1
# format: <format name, from the list below>
# writer: <process that wrote the file>
# git_commit: <from run-info.txt>
# config_file: <the config file's name, without folders>
# seed: <run.base_seed + run.repeat>
# qemu_version: <from run-info.txt>
# qemu_args: <from run-info.txt>
# host_cpu: <from run-info.txt>
# kvm: <from run-info.txt>
# vcpus: <from run-info.txt>
# guest_ram_mb: <from run-info.txt>
# config_lines: <number of lines in the config file>
# config: <config file line 1, exactly as written>
# config: <config file line 2>
...
```

There is one `# config:` line per line of the config file, blank and comment lines included,
so the whole file can be rebuilt from the stamp. `config_lines` lets the checker see that none
is missing.

After the stamp comes one line of column names, separated by commas, exactly as the format's
table lists them and in that order. Then one line per row. Then, last, one closing stamp line:

```
# pings: <superd's ping count when the file was written>
```

### The ping count

`superd` publishes its ping count in a small shared-memory counter: a named memory object that
`superd` alone writes and every other process maps read-only. The count is the number of pings
`superd` has sent since it started. Every CSV writer, in every format, reads the counter at the
moment it writes the file and puts it in the closing line. Files are written only after a sweep
or when a process is stopped, never during a sweep (see "When rows go to disk"), so reading the
counter never happens mid-sweep.
`lib/stamp` writes the line with `stamp_close()`.

The value is a whole number of 0 or more. The one exception is `bench-request`: the priority
benchmark runs without `superd`, so its files close with `# pings: none`. No other format may
use `none`.

The `pings` columns in `focusd-sweep` and `scand-tile` come from the same counter: the value
read at the end of the sweep or call, minus the value read at its start (two memory reads, no
message to `superd`).

CSV rules: comma-separated, no quoting. Text values come from fixed sets and never contain a
comma. An empty field means "does not apply" (each table says when). Times are whole
nanoseconds from `clock_gettime(CLOCK_MONOTONIC)` in the guest, so times in different files of
one run can be compared directly. z values are µm, written as plain decimals. Switch-like
columns are `0` or `1`.

### What `tools/check_results.py` checks

For every `.csv` file under the folder it is given (`make check-results RESULTS=<folder>`,
default `results`):

1. Every stamp line above is present, in order, with a non-empty value.
2. `stamp` is `1`; `format` is a format listed below; `git_commit` is 40 lower-case hex
   characters; `kvm` is `on` or `off`; `vcpus` and `guest_ram_mb` are whole numbers above 0.
3. There are exactly `config_lines` `# config:` lines. Each one that is not blank or a comment
   has the form `process.key = value`. `run.base_seed` and `run.repeat` are among them, and
   `seed` equals their sum.
4. The column line equals the format's column list exactly.
5. The last line is the closing stamp line `# pings: <value>`, where the value is a whole
   number of 0 or more, or `none` in a `bench-request` file only.
6. No other `#` line appears among the rows, and every row has as many fields as there are
   columns.

It prints one line per problem, naming the file, and exits non-zero if there is any problem
or if the folder does not exist.

**Exempt host-analysis files.** A short, named list, `EXEMPT` in `tools/check_results.py`, holds
CSVs written on the host by their own analysis tool with that tool's own header, not in any
format here. Each entry is a path relative to the checked folder (the same name in a subfolder
is not exempt) and names the tool that writes it. An exempt file skips checks 1 to 6; it must
still have a `# git_commit:` line of 40 lower-case hex characters among its leading `#` lines.
Today the list holds `neighbour_check.csv` (`tools/neighbour_check.py`, task 03) and
`m1-metrics.csv` (`tests/test_focus.c` through `make m1`, task 06), and `m6-offline.csv`,
`m6-guard.csv`, `m6-fit.csv` and `reference-focus.csv` (`tools/m6_offline.py` through
`make m6-results`, task 19). Any other
CSV without a stamp still fails. A file joins the list only when its task says so or it is
approved.

## Formats

Measurement numbers refer to the table in the plan's "Measurements" section. "Join" means the
column exists to connect rows across files. True z appears only in files written by `camd` and
`staged` (CLAUDE.md, hard rule 4); the analysis joins them to `focusd`'s rows on the host.

Every format ends with the closing stamp line `# pings:` (see "The ping count").

### When rows go to disk

No process writes to disk while it is answering a request that is part of a sweep
(`docs/notes/decisions.md`; plan: "`focusd` never touches the disk or the network mid-sweep").

- `focusd` keeps its rows in memory during a sweep and writes `focusd-frame` and
  `focusd-sweep` after replying to the AUTOFOCUS request.
- `camd` and `staged` keep their `camd-frame` and `staged-move` rows in memory for the whole run.
  Both run at `focusd`'s priority while serving it, so saving at any point inside a scan would
  put disk time inside the next sweep. They write their rows to disk only when the process is
  stopped, which `tools/run_matrix` does between configs. Each write is the process's last act
  before it exits.
- A `camd` killed by an injected fault loses its frame log for that instance. The one row
  written at once is `camd`'s `fault_start` row (see `fault-log`): `camd` writes it to disk and
  flushes it before it calls `abort()` or begins the hang, so measurement 5 always has it.

**Memory bound per config.** Each process keeps its rows in a fixed array, allocated at start,
and never allocates during a run. A row in memory holds the columns as binary values: at most
64 bytes for `camd-frame`, at most 32 bytes for `staged-move`. Each config runs once, as one
repeat of one condition, and `run_matrix` stops it at its time limit, so a config's rows are
bounded by how long it may run.

- `camd`: one row per CAPTURE_LATEST answered with a frame. Per frame period that is at most 1
  row for `focusd` (it skips frame numbers it has already seen) and at most 2 for `inspectd` (it
  computes for at least 0.5 × T per frame, the smallest load in measurement 3): at most 3 rows
  per period. With T = 1/30 s that is at most 90 rows a second, 5,400 rows a minute, or about
  346 KB a minute at 64 bytes a row. A config that may run 10 minutes therefore needs at most
  54,000 rows, about 3.5 MB, against 2 GB of guest RAM. A `camd` restarted after a fault starts
  a new, empty array. Task 11 sizes the array from the longest a config may run (its
  `run_matrix` time limit, task 14).
- `staged`: one row per move command. One AUTOFOCUS call moves the stage at most 13 times:
  `scand`'s MOVE_XY, the backlash take-up, the sweep itself (one SWEEP for ClearSweep and
  Flow B; one MOVE per z position for stop-and-go, which visits 9), the move below the peak and
  the final move up. That is at most 13 rows, 416 bytes, per call, so 13 × (AUTOFOCUS calls in
  the config) rows: for example 1,300 rows, about 42 KB, for 100 calls. Task 10 sizes the array
  from the most calls a config makes.
- If an array fills anyway, the process keeps no more rows and counts the rows it could not
  keep; when it is stopped it writes a `fault-log` row `log_rows_dropped` with the count, so a
  loss is never silent.

### Files and names

Each process writes its own files; no two processes write to one file. `camd` can be restarted
during a scan, so each `camd` instance writes new files, named by its start time: the
CLOCK_MONOTONIC time in ns at which it started, the same value it reports as `clock_t0_ns`. For
example `camd-frame-<start ns>.csv` and `fault-log-camd-<start ns>.csv`. A restarted `camd`
therefore never overwrites or appends to a file of the `camd` before it, and each file's name
joins to its rows' `clock_t0_ns`.
`camd` creates its `fault-log` file only when a fault starts, and writes the stamp, the
`fault_start` row and the closing line in one go. A `camd` killed by a fault leaves only that
`fault-log-camd-<start ns>.csv` file, holding the
stamp and its `fault_start` row; the closing `# pings:` line cannot be written after `abort()`,
which is why it is written together with the row. Its frame log, never written, is lost.

### Format `focusd-frame`

Written by `focusd` after each sweep: one row per capture attempt (one per frame step in
stop-and-go).

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `sweep_id` | – | `focusd`'s sweep counter, from 1 at start; the same number as in `focusd-sweep` | 2, 3, 4: join |
| `seq` | – | capture attempt number within the sweep, from 1 | 3: captures per sweep |
| `frame_no` | – | `camd`'s frame number; empty if no frame came back | 4: join with `camd-frame` |
| `t_send_ns` | ns | when `focusd` sent CAPTURE_LATEST | 3: wait per capture |
| `t_reply_ns` | ns | when that send returned (reply, timeout or error) | 3: wait per capture (= `t_reply_ns` − `t_send_ns`); 3: naive tagging time |
| `t_frame_ns` | ns | the camera's timestamp for the frame (offset and jitter included); empty if no frame | 4: z from timestamp |
| `age_ns` | ns | the frame's age when `camd` handled the request; empty if no frame | 3: late frames |
| `camd_missed` | – | frames `camd` says this client missed since its last request; empty if no frame | 3: frames missed per sweep |
| `status` | – | `scored`, `late`, `timeout`, `gone` (server-gone error), `repeat` (frame number already seen), `dark` (rejected by the dark-frame guard), `ramp` (dropped by Flow B ramps-dropped) or `error` (an error reply other than server-gone, such as `ENODATA`; it ends the request with ERROR, whose rows are not written) | 3: missed frames, late and timeouts apart; 4: usable frames |
| `z_est_um` | µm | the z this sweep's method gives the frame (ClearSweep: timestamp into the commanded plan; Flow B: two-point interpolation; stop-and-go: the step's reported z); empty if no frame | 4: per-frame z error (against `camd-frame.true_z_um`) |
| `z_naive_um` | µm | the same method's z evaluated at `t_reply_ns` instead of `t_frame_ns`; empty if no frame | 3: side result, naive tagging error |
| `score` | – | Brenner score; empty unless `status` is `scored` | 3, 4: peak error (lets the fit be re-checked) |
| `in_fit` | – | `1` if the frame was used in the parabola fit | 3, 4: peak error |

### Format `focusd-sweep`

Written by `focusd` after each sweep: one row per AUTOFOCUS request it ran.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `sweep_id` | – | as in `focusd-frame`; also returned to the caller in the AUTOFOCUS reply | 2, 3, 4: join |
| `method` | – | `clearsweep`, `flowb`, `flowb_ramps` or `stopgo` | 2, 4: method |
| `t_request_ns` | ns | when `focusd` received the AUTOFOCUS request | 2: time to focus |
| `t_reply_ns` | ns | when `focusd` replied | 2: time to focus (= `t_reply_ns` − `t_request_ns`) |
| `z_start_um` | µm | requested start of the range | 2, 5: EDGE retries widen it |
| `z_end_um` | µm | requested end of the range | 2, 5: EDGE retries widen it |
| `clock_t0_ns` | ns | `camd`'s t_0 from GET_CLOCK for this sweep; with `frame_no`, picks the row in `camd-frame` | 4: join |
| `frames_captured` | – | capture attempts in the sweep | 2: frames to focus |
| `frames_used` | – | frames scored | 4: usable frames per sweep |
| `frames_late` | – | frames with status `late` | 3: frames missed, late apart |
| `frames_timeout` | – | frames with status `timeout` | 3: frames missed, timeouts apart |
| `peak_z_um` | µm | the fitted peak, in commanded coordinates; empty unless `status` is `ok` | 2, 3, 4: focus and peak error |
| `status` | – | `ok`, `edge`, `low_signal` or `camera_fault` | 2, 5 |
| `final_move_t0_ns` | ns | start time of the final upward approach's commanded move; picks the row in `staged-move`; empty unless `status` is `ok` | 2: final focus error |
| `pings` | – | `superd` pings sent between `t_request_ns` and `t_reply_ns`, from `superd`'s counter (see "The ping count") | 3: `superd` ping count |

### Format `scand-tile`

Written by `scand`: one row per AUTOFOCUS call, so a repeated tile has more than one row.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `scan_pos` | – | position in the scan order, from 1 | 5: fault at tile 10 of 20; tiles lost |
| `tile` | – | the tile number, as `staged` numbers tiles | 2: join with the tile's reference focus |
| `attempt` | – | attempt number at this scan position, from 1 | 5: tiles repeated |
| `reason` | – | `first`, `fault_repeat`, `edge_retry` or `resume` (first call after `scand` restarted) | 5: fault repeats, EDGE retries counted apart |
| `sweep_id` | – | from `focusd`'s reply; empty if the call failed | 2: join with `focusd-sweep` |
| `t_start_ns` | ns | when `scand` sent AUTOFOCUS | 5: time to resume |
| `t_end_ns` | ns | when the call returned | 2, 5: scan timing |
| `status` | – | `focusd`'s status, or `call_failed` | 2, 5 |
| `peak_z_um` | µm | from `focusd`'s reply; empty unless `status` is `ok` | 2 |
| `tile_result` | – | `done`, `flagged`, or `retry` (another attempt follows) | 5: tiles lost (a scan position with no `done` or `flagged` row) |
| `pings` | – | `superd` pings sent during the call, from `superd`'s counter (see "The ping count") | 3: ping count ("`superd` has one loop and two helper threads") |
| `centre_offset_um` | µm | the drift-tracking offset this call's sweep centre used: the sweep was centred on the tile's stack middle plus this (`docs/notes/decisions.md`, "Drift tracking (m24)"). Files written before task 24 do not have this column; `tools/check_results.py` accepts them | 2, 3, 5: where each sweep was aimed |

### Format `fault-log`

Written by `scand`, `superd` and `camd` (and by `camd` or `staged` for `log_rows_dropped`),
each to its own file in this one format: one row per event. Merged on `t_ns` by the analysis.

`camd`'s `fault_start` row is the one row written at once rather than kept in memory until
`camd` is stopped: `camd` writes it to its `fault-log` file and flushes it (`fflush()`, which
hands the bytes to the file system) before it calls `abort()` or begins the hang. `abort()` throws away anything still
in `camd`'s own buffers, so without the flush the row would be lost with the crash it records.
Each `camd` instance's `fault-log` file is new and named by its start time (see "Files and
names").

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `t_ns` | ns | when the event happened | 5: time from fault to resume |
| `process` | – | `scand`, `superd`, `camd`, or `staged` (`log_rows_dropped` only) | 5 |
| `event` | – | one of the events listed below | 5 |
| `scan_pos` | – | the scan position; empty for `superd`'s and `camd`'s events | 5: which tile was repeated |
| `detail` | – | per event, below; empty otherwise | 5: which fault |
| `value` | – | a whole number, per event, below; empty otherwise | 3: ping count; plan: longest ping wait |

Events:

| Process | `event` | `detail` | `value` |
| --- | --- | --- | --- |
| `camd` | `fault_start`: an injected fault begins (just before `abort()`, or as the hang starts) | `crash`, `hang_before` or `hang_holding` | – |
| `superd` | `camd_exit`: child exit seen | – | – |
| `superd` | `ping_missed`: a ping missed its deadline | – | the ping's wait, ns |
| `superd` | `camd_killed`: `SIGKILL` sent | – | – |
| `superd` | `camd_started`: new `camd` spawned | – | – |
| `superd` | `camd_ok`: first ping answered after a start | – | – |
| `superd` | `wait_ok_reply`: replied to WAIT_CAMERA_OK | – | – |
| `superd` | `pings_total`: written once at shutdown | – | pings sent |
| `superd` | `ping_wait_max`: written once at shutdown | – | longest ping wait, ns |
| `superd` | `restarts_total`: written once at shutdown | – | `camd` restarts |
| `scand` | `camera_fault`: `focusd` returned CAMERA_FAULT | – | – |
| `scand` | `wait_ok_sent`: WAIT_CAMERA_OK sent | – | – |
| `scand` | `wait_ok_returned`: `superd` replied | – | – |
| `scand` | `scan_resumed`: the repeat's AUTOFOCUS is sent | – | – |
| `scand` | `offset_reset`: the drift-tracking offset would have been more than half the tile's stack range, so it was set to 0 and the baseline cleared (`docs/notes/decisions.md`, "Drift tracking (m24)") | the offset that was dropped, µm | – |
| `camd`, `staged` | `log_rows_dropped`: the row array was full (see "When rows go to disk") | – | rows not kept |
| `camd` | `dispatch_failed`: waiting for the next message failed with an error other than an interruption; `camd` writes its log and exits 1 | the error name (for example `EFAULT`) | – |

Time to resume (measurement 5) is `scan_resumed` minus the `fault_start` before it.

### Format `camd-frame`

`camd`'s own log: one row per CAPTURE_LATEST it answers with a frame. The only file with the
out-of-stack flag (hard rule 4). Kept in memory for the whole run and written when `camd` is
stopped ("When rows go to disk"); one new file per `camd` instance, named as in "Files and
names".

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `clock_t0_ns` | ns | this `camd`'s t_0; changes when `camd` restarts | 4: join with `focusd-sweep` |
| `frame_no` | – | the frame number | 4: join with `focusd-frame` |
| `client` | – | `focusd` or `inspectd` | 3, 4: keeps `focusd`'s frames apart |
| `t_expose_ns` | ns | the frame's true exposure time, t_k | 4: per-frame z error |
| `true_z_um` | µm | true z at `t_expose_ns`, from `staged` | 4: per-frame z error, shift and remainder |
| `tile` | – | the tile `staged` reported | 4: join |
| `plane_z_um` | µm | z of the recorded plane picked for the frame | 4: which image was exposed |
| `out_of_stack` | – | `1` if `true_z_um` is outside the stack's first and last planes | 4: usable frames (inside the stack) |

### Format `staged-move`

`staged`'s own log: one row per move command (MOVE, SWEEP, MOVE_XY). Kept in memory for the
whole run and written when `staged` is stopped ("When rows go to disk").

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `t0_ns` | ns | the commanded start time, as returned in the plan; `focusd-sweep.final_move_t0_ns` refers to it | 2: join |
| `kind` | – | `move`, `sweep` or `move_xy` | 2: picks the final approach |
| `tile` | – | the current tile | 2: join |
| `z_target_um` | µm | commanded target; empty for `move_xy` | 2: commanded against true |
| `true_z_end_um` | µm | true z once the true motion has ended (planned end plus command delay); empty for `move_xy` | 2: final focus error |

Final focus error (measurement 2) is `true_z_end_um` of the final approach minus the tile's
reference focus z; see "Peak error and final focus error" below.

### Format `inspectd-burst`

Written by `inspectd`: one row per compute burst.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `seq` | – | burst number, from 1 | 3: load level |
| `t_start_ns` | ns | burst start | 3: load level actually run; plan: longest burst against `superd`'s deadline |
| `t_end_ns` | ns | burst end | 3: as above |

### Format `bench-request`

Written by the priority micro-benchmark's client: one row per request.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `seq` | – | request number, from 1 | benchmark: requests counted (at least 1,000) |
| `t_send_ns` | ns | when the request was sent | benchmark: wait (median, p95, p99, max) |
| `t_reply_ns` | ns | when the send returned | benchmark: wait |
| `outcome` | – | `ok`, `timeout` or `error` | benchmark: timeouts |
| `err` | – | the error name (for example `ETIMEDOUT`); empty if `ok` | benchmark: which error |
| `server_prio` | – | the priority the server reports it ran at while doing the request's work; empty unless `ok` | benchmark: inheritance happened (the client's 50) or not (the server's own 10) |

### Format `m6-qnx-time`

Written by `m6_time` (`tools/qnx/m6_time.c`), measurement 6's QNX half: one row per metric per
frame. It runs at `focusd`'s priority and core, on frames from `superd`'s frame store, after an
untimed warm-up; its config file's comment lines (copied into the stamp) say which frames. Each
metric is timed on all its frames before the next metric starts. `superd` only loads the store
and does not supervise (no pings), so the closing `# pings:` line comes from a stand-in counter
and is `0`.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `metric` | – | `brenner`, `tenengrad`, `normvar` or `laplacian` (OpenFlexure's Laplacian) | 6: per metric |
| `frame` | – | the frame store slot the metric was run on, from 0 | 6: timing over 1,000 frames |
| `ns` | ns | that one metric call's time, from `CLOCK_MONOTONIC` read just before and just after it | 6: median ms per frame |

## What each measurement needs

Each quantity in the plan's measurement rows 2 to 5, and where it comes from.

| Measurement | Quantity | Columns |
| --- | --- | --- |
| 2 | method, backlash on/off, repeat | stamp: `scand.method`, `staged.backlash_um`, `seed` |
| 2 | frames to focus | `focusd-sweep.frames_captured` |
| 2 | time to focus (ms) | `focusd-sweep.t_reply_ns` − `t_request_ns` |
| 2 | final focus error (µm from true z) | `staged-move.true_z_end_um` (via `focusd-sweep.final_move_t0_ns`) against the tile's reference (via `scand-tile.tile`); recipe below |
| 3 | condition: load, inheritance | stamp: `inspectd.load_t`, `camd.inheritance` |
| 3 | `focusd`'s wait per capture | `focusd-frame.t_reply_ns` − `t_send_ns` |
| 3 | frames missed per sweep, late and timeouts apart | `focusd-frame.status`, `camd_missed`; `focusd-sweep.frames_late`, `frames_timeout` |
| 3 | peak error (µm) | `focusd-sweep.peak_z_um`, moved to true z, against the reference focus; recipe below |
| 3 | `superd` ping count | closing line `# pings:` of every file; `focusd-sweep.pings`; `fault-log` `pings_total` |
| 3 | naive tagging error | `focusd-frame.z_naive_um` against `camd-frame.true_z_um` |
| 3 | load actually run | `inspectd-burst` |
| 4 | condition: method, acceleration, timing setting | stamp: `scand.method`, `staged.accel_um_s2`, `staged.cmd_delay_ms`, `camd.ts_offset_ms`, `camd.ts_jitter_ms` |
| 4 | per-frame z error, split into shift and remainder per sweep | `focusd-frame.z_est_um` − `camd-frame.true_z_um`, joined on `focusd-sweep.clock_t0_ns` and `frame_no` |
| 4 | peak error | `focusd-sweep.peak_z_um`, moved to true z, against the reference focus; recipe below |
| 4 | usable frames per sweep | `focusd-frame.status` = `scored` and `camd-frame.out_of_stack` = `0` |
| 5 | fault kind and tile | stamp: `csctl.fault`, `csctl.fault_scan_pos`; `fault-log.detail` |
| 5 | time from fault to the scan moving again | `fault-log`: `scan_resumed` − `fault_start` |
| 5 | tiles lost | `scand-tile`: scan positions 1 to `scand.tiles` with no `done` or `flagged` row |
| 5 | tiles repeated for faults; EDGE retries apart | `scand-tile.reason` = `fault_repeat`; `edge_retry` |

### Peak error and final focus error

`focusd-sweep.peak_z_um` is in commanded coordinates: the z the sweep's method gave its frames.
The stage's true z differs from that by backlash, drift, the timing knobs and, for Flow B, the
method's own z error. So an error against true focus needs two things, neither of which
`focusd` may know (hard rule 4):

1. **The reference focus z, from the stack.** Each stack's planes are stored at true stage
   heights (`index.txt`, absolute z), and `camd` picks a frame's plane by true z, so the
   reference is a true z read from the stack: for example the z of the stack's sharpest plane
   by Brenner, or a parabola fitted through the stack's planes. The analysis task fixes which,
   says so in its README, and uses the same reference for every method.
2. **The commanded-to-true shift**, from one of two sources:
   - **`staged-move`**: the final approach's row (joined on `focusd-sweep.final_move_t0_ns`)
     gives shift = `true_z_end_um` − `z_target_um` at the end of the final upward move. Only
     sweeps with status `ok` have a final approach.
   - **The matched `camd-frame` rows**: the sweep's frames with `in_fit` = 1, joined on
     `focusd-sweep.clock_t0_ns` and `focusd-frame.frame_no`, give pairs (`z_est_um`,
     `true_z_um`). Reading the true z at `peak_z_um` from those pairs (each pair's shift is
     `true_z_um` − `z_est_um`) moves the peak into true coordinates, including the method's own
     z error, which is what measurement 4 compares.

   The analysis task fixes which source each measurement uses and says so.

Then:

- **Peak error** (measurements 3 and 4) = (`peak_z_um` + shift) − reference focus z.
- **Final focus error** (measurement 2) = `staged-move.true_z_end_um` of the final approach −
  reference focus z. It needs no shift: `true_z_end_um` is already true z.
