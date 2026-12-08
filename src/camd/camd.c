// Simulated camera on /dev/cam0: frames by the stage's true z -> camd-frame and fault-log CSVs.

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/frameclock/frameclock.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/store/store.h"

// camd's own priority; with inheritance on it runs at its caller's
#define CAMD_PRIO       10
#define STOP_PULSE_PRIO 10

// Most minutes a config may run, so the in-memory log never fills: 3 rows per 33 ms frame, 40 bytes
// each, 6.9 MB once at start. Must equal run_matrix's longest limit (test_run_matrix.py checks).
#define LOG_MAX_MINUTES 32
#define LOG_ROWS        (90 * 60 * LOG_MAX_MINUTES)

// Open connections at once (focusd, inspectd, superd, ...)
#define OCB_MAX 32

// Per-connection state, so focusd's missed count never changes on inspectd's requests.

struct cam_ocb {
    // The library's part; must come first
    iofunc_ocb_t hdr;
    int     in_use;
    // 1 once this connection has had a frame
    int     has_prev;
    // Its newest frame number so far
    int64_t prev_k;
};

// A fixed pool, so opening never allocates.
static struct cam_ocb ocb_pool[OCB_MAX];

// The library calls these with iofunc_ocb_t; ours starts with one, so the two pointers convert.
// Returns a free OCB, or NULL with ENOMEM when all OCB_MAX are in use.
static iofunc_ocb_t *ocb_calloc(resmgr_context_t *ctp, iofunc_attr_t *attr)
{
    (void)ctp; (void)attr;
    for (int i = 0; i < OCB_MAX; i++)
        if (!ocb_pool[i].in_use) {
            memset(&ocb_pool[i], 0, sizeof ocb_pool[i]);
            ocb_pool[i].in_use = 1;
            return &ocb_pool[i].hdr;
        }
    // All OCB_MAX in use: the open() fails
    errno = ENOMEM;
    return NULL;
}

static void ocb_free(iofunc_ocb_t *ocb)
{
    ((struct cam_ocb *)ocb)->in_use = 0;
}

struct settings {
    int64_t  fps;
    double   ts_offset_ms, ts_jitter_ms;
    int64_t  period_ns, ts_offset_ns, ts_jitter_ns;
    uint64_t seed;
    // camd.inheritance: 1 = on (QNX's default), 0 = off
    int      inheritance;
    // camd.pin_core0: 1 = run on core 0 only
    int      pin_core0;
};

// About 90 KB: kept off the stack
static struct config cfg;
static struct stamp_run_info run_info;
static struct settings set;

static int fail_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("camd: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return -1;
}

// Takes the config path, reads every camd.* key into *s and refuses any unknown camd.* or run.*
// key. Returns -1 after printing the error.
static int load_settings(const char *path, struct settings *s)
{
    int rc = config_load(&cfg, path);
    // The seed draws the timestamp jitter.
    if (rc == CONFIG_OK) rc = config_seed(&cfg, &s->seed);
    // 30 fps, OpenFlexure's own default.
    if (rc == CONFIG_OK) rc = config_get_int(&cfg, "camd.fps", 30, &s->fps);
    // Timing knobs default to 0 ms for debugging; configs set the moderate and large values.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "camd.ts_offset_ms", 0.0, &s->ts_offset_ms);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "camd.ts_jitter_ms", 0.0, &s->ts_jitter_ms);
    // on keeps QNX's priority inheritance on camd's channel; off is _NTO_CHF_FIXED_PRIORITY.
    if (rc == CONFIG_OK) rc = config_get_bool(&cfg, "camd.inheritance", 1, &s->inheritance);
    // on pins camd to core 0, the core focusd and inspectd share.
    if (rc == CONFIG_OK) rc = config_get_bool(&cfg, "camd.pin_core0", 1, &s->pin_core0);
    if (rc == CONFIG_OK) rc = config_finish(&cfg, "camd");
    if (rc != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg));
    if (!(s->fps >= 1 && s->fps <= 1000) ||
        !(s->ts_offset_ms >= -1000 && s->ts_offset_ms <= 1000) ||
        !(s->ts_jitter_ms >= 0 && s->ts_jitter_ms <= 1000))
        return fail_msg("config: %s: a camd.* value is out of range (fps 1 to 1000; "
                        "ts_offset_ms -1000 to 1000; ts_jitter_ms 0 to 1000)", cfg.name);
    s->period_ns = frameclock_period_ns(s->fps);
    s->ts_offset_ns = llround(s->ts_offset_ms * 1e6);
    s->ts_jitter_ns = llround(s->ts_jitter_ms * 1e6);
    return 0;
}

