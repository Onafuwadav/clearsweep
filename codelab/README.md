# Codelab: priority inversion and inheritance on QNX

Five short steps, about half an hour, each one a small C program you run in the QNX guest. You
will see QNX message passing, a priority inversion, priority inheritance making it go away, the
one case where turning inheritance off is the right call, and a deadline on a message. The same
ideas run ClearSweep, and the last section shows where.

The codelab needs no OpenFlexure dataset and no `data/` folder. Its programs live in `codelab/`,
apart from `bench/`, so following it never changes the measured benchmark.

## Before you start

You need what the main [README](../README.md#prerequisites) lists, except the dataset: Linux on
x86-64 with KVM, QEMU, and the QNX SDP 8.0 (at `~/qnx800`, or set `QNX_SDP`). Then, once:

```bash
make image
```

That builds the QEMU guest's disk with the SDP's `mkqnximage`. Each step below builds the
programs (`make codelab`), starts the guest if it is not running, copies the programs in and runs
one step. When you are done:

```bash
make guest-stop
```

Every program pins all its threads to core 0 and gives each one a `SCHED_FIFO` priority, so on a
single core the higher-priority thread that is ready always runs, and equal priorities never take
turns. Higher numbers win. The priorities match ClearSweep's: a client at 50 (like `focusd`), a
server at 10 (like `camd`) and a CPU hog at 20 between them (like the AI load `inspectd`).

Each step ends with a `verdict:` line that the program decides by its own check, with the limit
and its reason written next to it in the code. The numbers you see come from your machine and
change a little from run to run; the verdicts should not.

## Step 1: message passing

**What it shows.** In QNX, processes and threads talk by sending messages through the kernel. A
server makes a *channel* and waits on it; a client *connects* to the channel and *sends*. The
client stays blocked until the server *replies*, so a request and its answer are one call for the
client.

**The code.** The server thread waits in `MsgReceive()`, which returns a receive ID naming the
client it got the message from, and answers with `MsgReply()`:

`codelab/message.c:24-41`

```c
    for (;;) {
        struct request req;
        struct _msg_info info;
        // Blocks until a client sends; rcvid names that client, which stays blocked until replied.
        rcvid_t rcvid = MsgReceive(chid, &req, sizeof req, &info);
        if (rcvid == -1) {
            perror("server: MsgReceive");
            return NULL;
        }
        if (rcvid == 0)
            // a pulse, not a message: nobody waits for a reply
            continue;
        printf("  server: received %u from thread %d; replying\n", req.n, info.tid);
        struct reply rep = { .n_squared = req.n * req.n, .sender_tid = info.tid };
        // Copies rep into the client's reply buffer and unblocks it; the server does not wait.
        if (MsgReply(rcvid, EOK, &rep, sizeof rep) == -1)
            perror("server: MsgReply");
    }
```

The client makes the channel, connects to it with `ConnectAttach()` and sends with `MsgSend()`,
which only returns once the reply has been copied into `rep`:

`codelab/message.c:50-63`

```c
    // A channel is where a server receives; flags 0 keep QNX's defaults.
    chid = ChannelCreate(0);
    if (chid == -1) {
        perror("ChannelCreate");
        return 2;
    }
    pthread_t tid;
    if (cl_thread(&tid, BENCH_PRIO_SERVER, server, NULL) != EOK) {
        fprintf(stderr, "cannot start the server thread\n");
        return 2;
    }
    // A connection to the channel: node 0 is this machine, pid 0 this process. A side channel
    // keeps it apart from file descriptors.
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
```

`codelab/message.c:73-76`

```c
        int64_t t0 = bench_now_ns();
        // Sends req, then blocks (SEND-, then REPLY-blocked) until the server replies into rep.
        long st = MsgSend(coid, &req, sizeof req, &rep, sizeof rep);
        int64_t t1 = bench_now_ns();
```

**Run it.**

```bash
make codelab-step N=1
```

**What to look for.** The server's and the client's lines take turns: the server prints that it
received each number, and only then does the client print the reply, the number squared. The
time the client was blocked is tiny, a small fraction of a millisecond, because the server had
nothing else to do. The verdict says every reply answered the client's own request.

## Step 2: priority inversion

**What it shows.** A high-priority client (50) needs a low-priority server (10), and a
middle-priority hog (20) is busy then asleep, over and over. The server's channel is made with
`_NTO_CHF_FIXED_PRIORITY`, so the server keeps its own low priority while it works for the
client. Whenever the hog is busy, the server cannot run, so the high-priority client waits on the
hog, which has a lower priority than it. That is priority inversion.

**The code.** The hog is a thread that spins for a set time, then sleeps:

`codelab/codelab.h:90-102`

```c
// A struct cl_hog -> busy and asleep in turn until its stop is set; start it with cl_thread().
static inline void *cl_hog_thread(void *p)
{
    struct cl_hog *h = p;
    while (!h->stop) {
        int64_t t_end = bench_now_ns() + h->busy_ns;
        while (bench_now_ns() < t_end) {
            // spin: hold the CPU without blocking
        }
        bench_sleep_ns(h->sleep_ns);
    }
    return NULL;
}
```

The channel flag is the only difference between this step and the next:

`codelab/inversion.c:58-60`

```c
    // _NTO_CHF_FIXED_PRIORITY: the server keeps its own priority while it serves. Without it,
    // the receiving thread runs at its client's priority until it replies.
    chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0);
```

The client sends one request every frame period of ClearSweep's camera and times each wait:

`codelab/inversion.c:82-94`

```c
    for (int i = 0; i < REQUESTS; i++) {
        bench_sleep_until(t_start + (int64_t)i * BENCH_PERIOD_NS);
        char msg = 1;
        struct reply rep = { -1 };
        int64_t t0 = bench_now_ns();
        if (MsgSend(coid, &msg, sizeof msg, &rep, sizeof rep) == -1) {
            perror("client: MsgSend");
            continue;
        }
        wait_ns[n_ok++] = bench_now_ns() - t0;
        at_own += rep.prio == BENCH_PRIO_SERVER;
        at_client += rep.prio == BENCH_PRIO_CLIENT;
    }
```

**Run it.**

```bash
make codelab-step N=2
```

**What to look for.** The `server:` line says every request was worked on at the server's own
priority. The median wait is small, because about half the requests arrive while the hog sleeps.
But the p95 wait is long, close to a whole hog burst: those requests waited for the hog to finish
before the server could even start. The verdict says the inversion was seen.

## Step 3: priority inheritance

**What it shows.** The same three threads, but the server's channel is made without the flag,
QNX's default. Now, while the server works on a request, the kernel runs it at its client's
priority (50). The hog (20) cannot interrupt it, so the client never waits for the hog. This is
priority inheritance, and in QNX it comes with message passing for free.

**The code.** The same program, run with `inherit`, so `ChannelCreate()` gets no flags. The
server reports the priority it ran at, read with `sched_getparam()`, in its reply:

`codelab/inversion.c:38-40`

```c
        cl_spin(work_turns);
        struct reply rep = { .prio = bench_cur_priority() };
        MsgReply(rcvid, EOK, &rep, sizeof rep);
```

The verdict's limit, with its reason:

`codelab/inversion.c:15-16`

```c
// Inheritance: the wait is the work plus message passing, well under 1 ms (a burst is far longer).
#define INHERIT_P95_MAX_NS   1000000
```

**Run it.**

```bash
make codelab-step N=3
```

**What to look for.** The `server:` line now says every request was worked on at the client's
priority. The p95 wait drops from close to a whole hog burst to under a millisecond: only the
server's own small piece of work and the message passing are left. The verdict says inheritance
held the waits under its limit.

## Step 4: when fixed priority is right

**What it shows.** Inheritance runs a server at its *client's* priority, and that can also pull
a server *down*. Here the server is the important one (50, like ClearSweep's `focusd`) and its
client is not (15, like the web server `httpd`). With a default channel, the server drops to 15
while it works on that request, and the hog at 20 stops it. With `_NTO_CHF_FIXED_PRIORITY` the
server keeps its own 50 and finishes. The flag that caused the inversion in step 2 is the right
choice here.

**The code.** The server works in small chunks and reads the clock after each one; the longest
gap between two reads is the longest time something else had the CPU while it was serving:

`codelab/fixed_server.c:43-51`

```c
        struct reply rep = { .prio = bench_cur_priority(), .longest_gap_ns = 0 };
        int64_t prev = bench_now_ns();
        for (int k = 0; k < WORK_CHUNKS; k++) {
            cl_spin(chunk_turns);
            int64_t now = bench_now_ns();
            if (now - prev > rep.longest_gap_ns)
                rep.longest_gap_ns = now - prev;
            prev = now;
        }
```

The program runs both channels, one after the other:

`codelab/fixed_server.c:108-112`

```c
    // Fixed: the server keeps its 50, so the hog at 20 cannot preempt it while it serves.
    int64_t fixed_median = run_case(_NTO_CHF_FIXED_PRIORITY, PRIO_HIGH_SERVER, &fixed_prio_ok,
                                    &fixed_max);
    // Default: the server drops to its client's 15 while serving, below the hog.
    int64_t inherit_median = run_case(0, PRIO_LOW_CLIENT, &inherit_prio_ok, &inherit_max);
```

**Run it.**

```bash
make codelab-step N=4
```

**What to look for.** On the `_NTO_CHF_FIXED_PRIORITY` line the server worked at 50 for every
request, and its longest time off the CPU is a fraction of a millisecond. On the default line it
worked at 15, and its longest time off the CPU is about one whole hog burst. The verdict says the
fixed channel kept the server at its own priority.

## Step 5: deadlines

**What it shows.** `MsgSend()` waits for as long as the server takes to reply, forever if the
server hangs. `TimerTimeout()` sets a deadline for the *next* kernel call only: if the call is
still blocked when it runs out, the kernel unblocks it with the error `ETIMEDOUT`. If
`TimerTimeout()` itself fails, the send would have no deadline, so the program does not send at
all. The server here answers one kind of message at once and never answers the other, like a
hung camera.

**The code.**

`codelab/deadline.c:33-45`

```c
    const uint64_t deadline_ns = DEADLINE_NS;
    int64_t t0 = bench_now_ns();
    *took_ns = 0;
    // Arms a one-shot timeout for the next kernel call only, so nothing may come between it and
    // MsgSend(). SEND covers waiting to be received, REPLY waiting for the reply.
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline_ns,
                     NULL) == -1)
        // no deadline armed: a send now could block forever, so it is not sent
        return errno;
    long st = MsgSend(coid, &msg, sizeof msg, NULL, 0);
    int err = st == -1 ? errno : 0;
    *took_ns = bench_now_ns() - t0;
    return err;
```

`_NTO_TIMEOUT_SEND` covers the time spent waiting for the server to receive the message, and
`_NTO_TIMEOUT_REPLY` the time waiting for its reply; the server here receives at once and never
replies, so it is the reply part that runs out.

**Run it.**

```bash
make codelab-step N=5
```

**What to look for.** The send to the server that replies is answered almost at once. The send to
the server that never replies returns `ETIMEDOUT` just after its deadline: the time printed is
the deadline plus a little for the kernel's timer and the VM. The verdict says both behaved so.

## All five at once

```bash
make codelab-all
```

This runs steps 1 to 5 in order, prints each step's output, then one verdict line per step, and
fails if any step was not as expected. Each step's output is also kept in `build/codelab/`.

## Where ClearSweep uses each idea

### Message passing (step 1)

Every request in ClearSweep is a message: `scand` asks `focusd` to focus a tile, `focusd` asks
`camd` for frames and `staged` for the stage's plan. The plan has
[every message in one table](../docs/plan.md#every-message-in-one-table).

### Inversion and inheritance (steps 2 and 3): `camd`

`camd` is the low-priority server that `focusd` waits on while `inspectd` loads the same core.
Its channel keeps inheritance on; turning it off is the "inheritance off" setting of the
measurements:

`src/camd/camd.c:665-670`

```c
    // _NTO_CHF_FIXED_PRIORITY stops a received message raising camd to its sender's priority;
    // without it camd runs at its caller's priority.
    unsigned chflags = _NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT;
    if (!set.inheritance)
        chflags |= _NTO_CHF_FIXED_PRIORITY;
    chid = ChannelCreate(chflags);
```

### Fixed priority on purpose (step 4): `focusd` and `superd`

`focusd` must not drop to the priority of `scand` or `httpd` while it runs a sweep for them:

`src/focusd/focusd.c:1242-1244`

```c
    // _NTO_CHF_FIXED_PRIORITY: a request from scand (30) or httpd (15) never lowers focusd to
    // its sender's priority; _NTO_CHF_DISCONNECT: a pulse says when a client has gone.
    chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT);
```

The supervisor `superd` must not drop to `scand`'s priority either, or a busy system could starve
the watchdog:

`src/superd/superd.c:619-621`

```c
    // _NTO_CHF_FIXED_PRIORITY: scand's message (30) never lowers the watchdog from 60;
    // _NTO_CHF_DISCONNECT: a pulse says when a client has gone.
    chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT);
```

### Deadlines (step 5): `superd` and `focusd`

`superd` pings `camd` with a deadline, so a hung camera is noticed, killed and restarted:

`src/superd/superd.c:346-352`

```c
        // The 2 s deadline covers only the devctl() below: ETIMEDOUT if camd has not answered.
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns,
                         NULL) == -1)
            // No deadline could be set: never send without one
            rc = ETIMEDOUT;
        else
            rc = devctl(fd, CS_DCMD_PING, NULL, 0, NULL);
```

Every message `focusd` sends to `camd` has one too:

`src/focusd/focusd.c:439-444`

```c
    // The deadline covers only the next kernel call, the devctl() below, both while it waits to
    // be received and for the reply.
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
        == -1)
        return errno;
    return devctl(fd_cam, cmd, buf, n, NULL);
```

### The stopped-scan result

In the measurements, every scan at the heaviest AI load with inheritance off stopped early.
`camd` was alive but kept off the CPU by `inspectd`, as the server was by the hog in step 2, so
`focusd`'s capture deadlines (step 5) kept running out until `scand` reached its camera-fault
limit. The same load with inheritance on completed. The numbers are in
[results/analysis/tables.md](../results/analysis/tables.md#measurement-3-stopped-scans).
