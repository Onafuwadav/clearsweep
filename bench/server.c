// Benchmark server (camd stand-in): at 10 on core 0, receives, works, replies its priority.

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "bench.h"

// about 90 KB, so not on the stack
static struct config cfg;
static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    (void)sig;
    stop = 1;
}

// The work: n turns of a small arithmetic loop. volatile stops the compiler removing it.
static void work(uint64_t n)
{
    volatile uint32_t x = 1;
    for (uint64_t i = 0; i < n; i++)
        x = x * 1664525u + 1013904223u;
}

// Loop turns that take work_us microseconds on this CPU: the fastest of 5 timed trials of
// 1,000,000 turns (the fastest is the one least disturbed by anything else running).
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

// Write "<pid> <chid>\n" to path, through a temporary file and a rename, so the client never
// reads a half-written file.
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
    // Without SA_RESTART, a stop signal makes MsgReceive() return EINTR, so the loop can end.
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

    // Work is a fixed number of turns, measured before the hog runs, not a time: work delayed
    // by preemption must still be done afterwards, as it would be for camd.
    uint64_t turns = calibrate(s.work_us);

    // bench.inheritance on: a plain channel, so the server works at the client's 50 and the hog
    // cannot preempt it; off: _NTO_CHF_FIXED_PRIORITY keeps it at 10, running only in hog sleeps.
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

    // Requests served, by the priority the server ran at while working (0..255).
    static long by_prio[256];
    long served = 0, reply_failed = 0;

    union {
        struct bench_msg msg;
        // a pulse can arrive on any channel, so the buffer must fit one
        struct _pulse pulse;
    } in;

    while (!stop) {
        // Blocks until a message (rcvid > 0) or pulse (0); EINTR on a signal, as no SA_RESTART.
        rcvid_t rcvid = MsgReceive(chid, &in, sizeof in, NULL);
        if (rcvid == -1) {
            if (errno == EINTR)
                // a signal: the loop condition decides
                continue;
            perror("server: MsgReceive");
            return 1;
        }
        if (rcvid == 0)
            // a pulse: none are expected; ignore it
            continue;
        if (in.msg.type != BENCH_MSG_REQUEST) {
            // Unblocks the client with an error instead of a reply.
            MsgError(rcvid, ENOSYS);
            continue;
        }
        work(turns);
        struct bench_reply rep = { .seq = in.msg.seq, .cur_priority = bench_cur_priority() };
        if (rep.cur_priority >= 0 && rep.cur_priority < 256)
            by_prio[rep.cur_priority]++;
        served++;
        // Unblocks the client; ESRCH if it stopped waiting (its TimerTimeout() deadline passed).
        if (MsgReply(rcvid, EOK, &rep, sizeof rep) == -1)
            // the client gave up waiting (ESRCH)
            reply_failed++;
    }

    printf("server: stopped; %ld requests served, %ld replies failed (client no longer "
           "waiting)\n", served, reply_failed);
    for (int p = 0; p < 256; p++)
        if (by_prio[p])
            printf("server: %ld requests served at priority %d\n", by_prio[p], p);
    return 0;
}