// When this camd started: frame 0's exposure
static int64_t t0_ns;
// The frame store, mapped read-only so a camd crash cannot damage it
static const struct cs_store_header *store;
// /dev/focus_sim, for POS_AT
static int fd_sim = -1;

// camd-frame log rows, 40 bytes each, written only when camd stops.
struct log_row {
    int64_t frame_no;
    int64_t t_expose_ns;
    double  true_z_um;
    double  plane_z_um;
    int32_t tile;
    // CS_CLIENT_FOCUSD or CS_CLIENT_INSPECTD
    int8_t  client;
    int8_t  out_of_stack;
    int16_t zero;
};
_Static_assert(sizeof(struct log_row) <= 64, "results-format: at most 64 bytes per row");
static struct log_row log_rows[LOG_ROWS];
static long log_n, log_dropped;
// CAPTURE_LATEST answered with a frame, or not
static long n_frames, n_errors;

// Set by main() for the main loop.
static int chid, self_coid, stop_pulse_code;
static iofunc_attr_t attr_cam;
static volatile int stop_requested;

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void log_add(const struct log_row *r)
{
    if (log_n == LOG_ROWS) {
        log_dropped++;
        return;
    }
    log_rows[log_n++] = *r;
}

// The armed fault, set by FAULT; a new FAULT replaces it.
static struct {
    int     armed;
    // CS_FAULT_ code
    int     kind;
    // Or CS_FAULT_ANY_TILE
    int     tile;
    int64_t hang_ns;
    // Fire on this many'th matching focusd capture
    int     after;
    // Matching focusd captures so far
    int     seen;
} fault;
// Above 0 ns: a hang_before is due once the current reply is sent
static int64_t hang_before_ns;

static const char *fault_name(int kind)
{
    switch (kind) {
    case CS_FAULT_CRASH:        return "crash";
    case CS_FAULT_HANG_BEFORE:  return "hang_before";
    case CS_FAULT_HANG_HOLDING: return "hang_holding";
    default:                    return NULL;
    }
}

// fault-log rows, kept as text so the file can be written whole again.
#define FAULT_ROWS_MAX 8
static char fault_rows[FAULT_ROWS_MAX][128];
static int  fault_n;
// The file exists: later writes replace it whole
static int  fault_file_written;
static const char *outdir;

static int write_fault_log(void);

static void fault_row(const char *event, const char *detail, long long value, int has_value)
{
    if (fault_n == FAULT_ROWS_MAX)
        // Cannot happen: at most fault_start, log_rows_dropped, dispatch_failed
        return;
    char v[32] = "";
    if (has_value)
        snprintf(v, sizeof v, "%lld", value);
    snprintf(fault_rows[fault_n++], sizeof fault_rows[0], "%lld,camd,%s,,%s,%s",
             (long long)now_ns(), event, detail ? detail : "", v);
}

static void sleep_until(int64_t t);

// Writes the fault_start row to disk before the crash or hang (printed without -o), while camd
// holds focusd's capture, so the row survives abort().
static void record_fault_start(int kind)
{
    const char *name = fault_name(kind);
    fault_row("fault_start", name, 0, 0);
    if (outdir) {
        if (write_fault_log() != 0)
            fprintf(stderr, "camd: the fault_start row could not be written\n");
    } else {
        printf("camd: fault_start row not written (no -o): %s\n", fault_rows[fault_n - 1]);
    }
    printf("camd: injected fault %s starts now%s\n", name,
           kind == CS_FAULT_CRASH ? ": abort()" : "");
    fflush(stdout);
}

