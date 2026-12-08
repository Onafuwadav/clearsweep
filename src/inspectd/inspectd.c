// inspectd: SYNTHETIC AI load: camd frames -> box-filter bursts -> inspectd-burst.csv at stop.
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/store/store.h"
#include "../../lib/sweep/sweep.h"

// Above camd (10) and below focusd (50): the middle load that priority inversion needs.
#define INSPECTD_PRIO 20

// ASSUMPTION: a burst lasts at least 0.25 x T, so at most 120 bursts start per second at 30 fps.
// INSPECTD_LOG_MAX_MINUTES must equal camd's LOG_MAX_MINUTES and run_matrix's longest limit.
#define INSPECTD_LOG_MAX_MINUTES 32
#define BURST_ROWS (120 * 60 * INSPECTD_LOG_MAX_MINUTES)

struct settings {
    // compute per frame, as a multiple of the frame period T
    double load_t;
    // CAPTURE_LATEST's deadline, in frame periods
    double deadline_periods;
    // GET_CLOCK's deadline (ms), needed before T is known
    double clock_deadline_ms;
    // run the working thread on core 0 only, the core focusd and camd share
    int    pin_core0;
    int64_t clock_deadline_ns;
};

// about 90 KB: kept off the stack
static struct config cfg;
static struct stamp_run_info run_info;
static struct settings set;

static int fail_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("inspectd: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return -1;
}

// config file -> s filled from the inspectd.* keys; 0 on success.
// -1 (message printed) on a bad file, an unknown inspectd.* or run.* key, or a value out of range.
static int load_settings(const char *path, struct settings *s)
{
    int rc = config_load(&cfg, path);
    // ASSUMPTION: default load 1 x T per frame.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "inspectd.load_t", 1.0, &s->load_t);
    // ASSUMPTION: default deadline 2 frame periods, as focusd's: a slow frame is a missed frame.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "inspectd.deadline_periods", 2.0,
                                                &s->deadline_periods);
    // ASSUMPTION: default 66.7 ms, two periods at 30 fps, as focusd's.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "inspectd.clock_deadline_ms", 66.7,
                                                &s->clock_deadline_ms);
    // Default on: inspectd only competes with focusd and camd if it shares their core.
    if (rc == CONFIG_OK) rc = config_get_bool(&cfg, "inspectd.pin_core0", 1, &s->pin_core0);
    if (rc == CONFIG_OK) rc = config_finish(&cfg, "inspectd");
    if (rc != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg));
    // load_t 0 means "inspectd is not run", so run_matrix never starts it with 0: a 0 here is
    // refused.
    if (!(s->load_t >= 0.25 && s->load_t <= 100) ||
        !(s->deadline_periods > 0 && s->deadline_periods <= 100) ||
        !(s->clock_deadline_ms > 0 && s->clock_deadline_ms <= 10000))
        return fail_msg("config: %s: an inspectd.* value is out of range (load_t 0.25 to 100; "
                        "0 means inspectd is not started at all; deadline_periods above 0 up "
                        "to 100; clock_deadline_ms above 0 up to 10000)", cfg.name);
    s->clock_deadline_ns = llround(s->clock_deadline_ms * 1e6);
    return 0;
}

struct burst_row {
    int64_t t_start_ns, t_end_ns;
};
static struct burst_row bursts[BURST_ROWS];
static long burst_n, burst_dropped;

static const struct cs_store_header *store;
static const void *store_base;
static const volatile uint64_t *ping_counter;
static const char *outdir;
static int fd_cam = -1;
static atomic_int stop_requested;

// Two private buffers the passes alternate between, allocated at start, not during the run.
static uint8_t *pass_buf[2];

// Counters for the stop line.
static long n_frames, n_timeouts, n_reconnects, n_errors;
static int64_t longest_burst_ns, total_burst_ns;
static long long total_passes;
// Keeps the passes' results "used" so the compiler cannot drop them.
static volatile uint32_t checksum;

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void sleep_until(int64_t t)
{
    struct timespec ts = { (time_t)(t / 1000000000), (long)(t % 1000000000) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
        ;
}

// command, buffer, deadline (ns) -> one devctl() to camd; EOK or an error number.
// ETIMEDOUT past the deadline; if TimerTimeout() fails its errno is returned and nothing is sent.
static int cam_devctl(int cmd, void *buf, size_t n, int64_t deadline_ns)
{
    if (fd_cam == -1)
        return EBADF;
    uint64_t ns = (uint64_t)deadline_ns;
    // TimerTimeout() bounds only the next kernel call, the devctl(), so a hung camd cannot stall
    // us.
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
        == -1)
        return errno;
    return devctl(fd_cam, cmd, buf, n, NULL);
}

