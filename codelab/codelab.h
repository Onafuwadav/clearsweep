// Helpers shared by the codelab steps, on top of bench/bench.h: threads, work, hog, verdicts.

#ifndef CLEARSWEEP_CODELAB_H
#define CLEARSWEEP_CODELAB_H

#include <pthread.h>
#include <stdlib.h>

#include "../bench/bench.h"

struct cl_start {
    void *(*fn)(void *);
    void *arg;
};

// A cl_start (freed here) -> its fn(arg), run once this thread is pinned to core 0.
static inline void *cl_trampoline(void *p)
{
    struct cl_start s = *(struct cl_start *)p;
    free(p);
    // Runmasks are per thread and a new thread does not get its creator's, so each pins itself.
    if (bench_pin(BENCH_CPU_MASK, NULL) != 0) {
        perror("ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)");
        exit(2);
    }
    return s.fn(s.arg);
}

// fn(arg) in a new SCHED_FIFO thread at prio, on core 0 only -> *tid; 0, or an error number.
static inline int cl_thread(pthread_t *tid, int prio, void *(*fn)(void *), void *arg)
{
    struct cl_start *s = malloc(sizeof *s);
    if (!s)
        return ENOMEM;
    *s = (struct cl_start){ fn, arg };
    pthread_attr_t attr;
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_init(&attr);
    // EXPLICIT_SCHED: the thread starts at prio, not at its creator's priority.
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &sp);
    int rc = pthread_create(tid, &attr, cl_trampoline, s);
    pthread_attr_destroy(&attr);
    if (rc != EOK)
        free(s);
    return rc;
}

// prio -> the calling thread on core 0 only, SCHED_FIFO at prio; exits with 2 if either fails.
static inline void cl_pin_self(int prio)
{
    if (bench_pin(BENCH_CPU_MASK, NULL) != 0 || bench_set_fifo(prio) != 0) {
        perror("pin or SCHED_FIFO");
        exit(2);
    }
}

// turns -> that many turns of a busy loop; volatile stops the compiler removing it.
static inline void cl_spin(uint64_t turns)
{
    volatile uint64_t x = 0;
    for (uint64_t i = 0; i < turns; i++)
        x += i;
}

// us -> loop turns that take us µs on this CPU (the fastest of 3 trials, the least disturbed).
// A fixed amount of work, not a time, so time spent preempted is added on top of it.
static inline uint64_t cl_turns_for_us(int64_t us)
{
    const uint64_t trial = 1000000;
    int64_t best = INT64_MAX;
    for (int k = 0; k < 3; k++) {
        int64_t t0 = bench_now_ns();
        cl_spin(trial);
        int64_t dt = bench_now_ns() - t0;
        if (dt < best)
            best = dt;
    }
    return (uint64_t)((double)trial * (double)us * 1000.0 / (double)(best > 0 ? best : 1));
}

// The middle-priority CPU hog: busy busy_ns, asleep sleep_ns, again, until stop is set.
struct cl_hog {
    int64_t busy_ns;
    int64_t sleep_ns;
    volatile int stop;
};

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

// qsort() order for int64_t: smallest first.
static inline int cl_cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

// v[0..n-1], pct 1..100 -> the pct-th percentile by nearest rank; sorts v in place.
static inline int64_t cl_percentile(int64_t *v, int n, int pct)
{
    qsort(v, (size_t)n, sizeof *v, cl_cmp_i64);
    int rank = (pct * n + 99) / 100;
    return v[rank < 1 ? 0 : rank - 1];
}

// ok, what -> prints the step's verdict line; returns the exit code, 0 if ok, 1 if not.
static inline int cl_verdict(int ok, const char *what)
{
    printf("verdict: %s: %s\n", ok ? "as expected" : "NOT as expected", what);
    return ok ? 0 : 1;
}

// CLEARSWEEP_CODELAB_H
#endif
