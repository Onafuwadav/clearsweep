/*
 * bench/hog.c: the benchmark's middle-priority load, a stand-in for inspectd.
 *
 *     hog -c <config file>
 *
 * Priority 20 (SCHED_FIFO), pinned to core 0, the same core as the server and the client. In a
 * loop: busy (spinning on the clock) for bench.hog_busy_ms, then asleep for bench.hog_sleep_ms.
 * While it is busy, nothing below 20 runs on core 0, so a server stuck at its own priority (10)
 * must wait for the hog to sleep. The sleeps are the gaps the server can run in.
 *
 * Runs until SIGTERM or SIGINT, then prints how many busy/sleep loops it did.
 *
 * QNX calls: those in bench.h (pinning, SCHED_FIFO, the monotonic clock, sleeping), and
 *   sigaction()   com.qnx.doc.neutrino.lib_ref/topic/s/sigaction.html: install the stop handler.
 */
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "bench.h"

static struct config cfg;
static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    (void)sig;
    stop = 1;
}

int main(int argc, char **argv)
{
    const char *conf = NULL;
    struct bench_settings s;
    int opt;

    while ((opt = getopt(argc, argv, "c:")) != -1) {
        if (opt == 'c') conf = optarg;
        else conf = NULL, optind = argc;
    }
    if (!conf || optind != argc) {
        fprintf(stderr, "usage: hog -c <config file>\n");
        return 2;
    }
    if (bench_load(&cfg, conf, &s) != 0)
        return 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, NULL) != 0 || sigaction(SIGINT, &sa, NULL) != 0) {
        perror("hog: sigaction");
        return 1;
    }
    if (bench_pin(BENCH_CPU_MASK, NULL) != 0) {
        perror("hog: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)");
        return 1;
    }
    if (bench_set_fifo(BENCH_PRIO_HOG) != 0) {
        perror("hog: sched_setscheduler");
        return 1;
    }

    const int64_t busy_ns = (int64_t)(s.hog_busy_ms * 1e6 + 0.5);
    const int64_t sleep_ns = (int64_t)(s.hog_sleep_ms * 1e6 + 0.5);
    printf("hog: priority %d, runmask 0x%x, busy %.3f ms, sleep %.3f ms per loop\n",
           bench_cur_priority(), bench_runmask(), s.hog_busy_ms, s.hog_sleep_ms);
    fflush(stdout);

    long loops = 0;
    int64_t t_first = bench_now_ns();
    while (!stop) {
        int64_t t_end = bench_now_ns() + busy_ns;
        while (bench_now_ns() < t_end && !stop) {
            /* spin: stay on the CPU without blocking */
        }
        bench_sleep_ns(sleep_ns);
        loops++;
    }
    printf("hog: stopped after %ld loops in %.1f s\n", loops,
           (double)(bench_now_ns() - t_first) / 1e9);
    return 0;
}