// -> open /dev/cam0 (backoff 10 ms doubling to 1 s, for ever) and GET_CLOCK; 0 with *c filled.
// -1 if stopped meanwhile. A GET_CLOCK timeout retries the same connection; a gone camd reopens.
static int cam_connect(struct cs_clock *c)
{
    int64_t backoff = 10 * INT64_C(1000000);
    while (!atomic_load(&stop_requested)) {
        if (fd_cam == -1) {
            // No deadline on open(): a camd hung here is killed by superd, which ends the open().
            fd_cam = open(CS_PATH_CAM, O_RDWR);
            if (fd_cam == -1) {
                sleep_until(now_ns() + backoff);
                backoff = backoff * 2 > 1000000000 ? 1000000000 : backoff * 2;
                continue;
            }
        }
        memset(c, 0, sizeof *c);
        int rc = cam_devctl(CS_DCMD_GET_CLOCK, c, sizeof *c, set.clock_deadline_ns);
        if (rc == EOK && c->period_ns > 0)
            return 0;
        if (sweep_capture_rc_from_errno(rc) == SWEEP_CAP_GONE) {
            close(fd_cam);
            fd_cam = -1;
        } else if (rc != ETIMEDOUT) {
            n_errors++;
            sleep_until(now_ns() + backoff);
        }
    }
    return -1;
}

// -> row y of out: 3 x 3 box filter of in (w x h pixels), edge rows and columns reused.
static void box_row(const uint8_t *in, uint8_t *out, unsigned w, unsigned h, unsigned y)
{
    const uint8_t *a = in + (size_t)(y > 0 ? y - 1 : y) * w;
    const uint8_t *b = in + (size_t)y * w;
    const uint8_t *c = in + (size_t)(y + 1 < h ? y + 1 : y) * w;
    uint8_t *o = out + (size_t)y * w;
    for (unsigned x = 0; x < w; x++) {
        unsigned l = x > 0 ? x - 1 : x, r = x + 1 < w ? x + 1 : x;
        unsigned sum = a[l] + a[x] + a[r] + b[l] + b[x] + b[r] + c[l] + c[x] + c[r];
        o[x] = (uint8_t)(sum / 9);
    }
}

// slot, start time, load (ns) -> filter passes for load_ns of wall time; returns the end time.
// Wall time: focusd preempting mid-burst counts too. Ends within one row's work of load_ns.
static int64_t burst(int slot, int64_t t_start, int64_t load_ns)
{
    unsigned w = store->width, h = store->height;
    const uint8_t *in = store_pixels(store_base, slot);
    int out_i = 0;
    int64_t end = t_start + load_ns;
    for (;;) {
        uint8_t *out = pass_buf[out_i];
        for (unsigned y = 0; y < h; y++) {
            box_row(in, out, w, h, y);
            int64_t t = now_ns();
            if (t >= end || atomic_load(&stop_requested)) {
                checksum += out[(size_t)y * w + w / 2];
                return t;
            }
        }
        total_passes++;
        in = out;
        out_i ^= 1;
    }
}

// -> <outdir>/inspectd-burst.csv (stamp, one row per burst); 0 on success.
// -1 (message printed) if it cannot be created or written; a half-written file is removed.
static int write_csv(void)
{
    char path[1024];
    if (snprintf(path, sizeof path, "%s/inspectd-burst.csv", outdir) >= (int)sizeof path)
        return fail_msg("log folder name too long: %s", outdir);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd == -1)
        return fail_msg("cannot create %s: %s", path, strerror(errno));
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        return fail_msg("fdopen %s: %s", path, strerror(errno));
    }
    char err[STAMP_ERR_LEN] = "a write to the file failed";
    int ok = stamp_write(f, STAMP_INSPECTD_BURST, "inspectd", &cfg, &run_info, err,
                         sizeof err) == STAMP_OK;
    if (ok) {
        for (long i = 0; i < burst_n; i++)
            fprintf(f, "%ld,%lld,%lld\n", i + 1, (long long)bursts[i].t_start_ns,
                    (long long)bursts[i].t_end_ns);
        uint64_t pings = *ping_counter;
        ok = pings <= INT64_MAX &&
             stamp_close(f, STAMP_INSPECTD_BURST, (int64_t)pings, err, sizeof err) == STAMP_OK;
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        remove(path);
        return fail_msg("writing %s failed: %s", path, err);
    }
    return 0;
}

