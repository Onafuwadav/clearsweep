# superd: the supervisor

Builds the shared-memory frame store from the converted frames (task 11), starts `camd` with
`posix_spawn()` and keeps it alive (task 13): it pings `camd`, kills it if it hangs, restarts it
when it dies, and tells `scand` when the camera is back. How it works, its options and every
QNX call it makes: the comment at the top of `superd.c`. The store's layout and superd's
message and counters: `include/clearsweep.h`, "The frame store" and "superd".

```
superd -c <config file> -f <frames folder> -l <stacks.conf> [-s <store name>]
       [-x <camd program>] [-o <log folder> -r <run-info.txt>] [-p <counters name>] [-F] [-n]
```

- `-f` is the folder `tools/convert.py` wrote (`index.txt` and the `.raw` frames); `-l` lists
  the stacks to load. `make deploy-frames` copies both into the guest, as
  `/data/clearsweep/frames/` and `/data/clearsweep/stacks.conf` (`GUEST_WORK_DIR` in
  `qnx/config.sh`), copying the frames only once.
- `-s` is the store's shared-memory name; default `/clearsweep-frames`.
- `-x` is the `camd` program; default `camd` in `superd`'s own folder.
- `-o` is the log folder for `superd`'s `fault-log-superd.csv` and `camd`'s logs; it needs
  `-r` (run-info.txt, for the stamp). `fault-log-superd.csv` must not exist there yet.
- `-p` names the counters (default `/clearsweep-pings`); passed on to `camd`.
- `-F` rebuilds the store even if the existing one matches.
- `-n`: no supervision. `camd` is started once and never pinged or restarted, and no counters
  are made (with `-o`, `-p` must name counters that exist). This is task 11's behaviour, for the
  tests that start and stop `camd` themselves.

## Start order

`superd` first: it creates the counters, which `staged`, `camd`, `focusd` and `scand` map with
`-p`. Then `staged` (`superd` waits up to 30 s for its `/dev/focus_sim` before starting
`camd`), then `focusd`, then `scand` (or `csctl start`). If the counters already exist (left
from an earlier run, or made by a test), `superd` takes them over and sets them to 0.
`tools/qnx/scan-test-one.sh` starts everything in this order.

## Supervision

Priority 60, `SCHED_FIFO`, the highest of all. One receive loop and three helper threads:

- the exit thread waits in `waitid()` for `camd` to end and tells the loop;
- the ping thread sends `camd` a PING every 500 ms, each with a 2 s `TimerTimeout()` deadline;
- the stop thread turns SIGTERM or SIGINT into a stop event.

The loop:

| What happens | What `superd` does | Fault-log row |
| --- | --- | --- |
| `camd` exits or dies | starts a new `camd` | `camd_exit`, `camd_started` |
| a ping misses its 2 s deadline | kills `camd` with SIGKILL; its exit starts a new one | `ping_missed` (value: the wait), `camd_killed` |
| the first answered ping after a start | – | `camd_ok` (the camera is back) |
| `scand` sends WAIT_CAMERA_OK | asks for a ping at once, and replies (EOK) only when a ping sent after the request is answered | `wait_ok_reply` |
| SIGTERM or SIGINT | SIGTERM to `camd` (it writes its logs), SIGKILL after 10 s; then writes the log | `pings_total`, `ping_wait_max`, `restarts_total` |

So a hung `camd` (either hang fault) is killed at most 500 ms + 2 s after it hangs, and from
then on it is handled like a crash. `open()` on `/dev/cam0` cannot take a deadline
(`docs/notes/decisions.md`): the ping thread keeps one connection and opens a new one at once
after `camd` dies, and a 2 s timer watches that `open()`. If the new `camd` hangs before the
`open()` returns, the timer counts a missed ping and `camd` is killed, the same as any hang.
If `camd` exits five times in a row without answering a ping, `superd` stops restarting it and
answers WAIT_CAMERA_OK with `ENODEV`.

## Counters

A 32-byte shared-memory object (`struct cs_superd_counters`), mode 0444: `superd` alone writes
it and everyone else maps it read-only. It holds pings sent, `camd` restarts, the longest ping
wait and `camd`'s pid. Every CSV writer reads the ping count from it for its closing
`# pings:` line; `csctl status` prints all four.

## Log

`<log folder>/fault-log-superd.csv` (format `fault-log`), with the rows above. They are kept in
memory and written once, when `superd` stops, so `superd` never writes to disk while a sweep
runs.

## stacks.conf

One entry per line: `<stack>` loads every tile of that stack in `index.txt`
(`tile_example`, `zea/8` or `USAF/11`); `<stack> <x> <y>` loads one tile, at that position in
steps as `index.txt` gives it. `#` starts a comment. Unknown stacks or tiles, a tile listed
twice and an empty list are refused, with the file and line named (`lib/store/store.h` has the
full rules). Tiles keep the numbers `lib/tiles` gives them over the whole `index.txt`, the
numbers `staged` reports.

## The store is built once

If a store of that name already exists, is ready, passes `store_check()` and was built from the
same files, `superd` uses it as it is and says "reused". "The same files" means the same
`index.txt` and `stacks.conf` text and, for every loaded frame file, the same size and
modification time (its `source_hash`; m11 review), so frames converted again under an
unchanged `index.txt` are not mistaken for the old ones. Otherwise, or with `-F`, it removes the
name and builds a new store, with the ready flag set last. On stop it leaves the store in place
for the next run; it lasts until the guest restarts or it is removed
(`rm /dev/shmem/clearsweep-frames` in the guest).

## Config keys

None. Any `superd.*` key, or an unknown `run.*` key, is refused at start, and `superd` exits 1.
`run.base_seed` and `run.repeat` are required, as in every process.

## Tests

- `tests/qnx/test_superd.c` (`make qnx-test`): refusals, priority 60, the ping rate,
  WAIT_CAMERA_OK, a `camd` killed by hand, the three faults through `csctl`, the log, store
  reuse, `-F` and a frame file's changed time.
- `tests/qnx/test_camd.c`: the store's build, reuse and rebuild after `stacks.conf` changes.
- `make scan-test`: whole 20-tile scans with each fault.
