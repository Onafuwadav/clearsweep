// Helpers shared by the priority benchmark and bench/checks: pinning, SCHED_FIFO, clock, sleep.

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

// The server's own priority, like camd.
#define BENCH_PRIO_SERVER 10
// the busy middle load, like inspectd
#define BENCH_PRIO_HOG    20
// the client, like focusd
#define BENCH_PRIO_CLIENT 50
// ASSUMPTION: T = 33333333 ns (30 fps); the client sends one request per T.
#define BENCH_PERIOD_NS   33333333
// all three programs run on core 0 only
#define BENCH_CPU_MASK    0x1u

// The one message the client sends, and the server's reply.
#define BENCH_MSG_REQUEST 1u
struct bench_msg {
    // BENCH_MSG_REQUEST
    uint32_t type;
    // request number, from 1
    uint32_t seq;
};
struct bench_reply {
    // the request number it answers
    uint32_t seq;
    // the priority the server thread ran at while doing the work
    int32_t  cur_priority;
};

// -> now (ns) on CLOCK_MONOTONIC, which never steps back, so differences are true elapsed times.
static inline int64_t bench_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

// CLOCK_MONOTONIC time t_ns -> returns at or after it (at once if past).
// TIMER_ABSTIME sleeps until a moment, not for a length, so a periodic loop does not drift.
static inline void bench_sleep_until(int64_t t_ns)
{
    struct timespec ts = { .tv_sec = t_ns / 1000000000, .tv_nsec = t_ns % 1000000000 };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
        // a signal woke us early: sleep again until the same moment
    }
}

// ns -> returns after ns nanoseconds on CLOCK_MONOTONIC.
static inline void bench_sleep_ns(int64_t ns)
{
    bench_sleep_until(bench_now_ns() + ns);
}

// mask (bit 0 = core 0) -> the calling thread runs only on those cores; *old_mask gets the old set.
// -1 with errno set (EINVAL if no such core). ThreadCtl() runmasks are per thread, not per process.
static inline int bench_pin(unsigned mask, unsigned *old_mask)
{
    unsigned m = mask;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &m) == -1)
        return -1;
    if (old_mask)
        *old_mask = m;
    return 0;
}

// The calling thread's runmask, read without changing it; 0 if the call failed.
static inline unsigned bench_runmask(void)
{
    // 0 = "do not change", so ThreadCtl() only reads
    unsigned m = 0;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &m) == -1)
        return 0;
    return m;
}

// prio -> calling thread SCHED_FIFO at prio: it runs until it blocks; equal priorities never share.
// -1 with errno set.
static inline int bench_set_fifo(int prio)
{
    struct sched_param p;
    memset(&p, 0, sizeof p);
    p.sched_priority = prio;
    return sched_setscheduler(0, SCHED_FIFO, &p) == -1 ? -1 : 0;
}

// -> the calling thread's current priority (raised while serving a higher client if inheritance).
// -1 on error.
static inline int bench_cur_priority(void)
{
    struct sched_param p;
    if (sched_getparam(0, &p) != 0)
        return -1;
    return p.sched_curpriority;
}

// errno value -> its name, for CSVs and printouts (no commas).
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

// The benchmark's settings. Every program reads all bench.* keys, so a typo in any key stops all
// three and the client's stamp records exactly what ran.
struct bench_settings {
    // bench.inheritance: 1 = on (default), 0 = off
    int     inheritance;
    // bench.requests: requests the client sends
    int64_t requests;
    // bench.work_us: the server's work per request, in µs
    int64_t work_us;
    // bench.hog_busy_ms: the hog's busy time per loop
    double  hog_busy_ms;
    // bench.hog_sleep_ms: the hog's sleep per loop
    double  hog_sleep_ms;
    // bench.deadline_ms: the client's TimerTimeout() deadline
    double  deadline_ms;
    // run.base_seed + run.repeat (no randomness here; for the stamp)
    uint64_t seed;
};

// path -> cfg loaded and every bench.* key read into s (defaults below); 0 on success.
// -1 with a one-line message for a missing file, a bad value or an unknown bench.* or run.* key.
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

// CLEARSWEEP_BENCH_H
#endif
