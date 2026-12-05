/*
 * bench/bench.h: small helpers shared by the priority micro-benchmark (server, client, hog) and
 * the QNX checks in bench/checks/. Header only: every function is "static inline", so a program
 * that does not use one gets no copy of it and no "unused function" warning.
 *
 * QNX calls used here, each checked in the SDP's C Library Reference
 * (com.qnx.doc.neutrino.lib_ref/topic/...):
 *   clock_gettime(CLOCK_MONOTONIC)   c/clock_gettime.html: read a clock. CLOCK_MONOTONIC counts
 *                         up at a steady rate from boot and is never set back, so the difference
 *                         of two readings is a true elapsed time (CLAUDE.md: every time comes
 *                         from this clock).
 *   clock_nanosleep()     c/clock_nanosleep.html: sleep until a time on a given clock. With
 *                         TIMER_ABSTIME the time is a moment ("wake at t"), not a length, so a
 *                         periodic loop does not drift.
 *   ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask)
 *                         t/threadctl.html: set which CPU cores the calling thread may run on
 *                         (its "runmask"; bit 0 = core 0). On return, mask holds the previous
 *                         runmask. A mask of 0 changes nothing and just reads the current one.
 *   sched_setscheduler(0, SCHED_FIFO, &param)
 *                         s/sched_setscheduler.html: set the calling thread's scheduling policy
 *                         and priority. On QNX scheduling belongs to threads; with pid 0 it is the
 *                         calling thread. SCHED_FIFO: the highest-priority ready thread runs
 *                         until it blocks; threads of equal priority do not take turns.
 *                         Returns the previous policy, or -1 with errno set.
 *   sched_getparam(0, &param)
 *                         s/sched_getparam.html and s/sched_param.html: read the calling
 *                         thread's priority. sched_priority is the priority it was given;
 *                         sched_curpriority is the one it runs at right now, which is higher
 *                         while it serves a message from a higher-priority client if priority
 *                         inheritance is on.
 */
#ifndef CLEARSWEEP_BENCH_H
#define CLEARSWEEP_BENCH_H

#include <errno.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

#include "../lib/config/config.h"

/* The benchmark's fixed numbers (task 09). */
#define BENCH_PRIO_SERVER 10        /* the server's own priority, like camd */
#define BENCH_PRIO_HOG    20        /* the busy middle load, like inspectd */
#define BENCH_PRIO_CLIENT 50        /* the client, like focusd */
#define BENCH_PERIOD_NS   33333333  /* T = 1/30 s: the client sends one request per T */
#define BENCH_CPU_MASK    0x1u      /* all three programs run on core 0 only */

/* The one message the client sends, and the server's reply. */
#define BENCH_MSG_REQUEST 1u
struct bench_msg {
    uint32_t type;          /* BENCH_MSG_REQUEST */
    uint32_t seq;           /* request number, from 1 */
};
struct bench_reply {
    uint32_t seq;           /* the request number it answers */
    int32_t  cur_priority;  /* the priority the server thread ran at while doing the work */
};

/* Now, in nanoseconds, on CLOCK_MONOTONIC. */
static inline int64_t bench_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* Sleep until the CLOCK_MONOTONIC time t_ns (returns at once if it has passed). */
static inline void bench_sleep_until(int64_t t_ns)
{
    struct timespec ts = { .tv_sec = t_ns / 1000000000, .tv_nsec = t_ns % 1000000000 };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
        /* a signal woke us early: sleep again until the same moment */
    }
}

/* Sleep for ns nanoseconds. */
static inline void bench_sleep_ns(int64_t ns)
{
    bench_sleep_until(bench_now_ns() + ns);
}

/*
 * Pin the calling thread to the cores in mask (bit 0 = core 0). Returns 0, or -1 with errno set
 * (EINVAL if the mask names no core this machine has). *old_mask, if not NULL, gets the runmask
 * the thread had before.
 */
static inline int bench_pin(unsigned mask, unsigned *old_mask)
{
    unsigned m = mask;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &m) == -1)
        return -1;
    if (old_mask)
        *old_mask = m;
    return 0;
}

/* The calling thread's runmask, read without changing it; 0 if the call failed. */
static inline unsigned bench_runmask(void)
{
    unsigned m = 0;   /* 0 = "do not change", so the call only reads */
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &m) == -1)
        return 0;
    return m;
}

/* Make the calling thread SCHED_FIFO at priority prio. Returns 0, or -1 with errno set. */
static inline int bench_set_fifo(int prio)
{
    struct sched_param p;
    memset(&p, 0, sizeof p);
    p.sched_priority = prio;
    return sched_setscheduler(0, SCHED_FIFO, &p) == -1 ? -1 : 0;
}

