/*
 * bench/server.c: the benchmark's server, a stand-in for camd.
 *
 *     server -c <config file> -a <address file>
 *
 * One thread, base priority 10 (SCHED_FIFO), pinned to core 0. It creates a channel, writes
 * "<pid> <chid>" to the address file so the client can find it, then loops: receive a request,
 * do a fixed amount of work, reply. The reply says which priority the server ran at while doing
 * the work, so the client can see priority inheritance happen (or not).
 *
 * The config key bench.inheritance chooses how the channel is made:
 *   on  (default)  ChannelCreate(0): priority inheritance on. While serving a request the
 *                  server thread runs at the client's priority (50), so the hog (20) cannot
 *                  keep it off the CPU.
 *   off            ChannelCreate(_NTO_CHF_FIXED_PRIORITY): inheritance off. The server stays at
 *                  10 while serving, so it runs only when the hog sleeps.
 * bench.work_us sets the work per request. The work is a fixed number of loop turns, measured
 * once at start-up (before the hog runs), not a time: if the server is kept off the CPU half
 * way, the rest of the work still has to be done afterwards, as it would for camd.
 *
 * Stops on SIGTERM or SIGINT and prints how many requests it served and at which priorities.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides those in bench.h:
 *   ChannelCreate(flags)  c/channelcreate.html: make a channel, the kernel object clients send
 *                         messages to. Returns its ID (chid). "By default, when a message is
 *                         received from a channel, the thread priority of the receiver is set to
 *                         match that of the thread that sent the message";
 *                         _NTO_CHF_FIXED_PRIORITY suppresses that.
 *   MsgReceive(chid, buf, size, info)
 *                         m/msgreceive.html: wait for a message or pulse on the channel. Returns
 *                         a receive ID (rcvid) for a message, 0 for a pulse, -1 on error (EINTR
 *                         when a signal arrives).
 *   MsgReply(rcvid, status, buf, size)
 *                         m/msgreply.html: send the reply, which unblocks the client. Fails with
 *                         ESRCH if the client is no longer waiting (for example, its
 *                         TimerTimeout() deadline has passed).
 *   MsgError(rcvid, err)  m/msgerror.html: unblock the client with an error instead of a
 *                         reply; its MsgSend() returns -1 with errno set to err.
 *   getpid()              g/getpid.html: this process's ID, which the client needs to connect.
 *   sigaction()           s/sigaction.html: install the SIGTERM/SIGINT handler; without
 *                         SA_RESTART, a signal makes MsgReceive() return -1 with EINTR.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "bench.h"

static struct config cfg;           /* about 90 KB, so not on the stack */
static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    (void)sig;
    stop = 1;
}

/* The work: n turns of a small arithmetic loop. volatile stops the compiler removing it. */
static void work(uint64_t n)
{
    volatile uint32_t x = 1;
    for (uint64_t i = 0; i < n; i++)
        x = x * 1664525u + 1013904223u;
}

/* Loop turns that take work_us microseconds on this CPU: the fastest of 5 timed trials of
 * 1,000,000 turns (the fastest is the one least disturbed by anything else running). */
static uint64_t calibrate(int64_t work_us)
{
    const uint64_t trial = 1000000;
    int64_t best = INT64_MAX;
    for (int k = 0; k < 5; k++) {
        int64_t t0 = bench_now_ns();
        work(trial);
        int64_t dt = bench_now_ns() - t0;
        if (dt < best)
            best = dt;
    }
    if (best < 1)
        best = 1;
    return (uint64_t)((double)trial * (double)work_us * 1000.0 / (double)best + 0.5);
}

/* Write "<pid> <chid>\n" to path, through a temporary file and a rename, so the client never
 * reads a half-written file. */
static int write_address(const char *path, int chid)
{
    char tmp[512];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    int ok = fprintf(f, "%d %d\n", (int)getpid(), chid) > 0;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *addr = NULL;
    struct bench_settings s;
    int opt;

    while ((opt = getopt(argc, argv, "c:a:")) != -1) {
        if (opt == 'c') conf = optarg;
        else if (opt == 'a') addr = optarg;
        else conf = NULL, addr = NULL, optind = argc;
    }
    if (!conf || !addr || optind != argc) {
        fprintf(stderr, "usage: server -c <config file> -a <address file>\n");
        return 2;
    }
    if (bench_load(&cfg, conf, &s) != 0)
        return 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, NULL) != 0 || sigaction(SIGINT, &sa, NULL) != 0) {
        perror("server: sigaction");
        return 1;
    }

    if (bench_pin(BENCH_CPU_MASK, NULL) != 0) {
        perror("server: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)");
        return 1;
    }
    if (bench_set_fifo(BENCH_PRIO_SERVER) != 0) {
        perror("server: sched_setscheduler");
        return 1;
    }

    uint64_t turns = calibrate(s.work_us);

    int chid = ChannelCreate(s.inheritance ? 0 : _NTO_CHF_FIXED_PRIORITY);
    if (chid == -1) {
        perror("server: ChannelCreate");
        return 1;
    }
    if (write_address(addr, chid) != 0) {
        fprintf(stderr, "server: cannot write the address file %s\n", addr);
        return 1;
    }
    printf("server: pid %d, chid %d, inheritance %s, priority %d, runmask 0x%x, "
           "work %lld us = %llu loop turns\n",
           (int)getpid(), chid, s.inheritance ? "on" : "off", bench_cur_priority(),
           bench_runmask(), (long long)s.work_us, (unsigned long long)turns);
    fflush(stdout);

    /* Requests served, by the priority the server ran at while working (0..255). */
    static long by_prio[256];
    long served = 0, reply_failed = 0;

    union {
        struct bench_msg msg;
        struct _pulse pulse;   /* the buffer must also fit a pulse (MsgReceive page) */
    } in;

    while (!stop) {
        rcvid_t rcvid = MsgReceive(chid, &in, sizeof in, NULL);
        if (rcvid == -1) {
            if (errno == EINTR)
                continue;           /* a signal: the loop condition decides */
            perror("server: MsgReceive");
            return 1;
        }
        if (rcvid == 0)
            continue;               /* a pulse: none are expected; ignore it */
        if (in.msg.type != BENCH_MSG_REQUEST) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        work(turns);
        struct bench_reply rep = { .seq = in.msg.seq, .cur_priority = bench_cur_priority() };
        if (rep.cur_priority >= 0 && rep.cur_priority < 256)
            by_prio[rep.cur_priority]++;
        served++;
        if (MsgReply(rcvid, EOK, &rep, sizeof rep) == -1)
            reply_failed++;         /* the client gave up waiting (ESRCH) */
    }

    printf("server: stopped; %ld requests served, %ld replies failed (client no longer "
           "waiting)\n", served, reply_failed);
    for (int p = 0; p < 256; p++)
        if (by_prio[p])
            printf("server: %ld requests served at priority %d\n", by_prio[p], p);
    return 0;
}