// stop signals -> sets stop_requested when SIGTERM or SIGINT arrives.
// sigwait() takes the signal as a plain event, so no work runs in a signal handler.
static void *stop_thread(void *arg)
{
    sigset_t *sigs = arg;
    int sig;
    if (sigwait(sigs, &sig) == 0)
        atomic_store(&stop_requested, 1);
    return NULL;
}

// superd's counters name -> ping_counter mapped read-only (first 8 bytes); 0 on success.
// -1 (message printed) if shm_open() or mmap() fails.
static int map_ping_counter(const char *name)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1)
        return fail_msg("ping counter %s: shm_open: %s", name, strerror(errno));
    void *p = mmap(NULL, sizeof(uint64_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return fail_msg("ping counter %s: mmap: %s", name, strerror(errno));
    ping_counter = p;
    return 0;
}

// store name -> store mapped read-only (PROT_READ), so inspectd cannot change a frame; 0 on
// success. -1 (message printed) if it is missing, empty or refused by store_check().
static int map_store(const char *name)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1)
        return fail_msg("frame store %s: shm_open: %s (has superd loaded it?)", name,
                        strerror(errno));
    struct stat st;
    if (fstat(fd, &st) == -1 || st.st_size <= 0) {
        close(fd);
        return fail_msg("frame store %s: refused: cannot read its size, or it is empty", name);
    }
    size_t len = (size_t)st.st_size;
    void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
    // the mapping stays after the descriptor is closed
    close(fd);
    if (p == MAP_FAILED)
        return fail_msg("frame store %s: mmap: %s", name, strerror(errno));
    char err[STORE_ERR_LEN];
    if (store_check(p, len, err, sizeof err) != STORE_OK) {
        munmap(p, len);
        return fail_msg("frame store %s: refused: %s", name, err);
    }
    store = p;
    store_base = p;
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: inspectd -c <config file> [-s <store name>] "
            "[-o <log folder> -r <run-info.txt> -p <ping counter shm name>]\n");
    return 1;
}