static void fire_fault(void)
{
    fault.armed = 0;
    switch (fault.kind) {
    case CS_FAULT_CRASH:
        record_fault_start(CS_FAULT_CRASH);
        // abort() ends camd with SIGABRT while it holds focusd's request, as a real crash: the
        // kernel fails focusd's send and superd, camd's parent, learns of the death.
        abort();
    case CS_FAULT_HANG_HOLDING:
        record_fault_start(CS_FAULT_HANG_HOLDING);
        // Holding focusd's request unreplied
        sleep_until(now_ns() + fault.hang_ns);
        printf("camd: hang_holding ended after %.3f s; carrying on\n", fault.hang_ns / 1e9);
        fflush(stdout);
        break;
    case CS_FAULT_HANG_BEFORE:
        // The main loop starts it after this reply
        hang_before_ns = fault.hang_ns;
        break;
    }
}

// FAULT: takes the request, checks it and arms it; returns EOK or EINVAL.
static int do_fault(const struct cs_fault_in *in)
{
    if (!fault_name(in->kind) || in->zero != 0 || in->after_captures < 1 ||
        (in->tile < 0 && in->tile != CS_FAULT_ANY_TILE))
        return EINVAL;
    if (in->kind == CS_FAULT_CRASH ? in->hang_ns != 0
                                   : !(in->hang_ns >= INT64_C(1000000) &&
                                       in->hang_ns <= INT64_C(3600000000000)))
        return EINVAL;
    fault.armed = 1;
    fault.kind = in->kind;
    fault.tile = in->tile;
    fault.hang_ns = in->hang_ns;
    fault.after = in->after_captures;
    fault.seen = 0;
    char len[48] = "";
    if (in->kind != CS_FAULT_CRASH)
        snprintf(len, sizeof len, " for %.3f s", in->hang_ns / 1e9);
    printf("camd: fault armed: %s%s, on focusd's capture %d on tile %d%s\n",
           fault_name(in->kind), len, in->after_captures, in->tile,
           in->tile == CS_FAULT_ANY_TILE ? " (any tile)" : "");
    fflush(stdout);
    return EOK;
}

// CAPTURE_LATEST: takes the connection and request, fills *out with the newest frame.
// Returns EOK, or ENODATA, EINVAL or staged's error with no frame and no log row.
static int do_capture(struct cam_ocb *ocb, const struct cs_capture_in *in,
                      struct cs_capture_out *out)
{
    if ((in->client != CS_CLIENT_FOCUSD && in->client != CS_CLIENT_INSPECTD) || in->zero != 0)
        return EINVAL;
    // The newest frame exposed by now, and its true exposure time.
    int64_t k = frameclock_frame_at(t0_ns, set.period_ns, now_ns());
    int64_t tk = frameclock_t_k(t0_ns, set.period_ns, k);

    // devctl() to staged waits for its reply; this message goes from camd, not to it, so it needs
    // no TimerTimeout(). Its answer is the true z and tile at t_k.
    union cs_pos_at_msg m;
    memset(&m, 0, sizeof m);
    m.i.t_ns = tk;
    int rc = devctl(fd_sim, CS_DCMD_POS_AT, &m, sizeof m, NULL);
    if (rc != EOK)
        return rc;

    int slot, out_of_stack;
    rc = store_nearest(store, m.o.tile, m.o.true_z_um, &slot, &out_of_stack);
    if (rc == STORE_ENOTILE)
        // stacks.conf did not list this tile
        return ENODATA;
    if (rc != STORE_OK)
        // staged sent a z that is not a number: cannot happen
        return EIO;

    int64_t missed = frameclock_missed(ocb->has_prev, ocb->prev_k, k);
    if (!ocb->has_prev || k > ocb->prev_k)
        ocb->prev_k = k;
    ocb->has_prev = 1;

