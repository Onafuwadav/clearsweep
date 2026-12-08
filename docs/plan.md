# ClearSweep design plan

## Summary

ClearSweep is seven small C programs on QNX 8.0 in QEMU. Together they focus a simulated microscope stage using real OpenFlexure focal stacks, and keep a 100-tile scan going when the camera process crashes or hangs. Nothing is built yet. This is the design to check before any code is written, and it follows the handover except where a section says why it changes something.

The design rests on four ideas, each explained in the sections below:

- **State lives in one place.** `staged` (the stage) holds the focus position and the current tile. The camera process holds nothing that matters, so killing it loses nothing.
- **Physics and software are kept apart.** Each frame is exposed at a fixed sensor time, and its image is picked by where the stage *truly* was then. The controller only ever sees the *reported* position. The camera's timestamps and the stage's movements also get a configurable offset, jitter and delay, so ClearSweep is not handed a perfect shared clock. Together these stop the timing tests from being circular.
- **Priority follows the work.** The camera server runs at the priority of whoever is asking, so the focus loop waits for at most one AI request, never behind the AI's whole workload. That one wait is measured. The control experiment turns this off with one flag.
- **Nothing slow sits inside the loop.** Frames are shared, not copied. Logs go to memory and are written to disk after each sweep. The dashboard reads a buffer the loop never waits on.

Every priority, deadline and speed in this plan is a starting value for the design, not a measured result.


## QNX terms used in this plan

QNX is a microkernel: drivers and services are ordinary processes that talk by sending each other messages. Most of the design follows from that. Exact function names and flags are to be checked against the 8.0 docs as each is used.

| Term | What it means here |
| --- | --- |
| SDP 8.0, `qcc` | QNX's development kit. `qcc` is its C compiler driver, a wrapper around gcc for the QNX target. |
| Message passing | A client calls `MsgSend()` and waits. The server, waiting in `MsgReceive()`, gets the message, does the work and calls `MsgReply()`, which wakes the client. The kernel copies the data. |
| Send-blocked, reply-blocked | A client's state while its message waits to be received, then while it waits for the reply. |
| Channel, connection | A server creates a channel. A client attaches a connection to it, then sends on that connection. |
| Pulse | A tiny one-way message with no reply, used for timer ticks and notifications. A pulse carries a priority. |
| Resource manager | A server that registers a path such as `/dev/cam0`. Clients use ordinary `open()`, `read()` and `devctl()`, and the library turns those into messages. |
| `devctl()` | "Run a device-specific command", like `ioctl()` on Linux. Each command is a number plus an input and output struct, defined in one shared header. |
| `name_attach()`, `name_open()` | Register and find a plain server by name, without a `/dev` path. |
| `SCHED_FIFO` | Real-time scheduling. The highest-priority ready thread runs until it blocks. |
| Priority inheritance | A server thread runs at the priority of the client it is serving, and is boosted if a higher-priority client starts waiting. `_NTO_CHF_FIXED_PRIORITY` on a channel turns this off. |
| Runmask | The set of CPU cores a thread may run on, set with `ThreadCtl()`. |
| Timer with `SIGEV_PULSE` | A timer (`timer_create()`) that sends a pulse to your channel each period. |
| `TimerTimeout()` | Puts a deadline on the next blocking kernel call, such as "give up on this send after 200 ms". |
| Shared memory | A named memory object (`shm_open()`) that several processes map, so large data is shared rather than copied. |
| slog2 | QNX's low-overhead system logger. |
| secpol | QNX 8.0 security policy: rules on which process types may do what, such as connect to a path. Its exact reach is to be checked (item 38). |
| KVM | Lets QEMU run the guest on the real CPU. Much faster, and timing closer to hardware, than pure emulation (TCG). |

## The processes

Seven processes run on QNX, plus two small tools. Each process has one job, so each can be killed, restarted or measured on its own. Priorities are proposed values (higher number wins); the allowed range for non-root processes in 8.0 is to be checked.

| Process | Job | Priority | State it keeps |
| --- | --- | --- | --- |
| `staged` | Simulated focus stage. Resource manager at `/dev/focus` (moves) and `/dev/focus_sim` (position queries). Holds the current tile. | Own 10; runs at its caller's | All of it. Never restarted. |
| `camd` | Simulated camera. Resource manager at `/dev/cam0`. Runs a frame clock, picks each frame's image by true z, shares frames. Fault injection. | Own 10; runs at its caller's | None that matters. |
| `focusd` | Focus controller. Three methods: stop-and-go baseline, OpenFlexure-style sweep, ClearSweep sweep. Dark-frame guard, peak fit, final approach. | 50, `SCHED_FIFO`, fixed | Only the sweep in progress. |
| `scand` | Scan runner. Goes tile by tile, calls `focusd`, saves progress after every tile, resumes after a fault. | 30 | Progress file on disk. |
| `superd` | Supervisor. Starts `camd`, spots a crash or hang, restarts it, and tells waiters when the camera is healthy. | 60 | Restart count. |
| `inspectd` | Stand-in AI workload. Reads frames from `camd` and does heavy, repeatable maths on them. | 20 | None. |
| `httpd` | HTTP/JSON: `POST /autofocus`, `GET /status`, a live stats stream, and the dashboard page. | 15 | None. |

Tools: `tools/convert.py` (host side, turns the dataset into grey frames plus an index) and `csctl` (QNX command line: start a scan, pick a method, inject a fault).

### Why each is built this way

**`staged` works from a motion plan, not a ticking loop.** When told to move, it stores the plan: start time, start z, target, speed and acceleration. The position at any instant is then a formula. So it can answer "where was the stage at time t" exactly, it has no thread whose timing could wobble, and it has nothing to lose.

**`staged` keeps a true and a reported position.** True z is the commanded path plus backlash (default 6.9 µm, from the OpenFlexure paper) and a slow drift. Reported z is the commanded step count, rounded to the step size: what an open-loop stepper controller actually knows. This answers handover item 24: without it, ClearSweep's per-frame position would be perfect by construction. Speed, acceleration, drift and step size have no source and will be stated as assumptions (item 25).

