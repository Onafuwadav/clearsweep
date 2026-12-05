# bench

The stand-alone priority micro-benchmark, which the codelab grows from (task 09), and the
small programs that check the QNX behaviour the design relies on.

The question it answers: if a server's channel has priority inheritance turned off, does a
high-priority client wait measurably longer when a middle-priority process is busy? That is
the plan's "Priority follows the work" idea in miniature: `client` plays `focusd`, `server`
plays `camd` and `hog` plays `inspectd`.

## The three benchmark programs

All three run `SCHED_FIFO` (the highest-priority ready thread runs until it blocks) and are
pinned to core 0, so they really compete for one CPU. Each reads the same config file
(`bench/configs/*.conf`, keys `bench.*` in `docs/results-format.md`) through `bench_load()` in
`bench.h`, so a typo in any key stops all three.

| Program | Priority | What it does |
| --- | --- | --- |
| `server.c` | 10 | One thread. Makes a channel, writes `<pid> <chid>` to an address file, then: receive a request, do `bench.work_us` of work, reply. The work is a fixed number of loop turns, measured at start-up, so time spent kept off the CPU does not count as work done. With `bench.inheritance = off` the channel is made with `_NTO_CHF_FIXED_PRIORITY`. |
| `hog.c` | 20 | Busy for `bench.hog_busy_ms`, asleep for `bench.hog_sleep_ms`, forever. While it is busy, nothing below 20 runs on core 0. |
| `client.c` | 50 | Sends `bench.requests` requests, one every T = 33.3 ms, each with a `TimerTimeout()` deadline of `bench.deadline_ms`. Keeps one row per request in memory and writes them at the end as a stamped `bench-request` CSV. |

What should happen:

- **Inheritance on.** When the client sends, the kernel raises the server to the client's
  priority (50) while it works, so it runs ahead of the hog. The wait is about the work time.
- **Inheritance off.** The server stays at 10. If the hog is busy, the server cannot run until
  the hog sleeps, so the client waits up to the hog's busy time plus the work.

Each reply also says which priority the server ran at. The client stores it in the CSV's
`server_prio` column and `make bench-summary` counts it, so the results files show inheritance
happening (or not), apart from the timings.

## The QNX calls, in plain words

| Call | What it means |
| --- | --- |
| `ChannelCreate(flags)` | Make a channel: the kernel object that clients send messages to. By default the thread that receives a message takes the sender's priority (priority inheritance). `_NTO_CHF_FIXED_PRIORITY` turns that off. `_NTO_CHF_UNBLOCK` (resource managers) stops a client the server is already serving from giving up on its own; the server gets a pulse instead. |
| `ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0)` | Connect to another process's channel, given its process ID and channel ID. Returns a connection ID to send on. |
| `MsgSend()` | Send a message and wait for the reply. While the server has not taken the message yet, the client is *SEND-blocked*; after that, *REPLY-blocked*. |
| `MsgReceive()` | Wait for a message (or a pulse, a tiny one-way message) on a channel. |
| `MsgReply()`, `MsgError()` | Answer a message (or answer it with an error code), which wakes the client. |
| `TimerTimeout()` | Put a deadline on the *next* blocking kernel call. If the call is still blocked at the deadline it fails with `ETIMEDOUT`. Any kernel call clears it, so it is set right before the call it protects. |
| `ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask)` | Set which CPU cores this thread may run on (its runmask; bit 0 = core 0). |
| `sched_setscheduler(0, SCHED_FIFO, &param)` | Set this thread's scheduling policy and priority. |
| `sched_getparam()` | Read this thread's priority; `sched_curpriority` is the priority it runs at right now, which inheritance can change. |
| `clock_gettime(CLOCK_MONOTONIC)` | Read the steady clock that counts up from boot. Every time in the project comes from it. |
| `clock_nanosleep(..., TIMER_ABSTIME, ...)` | Sleep until a moment on that clock, so a periodic loop does not drift. |

The SDP documentation page for each call is named in the comment at the top of each file.

## Running it

From a clean commit, with the guest running (`make guest-start`):

```
make qnx && make run-info
make bench            # inheritance on and off -> results/bench/bench-request-inherit-{on,off}.csv
make bench-checks     # the QNX checks         -> results/bench/checks.txt
make bench-summary    # median, p95, p99, max wait and timeouts of each CSV
make bench-rerun      # all of it again into build/bench/, then the checker and the summary
```

`bench/run.sh` copies the programs, configs, `run-one.sh` and `run-info.txt` into the guest's
`/data/clearsweep/bench/`. For each config, `run-one.sh` starts the server, then the hog, then
runs the client, then stops the hog and the server. The CSVs are copied back and checked with
`tools/check_results.py`. Only if every run passed is anything written to the output folder.
`bench/checks/run.sh` does the same for the checks.

The configs' values were chosen before any run and are starting values: 1,000 requests, 1 ms of
work, the hog busy 20 ms and asleep 20 ms, a deadline of 66.7 ms (two frame periods). The two
configs differ only in `bench.inheritance`. If they are ever changed, the old config and its
results are kept under their own names.

## The QNX checks (`checks/`)

One program per item in the plan's "QNX behaviour to confirm with the priority
micro-benchmark". Each prints what the plan expects, what it saw, and a `RESULT:` line ("as the
plan expects", "DIFFERS from the plan", or "observed" where the plan only says "to be
checked"). Helpers are in `checks/checks.h`, including a minimal resource manager (a server
that registers a path such as `/dev/cs-check-open`, as `camd` will register `/dev/cam0`).

| Program | Question |
| --- | --- |
| `check_fixed_priority` | Does `_NTO_CHF_FIXED_PRIORITY` stop a server at 10 being raised to a client's 50 (`camd`), and stop a server at 50 being lowered to a client's 30 or 15 (`focusd`)? |
| `check_runmask` | Does the runmask call pin a thread to core 0 in 8.0? |
| `check_priority_range` | Which priorities may a process use once it is not root? |
| `check_unblock` | On an `_NTO_CHF_UNBLOCK` channel, what does a `TimerTimeout()` do to a SEND-blocked and a REPLY-blocked client, and does a slow one-thread server reply before it sees the unblock pulse? |
| `check_open_timeout` | Does a `TimerTimeout()` set just before `open()` cover the message `open()` sends? |
| `check_server_death` | Which error codes does a client get when its server is killed: while SEND-blocked, while REPLY-blocked, on the old file descriptor afterwards, and when reopening the path? |
| `check_shm_survives` | Does a named shared memory object survive the crash (`abort()`) of a process that mapped it, and of the process that created it? |

## Files

- `bench.h`: helpers shared by everything here (clock, pinning, priority, config).
- `server.c`, `client.c`, `hog.c`: the benchmark.
- `configs/inherit-on.conf`, `configs/inherit-off.conf`: the two runs.
- `run-one.sh`: one run, inside the guest. `run.sh`: both runs, from the host.
- `checks/`: the QNX checks, `checks.h` and `run.sh`.
- `hello.c`: the first QNX program (task 08), kept as the compiler smoke test for `make qnx-test`.