    struct log_row r = { k, tk, m.o.true_z_um, store->frames[slot].z_um, m.o.tile,
                         (int8_t)in->client, (int8_t)out_of_stack, 0 };
    log_add(&r);

    // A crash never returns from fire_fault(); a hang_holding returns after the hang, so the reply
    // below goes out late.
    if (fault.armed && in->client == CS_CLIENT_FOCUSD &&
        (fault.tile == CS_FAULT_ANY_TILE || fault.tile == m.o.tile) &&
        ++fault.seen >= fault.after)
        fire_fault();

    memset(out, 0, sizeof *out);
    out->frame_no = k;
    out->t_frame_ns = tk + set.ts_offset_ns + frameclock_jitter_ns(set.seed, k, set.ts_jitter_ns);
    out->missed = missed;
    out->slot = slot;
    // Last, just before the reply
    out->age_ns = now_ns() - tk;
    return EOK;
}

// The devctl handler for /dev/cam0: checks the size and padding, runs the command, replies.
static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb_)
{
    int status = iofunc_devctl_default(ctp, msg, ocb_);
    // RESMGR_OCB_T is void here; ours are struct cam_ocb
    struct cam_ocb *ocb = ocb_;
    if (status != _RESMGR_DEFAULT)
        return status;

    // Bytes of client data actually received after the header.
    size_t have = ctp->size > sizeof msg->i ? ctp->size - sizeof msg->i : 0;
    void *in = _IO_INPUT_PAYLOAD(msg);
    void *out = _IO_OUTPUT_PAYLOAD(msg);
    size_t nbytes = 0;

    switch (msg->i.dcmd) {
    case CS_DCMD_GET_CLOCK: {
        struct cs_clock c = { t0_ns, set.period_ns };
        memcpy(out, &c, sizeof c);
        nbytes = sizeof c;
        break;
    }
    case CS_DCMD_CAPTURE_LATEST: {
        union cs_capture_msg m;
        if (have < sizeof m.i)
            return EINVAL;
        memcpy(&m.i, in, sizeof m.i);
        struct cs_capture_out o;
        int rc = do_capture(ocb, &m.i, &o);
        if (rc != EOK) {
            n_errors++;
            return rc;
        }
        n_frames++;
        memcpy(out, &o, sizeof o);
        nbytes = sizeof o;
        break;
    }
    case CS_DCMD_PING:
        break;
    case CS_DCMD_FAULT: {
        struct cs_fault_in f;
        if (have < sizeof f)
            return EINVAL;
        memcpy(&f, in, sizeof f);
        int rc = do_fault(&f);
        if (rc != EOK)
            return rc;
        break;
    }
    default:
        return ENOTTY;
    }
    memset(&msg->o, 0, sizeof msg->o);
    msg->o.nbytes = (uint32_t)nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nbytes);
}

static int on_stop_pulse(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    stop_requested = 1;
    return 0;
}

// Waits for SIGTERM or SIGINT, blocked in every other thread, and turns the first into a pulse
// on camd's own channel, so the log is written between requests.
static void *stop_thread(void *arg)
{
    sigset_t *sigs = arg;
    int sig;
    if (sigwait(sigs, &sig) == 0)
        MsgSendPulse(self_coid, STOP_PULSE_PRIO, stop_pulse_code, sig);
    return NULL;
}

static const volatile uint64_t *ping_counter;