**`staged` has two paths.** `/dev/focus` accepts moves and replies with the commanded plan and reported positions; only `focusd` and `scand` may open it. `/dev/focus_sim` answers "true z at time t"; only `camd` uses it, to pick which image was exposed. Splitting by path means both secpol and plain file permissions can enforce it, and the controller has no way to read the true position.

**The current tile lives in `staged`.** Sideways (XY) position is stage state, like z. So `camd` can ask `staged` which tile it is looking at, and a restarted `camd` needs to be told nothing. XY moves are modelled only as a fixed delay, and the README will say so.

**`camd` runs a frame clock and knows nothing about position.** Frames are exposed at fixed times t\_k = t\_0 + k × T, whatever the software is doing. The image for frame k is the recorded plane nearest the *true* z at t\_k. Each reply carries the frame number, the camera's timestamp for it, the frame's age when `camd` handled the request (on `camd`'s own clock), how many frames this client missed since its last request, and the slot. It carries no z: a real camera cannot know where the stage is. `focusd` works out each frame's z itself, as an open-loop controller would, by putting the camera's timestamp into the commanded plan that `staged` returned for the sweep. This separates physics from software: load cannot change which image was exposed, only how late the software sees it and whether frames are missed. The frame period T is 1/30 s, OpenFlexure's own default (see Measurements).

**The camera and the stage do not share a perfect clock.** On a real OpenFlexure, the camera's timestamps and the motor board are separate devices with latency and jitter between them. So three knobs make the simulation less kind: `camd` adds a fixed offset plus random jitter to each frame's timestamp, and `staged` starts the true motion a set delay after a move is commanded, while the commanded plan it returns assumes the motion started at once (like a serial link to the motor board). Because ClearSweep's z comes from the timestamp and the plan, all three knobs reach it. Flow B uses the same timestamps and the same stage, so neither method gains from the simulation. All three default to zero for debugging. Measurement 4 runs at three settings (none, moderate, large); measurements 2, 3 and 5 run at the moderate one. The values are in `docs/notes/decisions.md` and stated as assumptions, like the other stage parameters (item 25). The random seed for the jitter is logged in every CSV so any run can be repeated exactly.

One limit to state plainly: a fixed offset or command delay shifts *both* methods' z by sweep speed × lag, the same way. At the "large" setting that shared shift can hide the difference between them. So measurement 4 reports each sweep's error in two parts: the constant shift (the mean error over the sweep), and what is left after removing it, which is where the constant-speed assumption shows.

**Frames sit in shared memory, built once by `superd`.** Before it first starts `camd`, `superd` loads the stacks named in one config file, `stacks.conf`, into a named shared memory object. The list covers the scan's stacks and the stacks measurement 6 times on QNX, and it only changes when the whole system restarts, so every run in a batch sees the same store. The object starts with a header: a magic number, a format version, the frame count and size, and a ready flag that is set last. `camd`, `focusd` and `inspectd` map it read-only and refuse a store whose flag is not set. Replies carry only a slot number. Real camera drivers hand out buffers this way, and it keeps each message the same small size whatever the image size turns out to be (item 15). Because `camd` never writes the store, a `camd` crash cannot leave it half-filled, and a restarted `camd` just maps it again.

**`camd` has one receiving thread.** This keeps the contention between `focusd` and `inspectd` real and visible, which the priority experiment needs. The cost is that `focusd` may wait for one `inspectd` request to finish; that wait is measured, not hidden.

**`focusd` uses a fixed-priority channel.** Its commands come from `scand` (30) and `httpd` (15). With inheritance, receiving one of those would drop the controller to the sender's priority. `_NTO_CHF_FIXED_PRIORITY` keeps it at 50. That is the same flag the experiment uses, applied on purpose where it is right, which is a useful contrast for the codelab.

**`focusd` takes one request at a time.** If an AUTOFOCUS arrives while a sweep is running, for example `POST /autofocus` during a scan, `focusd` replies BUSY at once and `httpd` passes that on as HTTP 409. This stops two clients driving the stage together. I chose this over making `httpd` check whether `scand` is idle because it protects the stage whoever the second client is.

**`focusd` learns the frame clock from `camd`.** Before each sweep it sends GET\_CLOCK and gets t\_0 and T, then sets its timer to fire just after each frame time. If it falls behind, it drains any queued timer pulses and skips any frame number it has already seen, so one slow capture never causes repeated captures of the same frame.

**Every message to `camd` has a deadline, except the one inside `open()`.** `TimerTimeout()` is set before every message to `camd` from `focusd`, `inspectd` and `superd`: GET\_CLOCK, CAPTURE\_LATEST and PING alike, not just captures. `open()` is the exception. The priority micro-benchmark found that a deadline set before `open()` does not reach the message `open()` sends to `camd` (`results/bench/checks.txt`, `check_open_timeout`): `open()` first asks the process manager which server owns `/dev/cam0`, and that call uses up the one-shot deadline. So a `camd` that hangs while a client is opening it holds that client until `superd`'s ping fails and `superd` kills it: at most the ping interval plus the ping deadline plus the restart, the same bound as the reply-blocked case under "Camera hang". `open()` only happens at start-up and on reconnect after `camd` has died, never mid-sweep, so this delays the next tile, not a sweep in progress. The README states this limit, and measurement 5's hang faults include it.

**A slow frame is a missed frame, not a camera fault.** Each capture has a deadline of about two frame periods. `focusd` judges lateness from the frame's age in the reply, not only from whether the send timed out. That matters because `camd` has one thread: a request it has already received comes back late but successful, since `camd` only sees the unblock after it has replied. Either way, a late frame counts as one missed frame, is not scored, and the sweep carries on. `focusd` abandons the sweep only on a server-gone error or after K = 3 late frames in a row. Late frames, timeouts and faults are reported as separate counts. Without this, a slow `camd` in the inheritance-off run would look like a crash and repeat tiles, mixing the fault path into the experiment. The priority micro-benchmark confirms this ordering.

**Every process uses one clock.** All times come from `clock_gettime(CLOCK_MONOTONIC)`. `ClockCycles()` (named in the handover) is avoided unless it is checked to be stable under QEMU.

**`focusd` never touches the disk or the network mid-sweep.** Per-frame records go into memory and into a shared stats ring. The CSV is written after the sweep ends. The same holds for `camd`'s and `staged`'s logs: both run at `focusd`'s priority while serving it, so their rows stay in memory for the whole run and go to disk only when the process is stopped, which `run_matrix` does between configs. A `camd` killed by an injected fault loses its frame log, but writes its `fault_start` row to disk first; measurement 5 needs only that row.

**`scand` saves progress atomically.** It writes a temporary file, flushes it to disk (`fsync()`), then renames it over the old one. A crash mid-write therefore never leaves a half-written progress file.

**`superd` is `camd`'s parent.** It starts `camd` with `posix_spawn()`, so it learns of its death through ordinary child-exit notification, which works whatever the exact 8.0 death-pulse API turns out to be (item 37). For hangs it pings `camd` every 500 ms, each ping with a 2 s deadline. It is the highest priority so a busy system can never starve the watchdog; it is idle almost all the time.

**`superd` has one loop and three helper threads.** One thread waits in `waitid()` and turns each child exit into a pulse on `superd`'s own channel. A third waits for the stop signals (SIGTERM, SIGINT) and turns them into a message to the loop, as every ClearSweep process does. A second thread sends the pings, because a ping is a blocking send that can take up to 2 s, and the main loop must stay free to receive. It reports each missed ping as a pulse too. So one receive loop handles exits, ping results and WAIT\_CAMERA\_OK, and nothing is handled in a signal handler. With inheritance on, each ping is served at 60, ahead of `focusd`'s captures; it is tiny, it happens in every condition, and the ping count goes in every CSV so its effect on measurement 3 can be checked. `superd` publishes the count in a small read-only shared-memory counter, and every CSV writer records it as a closing line when the file is written, after any sweep, so no message is added to `focusd`.

**`superd`'s ping deadline is longer than any AI burst.** With inheritance off, `camd` can be kept off the CPU for one whole `inspectd` compute burst. The 2 s deadline must stay well above the longest burst in the load sweep, or `superd` would kill a healthy `camd` mid-experiment. Each run logs the longest burst so this can be checked.

**Clients reconnect only when `camd` is gone.** `focusd` and `inspectd` follow one rule: on a server-gone error from `/dev/cam0`, close it, reopen with backoff (10 ms, doubling up to 1 s), and send GET\_CLOCK again, because the new `camd` has a new t\_0. A timeout or a late frame is never a reason to reconnect. The exact server-gone error codes are named once the priority micro-benchmark finds them. `inspectd` retries forever. `focusd` reports CAMERA\_FAULT for the sweep in progress and reconnects on the next request.

**`camd` counts missed frames per client.** The count lives in the state `camd` keeps for each open connection, so `inspectd`'s requests never reset `focusd`'s count.

**`inspectd` sits above `camd`'s own priority.** Priority inversion needs three levels: a high-priority client, a low-priority server, and a middle load that keeps the server off the CPU. `inspectd`'s maths at 20 is that middle load against `camd`'s base of 10. Without this ordering, turning inheritance off would show nothing. Its workload is repeated filtering passes over each frame: synthetic, and labelled so (item 40).

**`focusd`, `camd` and `inspectd` share one core.** With several virtual CPUs, `inspectd` could run on another core and never compete (item 13). Pinning all three to one core with a runmask keeps the contention real on any image, and adds another QNX feature to the evidence table.

**`httpd` is plain sockets, one thread, low priority.** The stats stream uses Server-Sent Events: one-way text over HTTP that a browser reads with no extra library. If the AI load slows the dashboard, that is acceptable; it must never slow the loop.

### Code layout

- `include/clearsweep.h`: every `devctl` command number and struct, shared by all processes.
- `lib/motion/` and `lib/focus/`: the stage model, the four C focus metrics, the dark-frame guard and the peak fit, in plain C with no QNX calls. They build with gcc on Ubuntu too, so they get host unit tests and can run in GitHub Actions without a QNX licence (item 34).
- `src/<process>/`: one folder per process, holding the thin QNX layer.
- `bench/`: the stand-alone priority micro-benchmark, which the codelab grows from. `tools/` (convert, analysis plots, README table generator), `dashboard/`, `secpol/`, `codelab/`, `results/`. The converted frames are never committed: the repo ships `convert.py`, the download steps and the CC BY 4.0 credit instead.

## How the processes interact

Requests always flow from client to server, and each server runs at its caller's priority. So when `focusd` (50) asks `camd` for a frame, `camd` runs at 50, and when `camd` then asks `staged` for a position, `staged` runs at 50 too. The chain inherits all the way down.

&#91;embedded content: who calls whom · 7 processes\]

### Every message, in one table

| From → to | How | Carries | Who waits |
| --- | --- | --- | --- |
| `scand` → `staged` | `devctl` on `/dev/focus`: MOVE\_XY | tile number | `scand`, briefly |
| `scand` → `focusd` | `MsgSend` via `name_open()` | method, z range, speed | `scand`, until the autofocus finishes |
| `httpd` → `focusd` | `MsgSend` | the same request, from `POST /autofocus` | `httpd`'s request; BUSY at once if a sweep is running |
| `focusd` → `staged` | `devctl` on `/dev/focus`: MOVE, SWEEP, GET\_POS | target, speed; reply: the commanded plan (start time, start z, speed, acceleration, end time) or reported z | `focusd`, briefly: `staged` replies at once |
| `focusd` → `camd` | `devctl` on `/dev/cam0`: GET\_CLOCK, with a deadline | reply: t\_0, T | `focusd`, up to its deadline |
| `focusd` → `camd` | `devctl` on `/dev/cam0`: CAPTURE\_LATEST, with a deadline of about two frame periods | reply: frame number, camera timestamp, age when handled, missed count for this client, slot. No z. | `focusd`, up to its deadline (see "Camera hang" for the one exception) |
| `camd` → `staged` | `devctl` on `/dev/focus_sim`: POS\_AT(t) | reply: true z, tile | `camd`, briefly |
| `inspectd` → `camd` | `open()` (bounded by `superd`, see above), then GET\_CLOCK and CAPTURE\_LATEST with deadlines | as for `focusd` | `inspectd` |
| `superd` → `camd` | PING, with a 2 s deadline | nothing | `superd` |
| `scand` → `superd` | `MsgSend`: WAIT\_CAMERA\_OK | nothing; reply comes after a fresh ping succeeds | `scand` |
| `superd`'s exit thread → `superd` | pulse, after `waitid()` returns | which child died | nobody |
| `csctl` → `camd` | FAULT | crash, or hang for N s | `csctl` |
| `focusd` → `httpd` | shared stats ring | per-frame records | nobody: one writer, readers never block it |

### Flow A: one ClearSweep autofocus at tile k

1. `scand` moves the stage to tile k (MOVE\_XY to `staged`).
2. `scand` sends AUTOFOCUS to `focusd` and stays reply-blocked until the result comes back. This gives "call autofocus and wait" for free.
3. `focusd` sends SWEEP (z start, z end, speed) to `staged`. `staged` stores the plan and replies at once with the commanded plan: start time, start z, speed, acceleration and end time.
4. `focusd` sends GET\_CLOCK to `camd` for t\_0 and T, then starts its timer: one pulse just after each frame time.
5. On each pulse, `focusd` drains any extra queued pulses and sends CAPTURE\_LATEST to `camd`, with a deadline of about two frame periods. `camd` asks `staged` for the true z at t\_k, picks the image by it, and replies with the frame number, timestamp, age and slot. All of this runs at 50. A frame number already seen is skipped. A frame is late if its age is past the deadline, whether the send timed out or the reply simply came back late; a late frame counts as one missed frame and is not scored. The sweep stops only on a server-gone error or 3 late frames in a row.
6. `focusd` computes the frame's z from its timestamp and the commanded plan, reads the frame from shared memory, runs the dark-frame guard, scores it, and records z, score and timings.
7. When the planned end time passes, `focusd` fits a parabola to every frame that scores above a threshold (a set fraction of the way from the sweep's lowest score to its highest), not just the top three to five. On a blood tile several frames show the same plane and score exactly the same, so a fit through only the top few could land on copies of one image and look flat. If the best score is the first or last frame, or the curve is too flat to fit, the status is EDGE, because the fit would only be guessing beyond the data. If one side of the best frame has no frame above the threshold, the nearest frames on that side are added, so the parabola always has points on both sides of the peak. A fitted peak outside the frames' z range is also EDGE, and fewer than 3 frames passing the dark-frame guard is LOW_SIGNAL.
8. If the status is OK, `focusd` moves just below the peak, then up to it. The final approach is always upward, so backlash is taken up the same way every time.
9. `focusd` replies to `scand` with the peak z, frames used, frames missed, capture timeouts, time taken and a status (OK, EDGE, LOW\_SIGNAL or CAMERA\_FAULT). Then it writes the per-frame CSV.
10. `scand` saves progress (atomically) and moves to tile k+1. On EDGE it first widens the z range by half on each side and retries the tile once; if it is still EDGE, it flags the tile, as for LOW\_SIGNAL.

### Flow B: the OpenFlexure-style sweep baseline

The same as Flow A, except `focusd` reads time and reported z (GET\_POS) only once before the sweep and once after it ends. It gives each frame a z by straight-line interpolation between those two readings at each frame's timestamp, as their v3 code does. It uses the same camera timestamps as Flow A. Its error comes from acceleration at each end, backlash, drift and the timing knobs above; that is measurement 4. It picks the peak with the same parabola fit as Flow A, so the two differ only in how they assign z; OpenFlexure's own code takes the single highest-scoring frame, and the README says so. To keep "written from scratch" easy to defend, `autofocus.py` is read once (item 36), its method is written down in plain words with a citation, and the baseline is then written from those notes with their GPL code closed.

A second variant, "Flow B, ramps dropped", is the same but throws away the frames taken while the stage speeds up and slows down, using the same acceleration value as ClearSweep's plan. It answers the obvious question of why OpenFlexure would not just do that, and keeps measurement 4 fair.

### Flow C: the stop-and-go baseline

`focusd` visits 9 z positions 0.5 µm (10 steps) apart, centred on the sweep's centre: the smart-stack stepping the blood dataset itself was recorded with (`docs/notes/stop-and-go.md`). At each, it sends MOVE; `staged` replies with the arrival time; `focusd` sleeps until arrival plus a settle time of 0.05 s, captures one frame and scores it with Brenner. 0.05 s is the shortest sourced settle time, so stop-and-go is as fast as it honestly can be and a ClearSweep win on time cannot come from a slow baseline. The peak is picked with the same parabola fit as Flow A, so the methods differ only in how they move.

### Flow D: AI load and priority inheritance

`inspectd` loops: CAPTURE\_LATEST from `camd` at 20, then heavy maths on the frame, then again. When `focusd` sends while `camd` is serving `inspectd`:

- **Inheritance on (normal):** `camd` is boosted to 50, finishes `inspectd`'s request quickly, then serves `focusd`.
- **Inheritance off (`_NTO_CHF_FIXED_PRIORITY` on `camd`'s channel):** `camd` stays at 10. `inspectd`'s maths at 20 keeps pre-empting it, so `focusd` waits and frames are missed.

Measured for each case: `focusd`'s wait per capture, frames missed per sweep, and the error in the fitted peak. As a side result, the z error a frame would get if it were tagged naively, with the time `focusd` handled it rather than the camera's timestamp, shows why tagging at the source matters under load. This is a comparison with naive tagging, not with OpenFlexure, which also tags at the sensor.

How big the effect is depends on how long `inspectd` computes per frame, and that is a value I choose. To show the result is not tuned, measurement 3 sweeps it at 0.5×, 1×, 2× and 4× T and plots missed frames against load for both settings. It also reports what inheritance costs when it is on: the time `focusd` waits behind one `inspectd` request.

### Flow E: data, from dataset to dashboard

1. On Ubuntu, `tools/convert.py` unzips the OpenFlexure stacks and writes each plane as an 8-bit grey raw file, plus `index.txt` (stack, tile x and y, plane, absolute stage z in steps and in µm, width, height, file) for C and `index.json` for people. Each blood tile's x, y and plane heights are its real stage positions, read from its folder name, its file names and its `data.json`, never renumbered from zero. A plain text index means no JSON library in C.
2. A chosen subset of stacks is copied into the QEMU image (method to find during setup).
3. The supervisor, `superd`, loads the stacks listed in `stacks.conf` into the shared frame store before it first starts `camd`, and sets the ready flag last.
4. `camd`, `focusd` and `inspectd` map the store read-only and read frames by slot.
5. `focusd` writes each frame's record to the stats ring during the sweep, and the full CSV to `results/` after it.
6. `httpd` reads the ring and streams it to the browser dashboard: live focus curve, frames and time to focus, latency histogram, scan progress.
7. CSVs are copied back to Ubuntu, where Python scripts make the plots for the README. Every CSV starts with a header giving the git commit, the config, the QEMU arguments, KVM on or off and the vCPU count. A script builds the README's results tables straight from `results/`, so no number is copied by hand.

## When things fail

A camera crash or hang costs one repeated tile and the time `camd` takes to restart; nothing else is lost. Three rules make that true: only `superd` restarts things, only `scand` decides what to redo, and `staged` (which holds the position) is never restarted.

### Camera crash

1. `camd` dies. The kernel unblocks any client waiting on it, so `focusd`'s CAPTURE\_LATEST returns an error at once. (The exact error code in 8.0 is to be checked.)
2. `superd`, as the parent, is told of the death and starts a new `camd`. The new one reattaches the frame store and registers `/dev/cam0` again. It needs nothing from anyone, because it held no state.
3. Because the send returned an error, `focusd` abandons the sweep and replies to `scand` with status CAMERA\_FAULT. It does not retry by itself, so there is only one place that decides what to redo. It reconnects to the new `camd` on its next request.
4. `scand` sends WAIT\_CAMERA\_OK to `superd`. `superd` always sends a fresh ping, with its 2 s deadline, before it replies; it never answers from an older ping result. If the fresh ping fails, `superd` kills and restarts `camd` and replies once the new one answers. This stops `scand` repeating a tile against a `camd` that is still hung, which would repeat the tile more than once.
5. `scand` repeats the same tile from the start. The stage has not moved, because `staged` was never touched. A half-finished sweep has a gap in its focus curve, so repeating it is simpler and more honest than patching it.
6. Logged: time of fault, time `camd` was back, time the scan resumed, and which tile was repeated. These feed measurement 5.

### Camera hang

1. `camd` is alive but stops replying.
2. `focusd`'s captures time out. Each timeout counts as a missed frame; after 3 in a row, `focusd` abandons the sweep and sends CAMERA\_FAULT to `scand`.
3. `superd`'s ping misses its 2 s deadline. `superd` kills `camd` (`SIGKILL`), and from here it is the crash case.

There are two deadlines on purpose. `focusd`'s is short, so a slow frame costs one missed frame and a hang is noticed within a few frames. `superd`'s is long, so a slow but healthy `camd` is not killed by mistake. If the camera was only slow, `superd` replies to WAIT\_CAMERA\_OK straight away and the tile is simply repeated.

**One exception, to check with the priority micro-benchmark.** Resource-manager channels are normally created with `_NTO_CHF_UNBLOCK`. On such a channel, a client whose message the server has already received stays reply-blocked until the server replies, even after its `TimerTimeout()` fires. So if `camd` hangs while holding `focusd`'s own request, nothing frees `focusd` until `superd`'s next ping fails and `superd` kills `camd`. The worst case is the ping interval plus the ping deadline plus the restart: 500 ms + 2 s + the restart time, which is measured in measurement 5. The plan claims only that bound, not that the controller is never stuck. When `camd` is slow rather than hung, it only sees the unblock after it has replied, so the reply arrives late but successful; `focusd` catches that from the frame's age and counts it as missed. The fault injection's hang is applied at both points (before and after receiving a request), so the demo shows both cases.

### Other faults

| Fault | What happens | Why |
| --- | --- | --- |
| `scand` crashes | On restart it reads the progress file and starts at the first tile not marked done. The tile in progress is redone. Tested by killing and restarting `scand` by hand; having `superd` watch it too is a small extra if time allows. | The atomic progress file is what makes this safe. |
| Whole QEMU guest restarts | Same as above, if the progress file is on storage that survives a reboot. | Whether the image has persistent writable storage is to be checked in setup. |
| Too many dark frames in a sweep | Frames below the mean and grey-level thresholds are rejected and counted. If too many are rejected, the result is LOW\_SIGNAL and `scand` flags the tile rather than guessing. | OpenFlexure #129 reported blank frames; one near-black frame is enough to fool normalised metrics. |
| Focus peak at the edge of the sweep, or a flat curve | The result is EDGE. `scand` widens the range by half on each side and retries once, then flags the tile. | A parabola through the first or last frames extrapolates. |
| `camd` slow but alive | Late captures count as missed frames; the sweep carries on. | A slow frame is not a fault. |
| `focusd` crashes | Not handled automatically. `scand`'s call fails, and the scan stops with a clear error. | Stated as a limit in the README. |
| `staged` crashes | Not handled. A real stage would need re-homing after this. | Stated as a limit. |
| `superd` crashes | Nothing restarts it. | Stated as a limit. |

### Fault injection for the demo

`csctl fault crash` makes `camd` call `abort()`. `csctl fault hang 5` makes it stop replying for 5 s, either before it receives the next request or while it holds one. Any of these can be armed for a given tile, such as tile 40 of 100. Only `csctl` may send FAULT. The README will say these faults are injected on purpose into a simulated camera, which is less realistic than real driver faults.

## Measurements

Measurements 1 to 5 are the core, and the rest are dropped first. Measurement 1 is in the core because it is the host unit tests that the focus library needs anyway, so it costs almost nothing. The definitions come from the handover; the runs, statistics and claim rules are fixed before the measurement runs start. A claim rule says what result lets the README claim something. If a result misses its rule, the README reports the result as measured and makes no claim.

**The loop's focus metric is chosen once, before `focusd` is built, and then used by all three methods.** The offline half of measurement 6 (task 19) decides it by a rule fixed in advance in `docs/notes/decisions.md`: Brenner stays unless another C metric beats it on all three of accuracy, robustness and speed. In measurements 2 to 5, Flow A, Flow B and Flow C all score frames with that one metric, so any difference between them comes from how they move and assign z, not from the metric. No method is run with OpenFlexure's JPEG-size metric, because the frames are grey; JPEG size appears only in measurement 6, as a labelled approximation. Measurement 6's QNX half (ms per frame on QNX, then the top two inside the sweep) runs after the freeze, so it is reported on its own and cannot change the metric the loop uses. Brenner's two citations come from the handover's metric table (Costa et al. 2019 for malaria thick smears, Qiu et al. 2013 for blood scanning); item 33 marks parts of them as unconfirmed, so both are checked before the README cites them.

**Repeats.** Measurements 2, 3 and 4 each run as 3 independent repeats. Each repeat uses its own random seed, the condition's base seed plus the repeat number, for the jitter and for the stage's drift alike, and the seed is written in every CSV header so any run can be reproduced exactly. Without that, 3 repeats with one seed would give almost the same numbers, and the no-overlap rule would pass whatever the real difference. A claim needs the p95 values of the 3 repeats for one condition to lie wholly apart from those of the other condition. With 3 repeats a side, that can still happen by chance about 1 time in 20, so each measurement names in advance the one comparison a claim is made on; everything else is reported without a claim.

| # | What it measures | Conditions | Runs per condition | Statistics | A claim is allowed if |
| --- | --- | --- | --- | --- | --- |
| 1 (core) | Each of the four C metrics (Brenner, Tenengrad, normalised variance and OpenFlexure's Laplacian), and the peak fit, on synthetic blur sweeps with a known best frame (host unit tests, labelled synthetic). Half the sweeps repeat each plane over 1 to 2 frames, as a sweep across a blood tile does, so the fit is tested on tied scores | 4 metrics | 20 synthetic sweeps | frames off from the known best | every metric is within 1 frame on every sweep, and no repeated-plane sweep is wrongly called EDGE; otherwise fix it before `focusd` is built |
| 2 (core) | Stop-and-go (Flow C), OpenFlexure-style sweep (Flow B) and ClearSweep (Flow A), all with the loop's metric, on blood tiles: frames to focus, time to focus (ms), final focus error (µm from true z). Focus error here is limited by the plane spacing (about 0.5 µm), so it is reported but not compared; accuracy is compared only on zea, in measurement 4 | 3 methods × backlash on/off | 3 repeats of a 20-tile scan | median and p95 of time; median and p95 of absolute error | claim made on time to focus, ClearSweep vs stop-and-go, backlash on: the p95s of the 3 repeats do not overlap |
| 3 (core, carries the pitch) | `focusd`'s wait per capture, frames missed per sweep (late frames and timeouts apart), peak error (µm), `superd` ping count; side result: the extra z error if frames were tagged naively, with the time `focusd` handled them instead of the camera's timestamp | no `inspectd`; then `inspectd` at 0.5×, 1×, 2× and 4× T compute, each with inheritance on and off (9 conditions) | 3 repeats × 10 sweeps; more sweeps per repeat if that gives under 1,000 captures | median, p95, p99 and max wait; mean missed frames per sweep; missed frames plotted against load | claim made on p95 wait, inheritance off vs on: at 2 or more load levels, the 3 off p95s all sit above the 3 on p95s; the cost with inheritance on is reported either way |
| 4 (core, a modelling check) | On zea: per-frame z error against true z, peak error, and usable frames per sweep (frames inside the stack that a method keeps and scores): ClearSweep's z from timestamp and plan vs Flow B's two-point interpolation vs Flow B with the frames taken during the speed-up and slow-down dropped. Each sweep's error is split into its constant shift and what is left after removing it | 3 methods × 3 acceleration values (no ramp, 25 and 100 µm/s²) at the moderate timing setting; plus the none and large timing settings at 100 µm/s² (15 conditions) | 3 repeats × 10 sweeps | median and p95 absolute error (µm), for the shift and the remainder separately; median usable frames per sweep | claims made only at the moderate timing setting and 100 µm/s²: on z error, ClearSweep vs plain Flow B (ClearSweep's 3 p95s all sit below Flow B's); on usable frames per sweep, ClearSweep vs ramps-dropped (ClearSweep's 3 medians all sit above). ClearSweep is not expected to beat ramps-dropped on z error, since both keep nearly the same z for the frames they share. The README says the size of each gap depends on the acceleration chosen and shows all of them |
| 5 (core, carries the pitch) | Time from fault to the scan moving again; tiles lost; tiles repeated for faults (EDGE retries counted apart) | crash, hang before receive, hang while holding a request; all at tile 10 of 20 | 5 runs each | median and max time to resume; counts | every run finishes with 0 lost tiles and exactly 1 fault repeat per fault |
| 6 | The five-metric test (Brenner, Tenengrad, normalised variance, OpenFlexure's Laplacian, and JPEG size computed on the host from the grey frames as an approximation of OpenFlexure's colour encoder): Sun et al. criteria against a by-eye sharpest plane on about 20 stacks; ms per frame in C on QNX for the four C metrics; then the top two inside the sweep | 5 metrics | each stack once; timing over 1,000 frames | per criterion; median ms per frame | offline half: picks the loop's metric by the fixed rule, before `focusd` is built; QNX half: reported as measured, separately |
| 7 (stretch) | The same sweep on Linux in QEMU, same CPU and RAM, IPC swapped for POSIX, same load | QNX vs Linux | as measurement 3 | as measurement 3 | only if well ahead |

**What carries the pitch.** Now that both sweep methods share the same timestamps, measurement 4 only tests how much modelling the speed-up and slow-down matters, and the answer depends on an acceleration value with no source (item 25). So it is presented as a modelling check run at three accelerations, not as the headline. The headline results are measurements 3 and 5, because they are the QNX-specific ones. The firmware gives no real acceleration: by default the board does not ramp at all (`docs/notes/camera-and-stage.md`). So the three values are no ramp (the firmware default) and two assumed values, 25 and 100 µm/s². Claims are made at 100 µm/s², and the README says that with the default board settings there is no ramp, so ClearSweep's modelling only helps stages that accelerate.

**How long runs take.** Time per tile is measured once `focusd` works. The experiments run on 20-tile scans, not 100, so a condition takes minutes rather than hours. In all, measurements 2 to 5 come to about 1,380 sweeps or tiles: 360 for measurement 2, 270 for 3, 450 for 4 and 300 for 5. If that figure shows the runs will not fit in the time set aside for them, the run counts are cut before any measurement is.

**Runs are unattended.** Each condition is one config file in `configs/`, setting inheritance on or off, `inspectd`'s load, the three timing knobs, the acceleration, backlash, the method and the base seed. Config reading is built into each process as it is written, so the last step only adds `tools/run_matrix`: a shell script run in the guest that goes through the configs one by one, restarts all the processes with each, runs the sweeps or scan, and stamps and collects the CSVs. Restarting `staged` between configs is fine: "`staged` is never restarted" means during a scan, not between runs. The script is dry-run with one sweep per condition first, and the measurement runs go overnight where they can, so they do not compete with anything else on the host.

**One stuck run cannot waste a night.** `run_matrix` gives each config a time limit (a few times its expected length from the dry run). A config that runs over is killed, logged as failed, and the script moves on to the next one. It prints a line to QEMU's serial console after each sweep, and a small watchdog script on the host restarts QEMU if no line has appeared for 10 minutes. After a restart, `run_matrix` skips configs that already have stamped CSVs, so the night resumes where it stopped. Failed configs are listed in the morning and rerun if there is time.

**Guest setup for every run.** QNX 8.0 x86\_64 in QEMU with 2 vCPUs: `focusd`, `camd` and `inspectd` pinned to core 0 with a runmask, everything else free. Guest RAM starts at 2 GB. One 832 × 624 8-bit grey frame is about 0.5 MB, so the whole frame store is about 510 MB (see "Data: which stack does which job"). Every CSV records QEMU version, host CPU, KVM on or off, vCPU count and guest RAM.

**The frame period T is 1/30 s (about 33.3 ms), a sourced value, not an assumption.** 30 frames per second is OpenFlexure's own default: in the merge request that added stream bitrate controls to their server, the developer says that camera acquisition runs at 30 frames per second by default. The stream's default resolution of 832 × 624 is set in the server's `camera/pi.py` at v2.11.0 (in that merge request it is only one menu option). The README cites that merge request, !106 on gitlab.com/openflexure/openflexure-microscope-server, for the frame rate, and `camera/pi.py` for the resolution; `docs/notes/citations.md` records both. Two caveats go with it. First, that is the older, v2-era server. The v3 server also asks for 30 frames per second, but its default camera mode may cap the stream at about 21; that is an inference, not a measurement, and an unchecked reading of the dataset's own sweeps in m05's handoff also fits 30. So T stays at 1/30 s, and the README notes the difference. Second, 30 frames per second is the rate the camera captures at, not a promise that every frame reaches the controller: the same thread says detailed samples can push past the bitrate limit so the GPU outputs incomplete frames. That fits the dark-frame guard and gets a line in the README. (Item 26.)

What T sets elsewhere: the capture deadline (about 2 frame periods) is about 67 ms; 3 late frames in a row is roughly 100 to 200 ms; the `inspectd` load sweep (0.5× to 4× T) is about 17 to 133 ms per frame; and `superd`'s 2 s deadline is about 15 times the longest AI burst, so that margin holds.

### Data: which stack does which job

Three parts of the OpenFlexure autofocus dataset (University of Bath, CC BY 4.0) are used. Every frame is converted to 832 × 624 grey, the size of OpenFlexure's stream. The blood tiles come only as full-resolution JPEGs (about 4.5 MB each, 9 per tile, each file named by its z height in steps, plus one `data.json` per tile), so the converter shrinks them by averaging blocks of pixels (a box filter) and reads them straight from the zip without unpacking it. zea and USAF do include smaller copies: each plane comes as `<z>_HD.jpeg` and `<z>_SD.jpeg`, and the converter uses the `_SD` ones, checking they are 832 × 624. So the blood tiles are shrunk by the converter and the other two by OpenFlexure's own pipeline; scores are only ever compared within one stack, so the difference does not affect any measurement.

| Stack | What it is | Planes | Spacing | Range | Used for |
| --- | --- | --- | --- | --- | --- |
| tile\_example | Thick blood smear at 100× oil: 100 tiles in folders named by x\_y position, real red blood cells | 9 per tile | 10 steps | 80 steps, about 4 µm | The scan: measurements 2, 3 and 5, and the demo |
| zea/8 | Zea seed at 40× | 100 | 20 steps | 1,980 steps, about 99 µm | Measurement 4, and any sweep that needs room to speed up and slow down |
| USAF/11 | USAF test target at 40× | 20 | 50 steps | 950 steps, about 48 µm | A second sample for measurement 4; first bring-up of `focusd` |

The micrometre figures use 0.05 µm per step, confirmed by the z-step measurements the dataset links to: 50.06 ± 1.51 nm per step (`docs/notes/camera-and-stage.md`).

**What a sweep sees on a blood tile.** A blood tile holds only about 4 µm of images, and the neighbour check found that the sample's tilt moves focus by more than that between tiles: 93 of 99 neighbouring pairs are more than 2 µm apart (`results/neighbour_check.md`). So a sweep centred on the last tile's focus would usually miss the next tile's images. Instead, every blood-tile sweep is centred on the middle of that tile's own stack. `scand` can also add a drift-tracking offset (how far focus has moved since the scan's first OK tile), so the window follows the stage's drift; it is tested under a stress drift and off for the measurements, where at the measurement drift it did not help (`docs/notes/decisions.md`, "Drift tracking"). That borrows OpenFlexure's recorded focus, because OpenFlexure centred each stack on its own autofocus result, and the README says so plainly. It does not touch the headline results: measurements 3 and 5 do not depend on how a sweep finds focus, measurement 2 compares time to focus from the same start for every method, and accuracy is judged only on zea, where a sweep can start away from focus. Blurred synthetic planes beyond the stack exist only to test EDGE's widen-and-retry on zea, in a labelled test that never feeds a measurement. Frames from outside the stack that nobody scores show the nearest edge plane. No claimed number rests on a made-up image.

Three things make short sweeps on a blood tile work:

1. **Backlash is taken up before every sweep.** The default backlash, 6.9 µm, is more than the whole stack. If the stage moved down to the start and then swept up, the true z would not move for the first 6.9 µm of commanded travel, so a 4 µm sweep would see a still stage. So before each sweep `focusd` moves more than the backlash below the start, then up to the start, and scores no frames during that move. All three methods do it, stop-and-go included, so none gains from it.
2. **There are enough frames inside the stack.** At 30 frames a second a sweep gives 30 ÷ speed frames per µm, so 10 µm/s gives about 12 frames across 4 µm, fewer after the speed-up and slow-down. Every sweep method uses this one speed, 10 µm/s, so they differ only in how they assign z. OpenFlexure's own sweeps run at the board's maximum, 50 µm/s by default, which would give about 2 frames across a blood tile; the README says so.
3. **Every tile's start is stated.** Each sweep's centre is its tile's stack middle, read from `index.txt`, and the README says so.

Three side effects follow.

- **EDGE means something different on a blood tile.** With the sweep confined to the tile's own stack, EDGE means the focus is not in the data at all, so `scand` flags the tile at once instead of retrying. Widen-and-retry stays for zea and USAF, and is tested against the synthetic tails above.
- **The OpenFlexure baseline is narrowed on the scan.** OpenFlexure's real sweeps are much wider than a tile: the tiles' `data.json` files record the smart stack's approach and calibration sweeps, about 530 and 2,600 steps, and v3's fast autofocus defaults to 2,000 steps (`docs/notes/flowb-method.md`), against an 80-step stack. So on the scan, Flow B is their method confined to the stack, and the README says so. The unconfined comparison is measurement 4 on zea. The "large" timing setting is sized so the end frames stay inside the stack.
- **`camd` never tells `focusd` that a frame came from outside the stack.** That would reveal the true position, which the design forbids. `camd` writes the flag in its own log only, and the analysis drops or flags any scored sweep with a frame more than half a plane spacing beyond the stack. Closer than that, the edge plane is still the nearest recorded plane, so the image is exactly right. Option 2 frames are otherwise only seen by `inspectd`, during take-up moves and between tiles.

**Guest RAM is enough.** 100 tiles × 9 planes plus 120 zea and USAF planes is about 1,020 grey frames at about 0.5 MB each, so about 510 MB, which fits in 2 GB with room to spare.

**Every tile sits at its real stage height.** If tiles were stored relative to their own stack (0 to 4 µm), every tile's focus would sit near the middle, starting from the last tile's focus would always be close, the neighbour check would always pass, and the sweep would in effect be told the answer, the same leak the design forbids elsewhere. So `index.txt` stores absolute stage z, `staged` places each tile at its recorded height, and the neighbour check uses those heights. Each sweep is centred on its own tile's stack middle (see "What a sweep sees on a blood tile"), which borrows OpenFlexure's recorded focus, and the README says so. The absolute heights still matter: they kept the neighbour check honest and give `staged` real positions.

**Peak error on blood tiles is limited by the plane spacing.** Planes are about 0.5 µm apart and a sweep gives about 12 frames, so the replayed image cannot resolve focus better than about one plane. Blood tiles are used for time, missed frames and recovery; accuracy is compared only on zea.

**`scand` scans in snake order.** The tiles form a grid. A raster scan jumps back across the row at the end of each row, so consecutive tiles would be far apart and focus could change a lot. `scand` alternates direction on each row instead, and the neighbour check uses the same order. The tiles' `image_index` cannot give OpenFlexure's own order, so no comparison is made.

## QNX behaviour to confirm with the priority micro-benchmark

The micro-benchmark checks that `_NTO_CHF_FIXED_PRIORITY` turns inheritance off on `camd`'s channel and keeps `focusd` at 50 on its own; the runmask call in 8.0; the allowed priority range for non-root processes; how `TimerTimeout()` behaves on a channel with `_NTO_CHF_UNBLOCK`, for a client that is send-blocked and one that is reply-blocked, and that a slow single-threaded server replies before it sees the unblock; that a timeout set before `open()` covers its message; which error codes a client gets when its server dies, so the reconnect rule can name them; and that a named shared memory object survives the crash of a process that mapped it. 