// -c config [-s store] [-o dir -r run-info -p counters] -> bursts until SIGTERM/SIGINT; 0 when
// clean. 1 on a start-up error, a failed CSV, or dropped burst rows, so a loss is never silent.
int main(int argc, char **argv)
{
    const char *conf = NULL, *store_name = CS_STORE_NAME, *runinfo = NULL, *pingshm = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:s:o:r:p:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 's': store_name = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pingshm = optarg; break;
        default: return usage();
        }
    }
    if (!conf || optind != argc)
        return usage();
    if ((outdir || runinfo || pingshm) && !(outdir && runinfo && pingshm)) {
        fprintf(stderr, "inspectd: -o, -r and -p go together\n");
        return usage();
    }

    if (load_settings(conf, &set) != 0)
        return 1;
    if (map_store(store_name) != 0)
        return 1;
    if (outdir) {
        if (stamp_read_run_info(&run_info, runinfo) != STAMP_OK)
            return fail_msg("run-info: %s", run_info.err), 1;
        if (map_ping_counter(pingshm) != 0)
            return 1;
        if (access(outdir, W_OK) != 0)
            return fail_msg("log folder %s: %s", outdir, strerror(errno)), 1;
        char path[1024];
        snprintf(path, sizeof path, "%s/inspectd-burst.csv", outdir);
        if (access(path, F_OK) == 0)
            return fail_msg("%s exists already; inspectd never overwrites an earlier run's "
                            "file", path), 1;
    }
    // Allocated once here: no allocation while frames are being processed.
    for (int i = 0; i < 2; i++) {
        pass_buf[i] = malloc(store->frame_bytes);
        if (!pass_buf[i])
            return fail_msg("out of memory for a %llu-byte frame buffer",
                            (unsigned long long)store->frame_bytes), 1;
    }

    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;
    pthread_t stopper;
    if (pthread_create(&stopper, NULL, stop_thread, &stop_sigs) != 0)
        return fail_msg("pthread_create failed"), 1;

    // Pin only this working thread to core 0 (bit 0); ThreadCtl() sets the runmask per thread.
    // The stop thread only waits for a signal, so it stays unpinned.
    if (set.pin_core0) {
        unsigned mask = 0x1;
        if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1)
            return fail_msg("ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, core 0): %s",
                            strerror(errno)), 1;
    }
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = INSPECTD_PRIO;
    // SCHED_FIFO: this thread runs until it blocks or a higher priority (focusd) is ready.
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", INSPECTD_PRIO,
                        strerror(errno)), 1;

    printf("inspectd: SYNTHETIC AI load (box-filter passes, not a real model): pid %d, "
           "priority %d, %s; load %g x T per frame; capture deadline %g periods; store %s: "
           "%u frames of %ux%u; burst log %s (capacity %d rows)\n", (int)getpid(),
           INSPECTD_PRIO, set.pin_core0 ? "pinned to core 0" : "not pinned", set.load_t,
           set.deadline_periods, store_name, store->frame_count, store->width, store->height,
           outdir ? outdir : "not written (no -o)", BURST_ROWS);
    fflush(stdout);

    struct cs_clock clk;
    int connected = cam_connect(&clk) == 0;
    if (connected) {
        printf("inspectd: connected to camd: t0 %lld ns, T %lld ns\n", (long long)clk.t0_ns,
               (long long)clk.period_ns);
        fflush(stdout);
    }
    while (connected && !atomic_load(&stop_requested)) {
        int64_t load_ns = llround(set.load_t * (double)clk.period_ns);
        int64_t deadline_ns = llround(set.deadline_periods * (double)clk.period_ns);
        union cs_capture_msg m;
        memset(&m, 0, sizeof m);
        m.i.client = CS_CLIENT_INSPECTD;
        int rc = cam_devctl(CS_DCMD_CAPTURE_LATEST, &m, sizeof m, deadline_ns);
        enum sweep_capture_rc cls = sweep_capture_rc_from_errno(rc);
        if (cls == SWEEP_CAP_REPLY && m.o.slot >= 0 && (uint32_t)m.o.slot < store->frame_count) {
            n_frames++;
            int64_t t_start = now_ns();
            int64_t t_end = burst(m.o.slot, t_start, load_ns);
            if (burst_n < BURST_ROWS)
                bursts[burst_n++] = (struct burst_row){ t_start, t_end };
            else
                burst_dropped++;
            int64_t len = t_end - t_start;
            total_burst_ns += len;
            if (len > longest_burst_ns)
                longest_burst_ns = len;
        } else if (cls == SWEEP_CAP_TIMEOUT) {
            // A timeout is never a reason to reconnect: just ask again.
            n_timeouts++;
        } else if (cls == SWEEP_CAP_GONE) {
            // camd is gone (ESRCH or EBADF): reconnect, and get the new camd's clock.
            close(fd_cam);
            fd_cam = -1;
            n_reconnects++;
            connected = cam_connect(&clk) == 0;
        } else {
            // for example ENODATA (tile not in the store): ask again one period later
            n_errors++;
            sleep_until(now_ns() + clk.period_ns);
        }
    }

    int rc = 0;
    if (burst_dropped > 0) {
        fail_msg("%ld burst rows did not fit in the log (capacity %d)", burst_dropped,
                 BURST_ROWS);
        rc = 1;
    }
    // Written only after the stop, so inspectd never touches disk while a sweep runs.
    if (outdir && write_csv() != 0)
        rc = 1;
    printf("inspectd: stopped (SYNTHETIC AI load); %ld frames, %ld bursts, %lld whole filter "
           "passes; longest burst %.3f ms, mean %.3f ms (superd's ping deadline is 2000 ms); "
           "%ld capture timeouts, %ld reconnects, %ld other errors; checksum %u; %s\n",
           n_frames, burst_n, total_passes, longest_burst_ns / 1e6,
           burst_n ? total_burst_ns / 1e6 / (double)burst_n : 0.0, n_timeouts, n_reconnects,
           n_errors, (unsigned)checksum,
           outdir ? (rc ? "WRITING FAILED or rows dropped" : "inspectd-burst.csv written")
                  : "no CSV (no -o)");
    return rc;
}