// Takes a folder, file and format, creates the file (O_EXCL, never an old camd's), writes the stamp
// and rows(), closes it. Returns -1 after printing the error, removing a half-written file.
static int write_csv(const char *dir, const char *file, const char *format,
                     void (*rows)(FILE *))
{
    char path[1024];
    if (snprintf(path, sizeof path, "%s/%s", dir, file) >= (int)sizeof path)
        return fail_msg("log folder name too long: %s", dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd == -1)
        return fail_msg("cannot create %s: %s", path, strerror(errno));
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        return fail_msg("fdopen %s: %s", path, strerror(errno));
    }
    char err[STAMP_ERR_LEN] = "a write to the file failed";
    int ok = stamp_write(f, format, "camd", &cfg, &run_info, err, sizeof err) == STAMP_OK;
    if (ok) {
        rows(f);
        uint64_t pings = *ping_counter;
        ok = pings <= INT64_MAX &&
             stamp_close(f, format, (int64_t)pings, err, sizeof err) == STAMP_OK;
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        // No half-written file is left behind
        remove(path);
        return fail_msg("writing %s failed: %s", path, err);
    }
    return 0;
}

static void write_frame_rows(FILE *f)
{
    for (long i = 0; i < log_n; i++) {
        const struct log_row *r = &log_rows[i];
        fprintf(f, "%lld,%lld,%s,%lld,%.6f,%d,%.6f,%d\n", (long long)t0_ns,
                (long long)r->frame_no, r->client == CS_CLIENT_FOCUSD ? "focusd" : "inspectd",
                (long long)r->t_expose_ns, r->true_z_um, r->tile, r->plane_z_um,
                r->out_of_stack);
    }
}

static void write_fault_rows(FILE *f)
{
    for (int i = 0; i < fault_n; i++)
        fprintf(f, "%s\n", fault_rows[i]);
}

// Writes every fault row so far to fault-log-camd-<t0 ns>.csv: created with O_EXCL the first time,
// later replaced whole through a temporary file and rename(). Returns -1 on error.
static int write_fault_log(void)
{
    char name[96];
    snprintf(name, sizeof name, "fault-log-camd-%lld.csv", (long long)t0_ns);
    if (!fault_file_written) {
        if (write_csv(outdir, name, STAMP_FAULT_LOG, write_fault_rows) != 0)
            return -1;
        fault_file_written = 1;
        return 0;
    }
    char tmp[112], from[1100], to[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", name);
    snprintf(from, sizeof from, "%s/%s", outdir, tmp);
    snprintf(to, sizeof to, "%s/%s", outdir, name);
    remove(from);
    if (write_csv(outdir, tmp, STAMP_FAULT_LOG, write_fault_rows) != 0)
        return -1;
    if (rename(from, to) != 0) {
        remove(from);
        return fail_msg("rename %s to %s: %s", from, to, strerror(errno));
    }
    return 0;
}

// Returns an error number's name for the dispatch_failed row; QNX has no function that gives it.
static const char *errno_name(int e)
{
    static char other[24];
    switch (e) {
    case EFAULT: return "EFAULT";
    case EINVAL: return "EINVAL";
    case ENOMEM: return "ENOMEM";
    case ESRCH:  return "ESRCH";
    case EBADF:  return "EBADF";
    case ENOSYS: return "ENOSYS";
    case EPERM:  return "EPERM";
    case EAGAIN: return "EAGAIN";
    case EIO:    return "EIO";
    default:
        snprintf(other, sizeof other, "errno_%d", e);
        return other;
    }
}

static void sleep_until(int64_t t)
{
    struct timespec ts = { .tv_sec = t / 1000000000, .tv_nsec = t % 1000000000 };
    // An absolute CLOCK_MONOTONIC deadline, so signals that cut the sleep short do not stretch it.
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
        ;
}

// ---- start-up

// Maps only the first 8 bytes of superd's counters, the ping count, read-only.
// Returns -1 after printing the error.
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

// Maps the frame store with shm_open() and mmap(PROT_READ), so camd can only read it, and checks
// it. Returns -1 after printing the error.
static int map_store(const char *name, size_t *len)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1)
        return fail_msg("frame store %s: shm_open: %s (has superd loaded it?)", name,
                        strerror(errno));
    struct stat st;
    if (fstat(fd, &st) == -1) {
        close(fd);
        return fail_msg("frame store %s: fstat: %s", name, strerror(errno));
    }
    if (st.st_size <= 0) {
        close(fd);
        return fail_msg("frame store %s: refused: it is empty", name);
    }
    *len = (size_t)st.st_size;
    void *p = mmap(NULL, *len, PROT_READ, MAP_SHARED, fd, 0);
    // The mapping stays after the descriptor is closed
    close(fd);
    if (p == MAP_FAILED)
        return fail_msg("frame store %s: mmap: %s", name, strerror(errno));
    char err[STORE_ERR_LEN];
    if (store_check(p, *len, err, sizeof err) != STORE_OK) {
        munmap(p, *len);
        return fail_msg("frame store %s: refused: %s", name, err);
    }
    store = p;
    return 0;
}

// ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET) limits the calling thread to the cores in the mask
// (bit 0 = core 0). Returns -1 after printing the error.
static int pin_to_core0(void)
{
    unsigned mask = 0x1;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1)
        return fail_msg("ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, core 0): %s", strerror(errno));
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: camd -c <config file> [-s <store name>] "
            "[-o <log folder> -r <run-info.txt> -p <ping counter shm name>]\n");
    return 1;
}

int main(int argc, char **argv)
{
    // camd's start: frame 0 is exposed now, and the log files' name
    t0_ns = now_ns();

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
        fprintf(stderr, "camd: -o, -r and -p go together\n");
        return usage();
    }

    if (load_settings(conf, &set) != 0)
        return 1;
    size_t store_len;
    if (map_store(store_name, &store_len) != 0)
        return 1;
    if (outdir) {
        if (stamp_read_run_info(&run_info, runinfo) != STAMP_OK)
            return fail_msg("run-info: %s", run_info.err), 1;
        if (map_ping_counter(pingshm) != 0)
            return 1;
        if (access(outdir, W_OK) != 0)
            return fail_msg("log folder %s: %s", outdir, strerror(errno)), 1;
    }
    fd_sim = open(CS_PATH_FOCUS_SIM, O_RDWR);
    if (fd_sim == -1)
        return fail_msg("%s: %s (is staged running?)", CS_PATH_FOCUS_SIM, strerror(errno)), 1;

    // Blocked before any thread starts, so every thread inherits it and only the stop thread's
    // sigwait() takes them.
    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    // A core-file limit of 0: the dumper would otherwise write the 530 MB store to /data on each
    // crash fault, delaying the death's report by about 2 s.
    struct rlimit no_core = { 0, 0 };
    if (setrlimit(RLIMIT_CORE, &no_core) == -1)
        return fail_msg("setrlimit(RLIMIT_CORE, 0): %s", strerror(errno)), 1;

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = CAMD_PRIO;
    // SCHED_FIFO: camd runs until it blocks, never time-sliced against equal priorities.
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", CAMD_PRIO,
                        strerror(errno)), 1;

    // camd competes with focusd and inspectd for one core.
    if (set.pin_core0 && pin_to_core0() != 0)
        return 1;

    // _NTO_CHF_FIXED_PRIORITY stops a received message raising camd to its sender's priority;
    // without it camd runs at its caller's priority.
    unsigned chflags = _NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT;
    if (!set.inheritance)
        chflags |= _NTO_CHF_FIXED_PRIORITY;
    chid = ChannelCreate(chflags);
    if (chid == -1)
        return fail_msg("ChannelCreate: %s", strerror(errno)), 1;
    // The resource-manager library dispatches on our own channel, so the flags above apply.
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp)
        return fail_msg("dispatch_create_channel: %s", strerror(errno)), 1;
    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.devctl = io_devctl;
    // Our own allocate and free make each OCB a struct cam_ocb; nfuncs = 2 leaves locking to the
    // library.
    static iofunc_funcs_t ocb_funcs = { 2, ocb_calloc, ocb_free, NULL, NULL, NULL };
    static iofunc_mount_t mount;
    memset(&mount, 0, sizeof mount);
    mount.funcs = &ocb_funcs;
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    // Root only (mode 0600) until access is restricted another way.
    iofunc_attr_init(&attr_cam, S_IFCHR | 0600, NULL, NULL);
    attr_cam.mount = &mount;
    if (resmgr_attach(dpp, &rattr, CS_PATH_CAM, _FTYPE_ANY, 0, &connect_funcs, &io_funcs,
                      &attr_cam) == -1)
        return fail_msg("resmgr_attach %s: %s", CS_PATH_CAM, strerror(errno)), 1;

    // The stop thread's pulse, to our own channel.
    stop_pulse_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_stop_pulse, NULL);
    if (stop_pulse_code == -1)
        return fail_msg("pulse_attach: %s", strerror(errno)), 1;
    // A side-channel connection to ourselves, for the stop thread's MsgSendPulse().
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1)
        return fail_msg("ConnectAttach: %s", strerror(errno)), 1;
    pthread_t stopper;
    if (pthread_create(&stopper, NULL, stop_thread, &stop_sigs) != 0)
        return fail_msg("pthread_create failed"), 1;

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp)
        return fail_msg("dispatch_context_alloc: %s", strerror(errno)), 1;

    printf("camd: ready: pid %d, priority %d, inheritance %s, %s, t0 %lld ns, T %lld ns "
           "(%lld fps), timestamp "
           "offset %g ms, jitter +-%g ms (seed %llu); store %s: %u frames of %ux%u, %u tiles; "
           "log capacity %d rows; log %s\n", (int)getpid(), CAMD_PRIO,
           set.inheritance ? "on" : "off (_NTO_CHF_FIXED_PRIORITY)",
           set.pin_core0 ? "pinned to core 0" : "not pinned", (long long)t0_ns,
           (long long)set.period_ns, (long long)set.fps, set.ts_offset_ms, set.ts_jitter_ms,
           (unsigned long long)set.seed, store_name, store->frame_count, store->width,
           store->height, store->tile_count, LOG_ROWS, outdir ? outdir : "not written (no -o)");
    fflush(stdout);

    int dispatch_err = 0;
    while (!stop_requested) {
        dispatch_context_t *got = dispatch_block(ctp);
        if (!got) {
            if (errno == EINTR)
                continue;
            // Leave through the log-writing path below, then exit 1, so no log is lost without a
            // trace.
            dispatch_err = errno;
            fail_msg("dispatch_block: %s; writing the log and stopping", strerror(errno));
            break;
        }
        ctp = got;
        dispatch_handler(ctp);
        if (hang_before_ns > 0) {
            // hang_before: the trigger capture has been answered; now receive nothing.
            int64_t ns = hang_before_ns;
            hang_before_ns = 0;
            record_fault_start(CS_FAULT_HANG_BEFORE);
            sleep_until(now_ns() + ns);
            printf("camd: hang_before ended after %.3f s; carrying on\n", ns / 1e9);
            fflush(stdout);
        }
    }

    // Stopped between requests, or after dispatch_block failed: write the log.
    int rc = dispatch_err ? 1 : 0;
    char name[96];
    if (dispatch_err)
        fault_row("dispatch_failed", errno_name(dispatch_err), 0, 0);
    if (outdir) {
        snprintf(name, sizeof name, "camd-frame-%lld.csv", (long long)t0_ns);
        if (write_csv(outdir, name, STAMP_CAMD_FRAME, write_frame_rows) != 0)
            rc = 1;
        if (log_dropped > 0)
            fault_row("log_rows_dropped", NULL, log_dropped, 1);
        if ((log_dropped > 0 || dispatch_err) && write_fault_log() != 0)
            rc = 1;
        printf("camd: stopped; %ld frames handed out, %ld refused; %ld log rows written to "
               "%s/camd-frame-%lld.csv, %ld dropped%s\n", n_frames, n_errors, log_n, outdir,
               (long long)t0_ns, log_dropped, rc ? "; WRITING FAILED" : "");
    } else {
        printf("camd: stopped; %ld frames handed out, %ld refused; %ld log rows kept, none "
               "written (no -o), %ld dropped\n", n_frames, n_errors, log_n, log_dropped);
    }
    return rc;
}
