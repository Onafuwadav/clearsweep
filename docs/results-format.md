# Config files and stamped results

This file fixes two formats that every ClearSweep process shares:

- the **config file**, one per condition, that every process reads its settings from;
- the **stamped CSV**, the only way a process writes results.

`lib/config/` reads config files, `lib/stamp/` writes the stamp, and `tools/check_results.py`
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
  or under `run.`, that it never asked for is an error naming that key. So a misspelt key
  cannot pass silently either.
- Value types: whole numbers (`int`), decimal numbers (`double`, must be finite), switches (`on`
  or `off`, nothing else), and text. A value that does not parse as the asked type is an error
  naming the key.
- Units are in the key name: `_ms`, `_ns`, `_um`, `_um_s`, `_um_s2`, `_s`.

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
table lists them and in that order. Then one line per row.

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
5. Every row has as many fields as there are columns.

It prints one line per problem, naming the file, and exits non-zero if there is any problem
or if the folder does not exist.

## Formats

Measurement numbers refer to the table in the plan's "Measurements" section. "Join" means the
column exists to connect rows across files. True z appears only in files written by `camd` and
`staged` (CLAUDE.md, hard rule 4); the analysis joins them to `focusd`'s rows on the host.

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
| `status` | – | `scored`, `late`, `timeout`, `gone` (server-gone error), `repeat` (frame number already seen), `dark` (rejected by the dark-frame guard) or `ramp` (dropped by Flow B ramps-dropped) | 3: missed frames, late and timeouts apart; 4: usable frames |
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
| `pings` | – | `superd` pings sent between `t_request_ns` and `t_reply_ns` | 3: `superd` ping count |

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
| `pings` | – | `superd` pings sent during the call | 3: ping count in every CSV ("`superd` has one loop and two helper threads") |

### Format `fault-log`

Written by `scand`, `superd` and `camd`, each to its own file in this one format: one row per
event. Merged on `t_ns` by the analysis.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `t_ns` | ns | when the event happened | 5: time from fault to resume |
| `process` | – | `scand`, `superd` or `camd` | 5 |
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

Time to resume (measurement 5) is `scan_resumed` minus the `fault_start` before it.

### Format `camd-frame`

`camd`'s own log: one row per CAPTURE_LATEST it answers with a frame. The only file with the
out-of-stack flag (hard rule 4). Kept in memory and written in batches; rows not yet written
are lost if `camd` crashes, which affects only an abandoned sweep.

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

`staged`'s own log: one row per move command (MOVE, SWEEP, MOVE_XY). Written in batches.

| Column | Unit | Meaning | Measurement |
| --- | --- | --- | --- |
| `t0_ns` | ns | the commanded start time, as returned in the plan; `focusd-sweep.final_move_t0_ns` refers to it | 2: join |
| `kind` | – | `move`, `sweep` or `move_xy` | 2: picks the final approach |
| `tile` | – | the current tile | 2: join |
| `z_target_um` | µm | commanded target; empty for `move_xy` | 2: commanded against true |
| `true_z_end_um` | µm | true z once the true motion has ended (planned end plus command delay); empty for `move_xy` | 2: final focus error |

Final focus error (measurement 2) is `true_z_end_um` of the final approach minus the tile's
reference focus z; the analysis task fixes the reference.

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

## What each measurement needs

Each quantity in the plan's measurement rows 2 to 5, and where it comes from.

| Measurement | Quantity | Columns |
| --- | --- | --- |
| 2 | method, backlash on/off, repeat | stamp: `scand.method`, `staged.backlash_um`, `seed` |
| 2 | frames to focus | `focusd-sweep.frames_captured` |
| 2 | time to focus (ms) | `focusd-sweep.t_reply_ns` − `t_request_ns` |
| 2 | final focus error (µm from true z) | `staged-move.true_z_end_um` (via `focusd-sweep.final_move_t0_ns`) against the tile's reference (via `scand-tile.tile`) |
| 3 | condition: load, inheritance | stamp: `inspectd.load_t`, `camd.inheritance` |
| 3 | `focusd`'s wait per capture | `focusd-frame.t_reply_ns` − `t_send_ns` |
| 3 | frames missed per sweep, late and timeouts apart | `focusd-frame.status`, `camd_missed`; `focusd-sweep.frames_late`, `frames_timeout` |
| 3 | peak error (µm) | `focusd-sweep.peak_z_um` against true z from `camd-frame` |
| 3 | `superd` ping count | `focusd-sweep.pings`; `fault-log` `pings_total` |
| 3 | naive tagging error | `focusd-frame.z_naive_um` against `camd-frame.true_z_um` |
| 3 | load actually run | `inspectd-burst` |
| 4 | condition: method, acceleration, timing setting | stamp: `scand.method`, `staged.accel_um_s2`, `staged.cmd_delay_ms`, `camd.ts_offset_ms`, `camd.ts_jitter_ms` |
| 4 | per-frame z error, split into shift and remainder per sweep | `focusd-frame.z_est_um` − `camd-frame.true_z_um`, joined on `focusd-sweep.clock_t0_ns` and `frame_no` |
| 4 | peak error | `focusd-sweep.peak_z_um` against true z from `camd-frame` |
| 4 | usable frames per sweep | `focusd-frame.status` = `scored` and `camd-frame.out_of_stack` = `0` |
| 5 | fault kind and tile | stamp: `csctl.fault`, `csctl.fault_scan_pos`; `fault-log.detail` |
| 5 | time from fault to the scan moving again | `fault-log`: `scan_resumed` − `fault_start` |
| 5 | tiles lost | `scand-tile`: scan positions 1 to `scand.tiles` with no `done` or `flagged` row |
| 5 | tiles repeated for faults; EDGE retries apart | `scand-tile.reason` = `fault_repeat`; `edge_retry` |
