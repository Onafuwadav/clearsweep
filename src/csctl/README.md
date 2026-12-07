# csctl: the ClearSweep command line

Starts a scan, shows its status, and injects a fault into `camd`. How it works and every QNX
call it makes: the comment at the top of `csctl.c`.

```
csctl start  -c <config> -f <frames folder> -P <progress file>
             [-o <log folder> -r <run-info.txt> -p <counters name>] [-x <scand>] [-L <output>]
csctl status -P <progress file> [-p <counters name>]
csctl fault crash                  [-t <scan position> -f <frames folder> [-S <stack>]] [-a <n>]
csctl fault hang <N> before|holding [-t <scan position> -f <frames folder> [-S <stack>]] [-a <n>]
csctl fault -c <config> -f <frames folder> [-a <n>]
```

- `start` runs `scand` in the background, in its own session, with the same options, and
  returns once `scand` has said it started. Its output goes to `-L` (default
  `<progress file>.out`). The tiles, method and stack come from the config (`scand.*`), so
  they are in every CSV's stamp.
- `status` prints the progress file (which scan, the next position) and `superd`'s counters
  (pings sent, `camd` restarts, longest ping wait, `camd`'s pid).
- `fault` sends FAULT to `camd` (with a 1 s deadline, as every message to `camd`):
  - `crash`: `camd` calls `abort()`;
  - `hang N before`: `camd` stops receiving for N seconds;
  - `hang N holding`: `camd` holds a request unanswered for N seconds.

  N is 0.001 to 3600. The fault fires during the sweep of the tile at scan position `-t`
  (turned into a tile number with `scand`'s own snake order over `-f`'s `index.txt`, stack
  `-S`, default `tile_example`), on `focusd`'s n-th capture there (`-a`, default 3), so it lands
  mid-sweep. Without `-t` it fires on the next sweep, whatever the tile. A `camd` started
  after the fault has nothing armed, so one FAULT gives one fault.
  With `-c` the fault comes from the config's keys below.

## Config keys (for `csctl fault -c`)

| Key | Default | Meaning |
| --- | --- | --- |
| `csctl.fault` | `none` | `none`, `crash`, `hang_before` or `hang_holding` |
| `csctl.fault_scan_pos` | 10 | the scan position (from 1) the fault is armed for |
| `csctl.hang_s` | 5 | how long a hang lasts, in seconds |

## Tests

`tests/qnx/test_superd.c` (`make qnx-test`) and `make scan-test`.