/* The priority the calling thread runs at right now (its "current" priority); -1 on error. */
static inline int bench_cur_priority(void)
{
    struct sched_param p;
    if (sched_getparam(0, &p) != 0)
        return -1;
    return p.sched_curpriority;
}

/* An errno value's name, for CSVs and printouts (text without commas). */
static inline const char *bench_errname(int e)
{
    switch (e) {
    case 0:          return "EOK";
    case ETIMEDOUT:  return "ETIMEDOUT";
    case ESRCH:      return "ESRCH";
    case EBADF:      return "EBADF";
    case EINTR:      return "EINTR";
    case EFAULT:     return "EFAULT";
    case ENOENT:     return "ENOENT";
    case EINVAL:     return "EINVAL";
    case EPERM:      return "EPERM";
    case ENXIO:      return "ENXIO";
    case ENOTCONN:   return "ENOTCONN";
    case ECONNREFUSED: return "ECONNREFUSED";
    case EAGAIN:     return "EAGAIN";
    case EIO:        return "EIO";
    case ENOTTY:     return "ENOTTY";
    case ESRVRFAULT: return "ESRVRFAULT";
    case ENOSYS:     return "ENOSYS";
    case EEXIST:     return "EEXIST";
    default:         return "other";
    }
}

/*
 * The benchmark's settings, from the config file (docs/results-format.md, "Keys that set a
 * condition", the bench.* rows). Every program reads all of them with bench_load(), so a typo in
 * any bench.* key stops every program, and the client's stamp records exactly what ran.
 */
struct bench_settings {
    int     inheritance;    /* bench.inheritance: 1 = on (default), 0 = off */
    int64_t requests;       /* bench.requests: requests the client sends */
    int64_t work_us;        /* bench.work_us: the server's work per request, in µs */
    double  hog_busy_ms;    /* bench.hog_busy_ms: the hog's busy time per loop */
    double  hog_sleep_ms;   /* bench.hog_sleep_ms: the hog's sleep per loop */
    double  deadline_ms;    /* bench.deadline_ms: the client's TimerTimeout() deadline */
    uint64_t seed;          /* run.base_seed + run.repeat (no randomness here; for the stamp) */
};

/*
 * Load the config file at path into cfg and read every bench.* key into s. Defaults (used when a
 * key is absent) are below. Prints a one-line message to stderr naming the problem and returns
 * -1 if the file is missing, a value is bad or out of range, or there is an unknown bench.* or
 * run.* key; 0 otherwise.
 */
static inline int bench_load(struct config *cfg, const char *path, struct bench_settings *s)
{
    int rc = config_load(cfg, path);
    if (rc == CONFIG_OK) rc = config_seed(cfg, &s->seed);
    if (rc == CONFIG_OK) rc = config_get_bool(cfg, "bench.inheritance", 1, &s->inheritance);
    if (rc == CONFIG_OK) rc = config_get_int(cfg, "bench.requests", 1000, &s->requests);
    if (rc == CONFIG_OK) rc = config_get_int(cfg, "bench.work_us", 1000, &s->work_us);
    if (rc == CONFIG_OK) rc = config_get_double(cfg, "bench.hog_busy_ms", 20.0, &s->hog_busy_ms);
    if (rc == CONFIG_OK) rc = config_get_double(cfg, "bench.hog_sleep_ms", 20.0, &s->hog_sleep_ms);
    if (rc == CONFIG_OK) rc = config_get_double(cfg, "bench.deadline_ms", 66.7, &s->deadline_ms);
    if (rc == CONFIG_OK) rc = config_finish(cfg, "bench");
    if (rc != CONFIG_OK) {
        fprintf(stderr, "config: %s\n", config_error(cfg));
        return -1;
    }
    if (s->requests < 1 || s->requests > 1000000 || s->work_us < 1 || s->work_us > 1000000 ||
        !(s->hog_busy_ms >= 0 && s->hog_busy_ms <= 10000) ||
        !(s->hog_sleep_ms > 0 && s->hog_sleep_ms <= 10000) ||
        !(s->deadline_ms > 0 && s->deadline_ms <= 10000)) {
        fprintf(stderr, "config: %s: a bench.* value is out of range (requests 1..1000000, "
                "work_us 1..1000000, hog_busy_ms 0..10000, hog_sleep_ms and deadline_ms "
                "above 0 up to 10000)\n", cfg->name);
        return -1;
    }
    return 0;
}

#endif /* CLEARSWEEP_BENCH_H */
