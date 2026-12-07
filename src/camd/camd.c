/*
 * src/camd/camd.c: the simulated camera, a QNX resource manager (task 11).
 *
 *     camd -c <config file> [-s <store name>] [-o <log folder> -r <run-info.txt> -p <ping shm>]
 *
 * superd starts it (src/superd/); it can also be started by hand or by a test once the frame
 * store exists.
 *
 * What it does (docs/plan.md, "camd runs a frame clock and knows nothing about position",
 * "Frames sit in shared memory", "camd has one receiving thread", "camd counts missed frames
 * per client"):
 *   - Maps the frame store (include/clearsweep.h, "The frame store") READ-ONLY and refuses to
 *     start unless lib/store's store_check() accepts it: right magic number and version,
 *     ready flag set, sizes and tables consistent. camd never writes the store, so a camd crash
 *     cannot damage it, and a new camd simply maps it again.
 *   - Runs a frame clock with no thread: t0 is the moment camd started, T = 1 / camd.fps, and
 *     frame k is exposed at t_k = t0 + k x T (lib/frameclock).
 *   - Registers /dev/cam0 and answers four commands (include/clearsweep.h):
 *       GET_CLOCK       t0 and T.
 *       CAPTURE_LATEST  the newest frame k exposed when the request arrived. camd asks staged
 *                       for the TRUE z and tile at t_k (POS_AT on /dev/focus_sim), picks the
 *                       plane of that tile's stack nearest that z (lib/store), and replies with
 *                       the frame number, the camera timestamp (t_k + camd.ts_offset_ms +
 *                       frame k's seeded jitter), the frame's age, this connection's missed
 *                       count and the slot. No z, and no out-of-stack flag: those go only into
 *                       camd's own log (CLAUDE.md, hard rule 4).
 *       PING            answered at once (superd's liveness check).
 *       FAULT           (task 13, from csctl) arms an injected fault: a crash (abort()), a hang
 *                       before receiving the next message, or a hang while holding a request
 *                       (docs/plan.md, "Fault injection for the demo"; include/clearsweep.h,
 *                       "camd: fault injection"). It fires on focusd's after_captures-th
 *                       capture on the armed tile, so it always lands mid-sweep. Just before
 *                       the crash or the hang, camd writes its fault_start row to
 *                       <log folder>/fault-log-camd-<t0 ns>.csv (stamp, row and closing line in
 *                       one go) and closes the file, which hands the bytes to the file system,
 *                       so the row survives the abort() (docs/results-format.md, "Format
 *                       fault-log"). Without -o it prints the row instead.
 *   - Keeps each connection's previous frame number in that connection's own state (its OCB,
 *     below), so focusd's missed count is never reset by inspectd's requests.
 *   - One thread receives every message, at base priority 10 (SCHED_FIFO). The channel keeps
 *     QNX's priority inheritance: while camd serves focusd (50) it runs at 50, and so does
 *     staged while it answers camd's POS_AT for that request ("The chain inherits all the way
 *     down"). camd.inheritance = off (measurement 3, task 14) creates the channel with
 *     _NTO_CHF_FIXED_PRIORITY instead, so camd stays at 10 whoever it serves.
 *   - camd.pin_core0 = on (the default) pins the receiving thread to core 0 at start-up, the
 *     core focusd and inspectd are pinned to (plan, "focusd, camd and inspectd share one
 *     core").
 *   - Keeps one log row per frame it hands out (format camd-frame, docs/results-format.md) in
 *     a fixed array in memory, and writes them only when it is stopped (SIGTERM or SIGINT),
 *     between requests, as its last act, to a NEW file named by its start time:
 *     <log folder>/camd-frame-<t0 ns>.csv. If the array fills, the rows that did not fit are
 *     counted and <log folder>/fault-log-camd-<t0 ns>.csv gets one log_rows_dropped row. Files
 *     are created with O_EXCL, so an old camd's file is never reopened or overwritten. (If a
 *     hang already wrote the fault-log file and camd lived on, the file is rewritten whole,
 *     every row so far, through a temporary file and rename().)
 *   - If waiting for the next message (dispatch_block) fails with any error but an
 *     interruption (EINTR), camd leaves its loop through the same log-writing path, adds a
 *     dispatch_failed row (detail: the error's name) to its fault-log file, and exits 1, so no
 *     log is lost without a trace (m11 review).
 *
 * Options:
 *   -c  the run's config file. camd reads the keys in src/camd/README.md and refuses any other
 *       camd.* or run.* key.
 *   -s  the frame store's shared-memory name; default CS_STORE_NAME ("/clearsweep-frames").
 *   -o  the folder for the log files; needs -r and -p.
 *   -r  run-info.txt, for the stamp (read at start, so a bad file stops camd at once).
 *   -p  the name of superd's shared-memory counters (include/clearsweep.h, "superd": the first
 *       8 bytes are the ping count, a uint64_t); camd maps only those 8 bytes, read-only.
 *
 * Exit code: 0 after a clean stop with every requested file written; 1 on any error. A crash
 * fault ends camd with SIGABRT, from abort().
 *
 * QNX calls (SDP docs: com.qnx.doc.neutrino.lib_ref/topic/<letter>/<name>.html, and the
 * Resource Managers guide, com.qnx.doc.neutrino.resmgr), besides those staged also uses
 * (sched_setscheduler, ChannelCreate, the dispatch_* and resmgr_attach calls, pulse_attach,
 * ConnectAttach, MsgSendPulse, sigwait; see src/staged/staged.c):
 *   shm_open(name, O_RDONLY), fstat(), mmap(PROT_READ, MAP_SHARED)
 *       open the frame store by name and map it so that this process can only read it; fstat
 *       gives its size.
 *   open("/dev/focus_sim"), devctl(fd, CS_DCMD_POS_AT, ...)
 *       ask staged for the true z and tile at t_k. devctl() sends one message and waits for
 *       the reply; staged answers at once. The deadline rule (CLAUDE.md, hard rule 5) is for
 *       messages TO camd; this one goes from camd to staged.
 *   iofunc_funcs_t { ocb_calloc, ocb_free }, iofunc_mount_t, attr.mount
 *       "extending the OCB" (Resource Managers guide): an OCB (open control block) is the
 *       library's record for one open() of our path, handed to every handler for that file
 *       descriptor. Giving the library our own allocate and free functions makes each OCB a
 *       struct cam_ocb, with room for that connection's previous frame number.
 *   abort()  a/abort.html: end the process at once with SIGABRT, as a real crash would; the
 *       kernel then fails every client waiting on camd (focusd's request returns an error) and
 *       superd, camd's parent, learns of the death.
 *   setrlimit(RLIMIT_CORE, {0, 0})  s/setrlimit.html: a core-file size limit of 0, so the
 *       system's dumper writes no core file when the crash fault calls abort().
 *   ChannelCreate(_NTO_CHF_FIXED_PRIORITY | ...)  c/channelcreate.html: with this flag, a
 *       message received on the channel does not change the receiving thread's priority to
 *       the sender's: priority inheritance off (camd.inheritance = off).
 *   ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask)  t/threadctl.html: set which CPU cores
 *       the calling thread may run on (bit 0 = core 0); camd.pin_core0.
 *   clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, ...)  c/clock_nanosleep.html: the hang:
 *       sleep until a CLOCK_MONOTONIC time, receiving nothing meanwhile. SIGKILL (from superd)
 *       still ends the process during the sleep.
 */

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

#define CAMD_PRIO       10      /* plan: camd's own priority; it runs at its caller's */
#define STOP_PULSE_PRIO 10

/*
 * Log size (docs/results-format.md, "Memory bound per config"): at most 3 rows per frame
 * period (1 for focusd, 2 for inspectd), 90 rows a second at 30 fps. LOG_MAX_MINUTES is the
 * longest time limit tools/run_matrix gives a config (its LIMIT_MIN_m3, 32 minutes; task 14,
 * decisions.md m11 review), so no config can outgrow the log: 172,800 rows of 40 bytes,
 * 6.9 MB, allocated once at start. tools/test_run_matrix.py checks the two agree.
 */
#define LOG_MAX_MINUTES 32
#define LOG_ROWS        (90 * 60 * LOG_MAX_MINUTES)

#define OCB_MAX 32              /* open connections at once (focusd, inspectd, superd, ...) */

/* ---- per-connection state ---------------------------------------------------------------- */

struct cam_ocb {
    iofunc_ocb_t hdr;           /* the library's part; must come first */
    int     in_use;
    int     has_prev;           /* 1 once this connection has had a frame */
    int64_t prev_k;             /* its newest frame number so far */
};

/* A fixed pool instead of malloc(), so opening never allocates. */
static struct cam_ocb ocb_pool[OCB_MAX];

/* The library calls these with its own type, iofunc_ocb_t; ours starts with one, so a pointer
 * to a struct cam_ocb is also a pointer to its iofunc_ocb_t, and back. */
static iofunc_ocb_t *ocb_calloc(resmgr_context_t *ctp, iofunc_attr_t *attr)
{
    (void)ctp; (void)attr;
    for (int i = 0; i < OCB_MAX; i++)
        if (!ocb_pool[i].in_use) {
            memset(&ocb_pool[i], 0, sizeof ocb_pool[i]);
            ocb_pool[i].in_use = 1;
            return &ocb_pool[i].hdr;
        }
    errno = ENOMEM;   /* all OCB_MAX in use: the open() fails */
    return NULL;
}

static void ocb_free(iofunc_ocb_t *ocb)
{
    ((struct cam_ocb *)ocb)->in_use = 0;
}

/* ---- settings ---------------------------------------------------------------------------- */

struct settings {
    int64_t  fps;
    double   ts_offset_ms, ts_jitter_ms;
    int64_t  period_ns, ts_offset_ns, ts_jitter_ns;
    uint64_t seed;
    int      inheritance;       /* camd.inheritance: 1 = on (QNX's default), 0 = off */
    int      pin_core0;         /* camd.pin_core0: 1 = run on core 0 only */
};

static struct config cfg;               /* about 90 KB: kept off the stack */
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

/* Read every camd.* key (defaults: src/camd/README.md), then refuse any camd.* or run.* key
 * that was not asked for. */
static int load_settings(const char *path, struct settings *s)
{
    int rc = config_load(&cfg, path);
    /* The seed draws the timestamp jitter (docs/results-format.md, "The seed"). */
    if (rc == CONFIG_OK) rc = config_seed(&cfg, &s->seed);
    /* 30 fps: OpenFlexure's own default (plan, "The frame period T"; decisions.md). */
    if (rc == CONFIG_OK) rc = config_get_int(&cfg, "camd.fps", 30, &s->fps);
    /* The timing knobs default to zero for debugging (plan, "The camera and the stage do not
     * share a perfect clock"); decisions.md gives the moderate and large values. */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "camd.ts_offset_ms", 0.0, &s->ts_offset_ms);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "camd.ts_jitter_ms", 0.0, &s->ts_jitter_ms);
    /* Measurement 3's switch (plan, Flow D): on keeps QNX's priority inheritance on camd's
     * channel; off creates the channel with _NTO_CHF_FIXED_PRIORITY. Default on, the normal
     * case. */
    if (rc == CONFIG_OK) rc = config_get_bool(&cfg, "camd.inheritance", 1, &s->inheritance);
    /* Plan, "focusd, camd and inspectd share one core": on pins camd to core 0. Default on,
     * as in every measurement ("Guest setup for every run"). */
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

/* ---- the camera's state ------------------------------------------------------------------ */

static int64_t t0_ns;                         /* when this camd started: frame 0's exposure */
static const struct cs_store_header *store;   /* the frame store, mapped read-only */
static int fd_sim = -1;                       /* /dev/focus_sim, for POS_AT */

/* Log rows (camd-frame), 40 bytes each, and the count of rows that did not fit. */
struct log_row {
    int64_t frame_no;
    int64_t t_expose_ns;
    double  true_z_um;
    double  plane_z_um;
    int32_t tile;
    int8_t  client;           /* CS_CLIENT_FOCUSD or CS_CLIENT_INSPECTD */
    int8_t  out_of_stack;
    int16_t zero;
};
_Static_assert(sizeof(struct log_row) <= 64, "results-format: at most 64 bytes per row");
static struct log_row log_rows[LOG_ROWS];
static long log_n, log_dropped;
static long n_frames, n_errors;               /* CAPTURE_LATEST answered with a frame / not */

/* Things the main loop needs from main(). */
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

/* ---- fault injection (task 13) ----------------------------------------------------------- */

/* The armed fault, set by FAULT. Only one at a time; a new FAULT replaces it. */
static struct {
    int     armed;
    int     kind;               /* CS_FAULT_ */
    int     tile;               /* or CS_FAULT_ANY_TILE */
    int64_t hang_ns;
    int     after;              /* fire on this many'th matching focusd capture */
    int     seen;               /* matching focusd captures so far */
} fault;
static int64_t hang_before_ns;  /* > 0: a hang_before is due once the current reply is sent */

static const char *fault_name(int kind)
{
    switch (kind) {
    case CS_FAULT_CRASH:        return "crash";
    case CS_FAULT_HANG_BEFORE:  return "hang_before";
    case CS_FAULT_HANG_HOLDING: return "hang_holding";
    default:                    return NULL;
    }
}

/* Rows of this camd's fault-log file, kept as text so the file can be written whole again. */
#define FAULT_ROWS_MAX 8
static char fault_rows[FAULT_ROWS_MAX][128];
static int  fault_n;
static int  fault_file_written;  /* the file exists: later writes replace it whole */
static const char *outdir;

static int write_fault_log(void);

static void fault_row(const char *event, const char *detail, long long value, int has_value)
{
    if (fault_n == FAULT_ROWS_MAX)
        return;   /* cannot happen: at most fault_start, log_rows_dropped, dispatch_failed */
    char v[32] = "";
    if (has_value)
        snprintf(v, sizeof v, "%lld", value);
    snprintf(fault_rows[fault_n++], sizeof fault_rows[0], "%lld,camd,%s,,%s,%s",
             (long long)now_ns(), event, detail ? detail : "", v);
}

/* The fault fires: write the fault_start row to disk first (docs/results-format.md, "Format
 * fault-log"), then crash or hang. Runs while camd holds focusd's capture. */
static void sleep_until(int64_t t);

/* The fault_start row, written to disk at once (or printed, without -o). */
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
        abort();                                 /* holding focusd's request */
    case CS_FAULT_HANG_HOLDING:
        record_fault_start(CS_FAULT_HANG_HOLDING);
        sleep_until(now_ns() + fault.hang_ns);   /* holding focusd's request, unreplied */
        printf("camd: hang_holding ended after %.3f s; carrying on\n", fault.hang_ns / 1e9);
        fflush(stdout);
        break;
    case CS_FAULT_HANG_BEFORE:
        hang_before_ns = fault.hang_ns;          /* the main loop starts it after this reply */
        break;
    }
}

/* FAULT: check and arm. */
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

/* ---- the commands ------------------------------------------------------------------------ */

/* CAPTURE_LATEST. Returns EOK with *out filled, or an error number. */
static int do_capture(struct cam_ocb *ocb, const struct cs_capture_in *in,
                      struct cs_capture_out *out)
{
    if ((in->client != CS_CLIENT_FOCUSD && in->client != CS_CLIENT_INSPECTD) || in->zero != 0)
        return EINVAL;
    /* The newest frame exposed by now, and its true exposure time. */
    int64_t k = frameclock_frame_at(t0_ns, set.period_ns, now_ns());
    int64_t tk = frameclock_t_k(t0_ns, set.period_ns, k);

    /* Where the stage truly was at t_k, and on which tile: staged answers on /dev/focus_sim. */
    union cs_pos_at_msg m;
    memset(&m, 0, sizeof m);
    m.i.t_ns = tk;
    int rc = devctl(fd_sim, CS_DCMD_POS_AT, &m, sizeof m, NULL);
    if (rc != EOK)
        return rc;

    int slot, out_of_stack;
    rc = store_nearest(store, m.o.tile, m.o.true_z_um, &slot, &out_of_stack);
    if (rc == STORE_ENOTILE)
        return ENODATA;   /* stacks.conf did not list this tile */
    if (rc != STORE_OK)
        return EIO;       /* staged sent a z that is not a number: cannot happen */

    int64_t missed = frameclock_missed(ocb->has_prev, ocb->prev_k, k);
    if (!ocb->has_prev || k > ocb->prev_k)
        ocb->prev_k = k;
    ocb->has_prev = 1;

    struct log_row r = { k, tk, m.o.true_z_um, store->frames[slot].z_um, m.o.tile,
                         (int8_t)in->client, (int8_t)out_of_stack, 0 };
    log_add(&r);

    /* An armed fault fires on focusd's after-th capture on its tile (task 13). A crash never
     * returns from fire_fault(); a hang_holding returns after the hang, and the reply below
     * then goes out late. */
    if (fault.armed && in->client == CS_CLIENT_FOCUSD &&
        (fault.tile == CS_FAULT_ANY_TILE || fault.tile == m.o.tile) &&
        ++fault.seen >= fault.after)
        fire_fault();

    memset(out, 0, sizeof *out);
    out->frame_no = k;
    out->t_frame_ns = tk + set.ts_offset_ns + frameclock_jitter_ns(set.seed, k, set.ts_jitter_ns);
    out->missed = missed;
    out->slot = slot;
    out->age_ns = now_ns() - tk;   /* last, just before the reply */
    return EOK;
}

/* The devctl handler for /dev/cam0. */
static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb_)
{
    int status = iofunc_devctl_default(ctp, msg, ocb_);
    struct cam_ocb *ocb = ocb_;   /* RESMGR_OCB_T is void here; ours are struct cam_ocb */
    if (status != _RESMGR_DEFAULT)
        return status;

    /* Bytes of client data after the header actually received. */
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

/* ---- stopping ---------------------------------------------------------------------------- */

static int on_stop_pulse(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    stop_requested = 1;
    return 0;
}

/* Waits for SIGTERM or SIGINT (blocked in every thread, so they arrive only here) and turns
 * the first one into a pulse on camd's own channel. */
static void *stop_thread(void *arg)
{
    sigset_t *sigs = arg;
    int sig;
    if (sigwait(sigs, &sig) == 0)
        MsgSendPulse(self_coid, STOP_PULSE_PRIO, stop_pulse_code, sig);
    return NULL;
}

/* ---- writing the log --------------------------------------------------------------------- */

static const volatile uint64_t *ping_counter;

/* Create dir/file (it must not exist), write the stamp for format, call rows(), close it. */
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
        remove(path);   /* no half-written file is left behind */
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

/* Write <log folder>/fault-log-camd-<t0 ns>.csv with every fault row so far. The first time
 * the file is created (O_EXCL: a new name for each camd); later, it is replaced whole through
 * a temporary file and rename(), so it is never seen half-written. */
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

/* The name of an error number, for the dispatch_failed row (the format wants a name, for
 * example EFAULT; QNX has no function that gives it). */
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
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
        ;
}

/* ---- start-up ---------------------------------------------------------------------------- */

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

/* Map the frame store read-only and check it. */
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
    close(fd);   /* the mapping stays after the descriptor is closed */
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

/* Pin the calling thread to core 0: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) sets the
 * set of cores the thread may run on (bit 0 = core 0) and hands back the previous set
 * (results/bench/checks.txt, check_runmask, shows this call pinning a thread). Threads started
 * later are not pinned by it; camd's only other thread is the stop thread, which just waits
 * for a signal. Returns 0, or -1 after printing the error. */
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
    t0_ns = now_ns();   /* camd's start: frame 0 is exposed now, and the log files' name */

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

    /* SIGTERM and SIGINT are blocked here, before any thread starts, so every thread
     * inherits the block and only the stop thread's sigwait() takes them. */
    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    /* No core file when a crash fault calls abort(): the guest's dumper would otherwise write
     * camd's whole memory, the 530 MB frame store included, to /data, which took about 2 s in
     * the guest before camd's death was even reported (task 13). RLIMIT_CORE = 0 tells it to
     * write nothing; the crash itself (SIGABRT) is unchanged. */
    struct rlimit no_core = { 0, 0 };
    if (setrlimit(RLIMIT_CORE, &no_core) == -1)
        return fail_msg("setrlimit(RLIMIT_CORE, 0): %s", strerror(errno)), 1;

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = CAMD_PRIO;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", CAMD_PRIO,
                        strerror(errno)), 1;

    /* Pin the receiving thread (this one) to core 0, so camd competes with focusd and
     * inspectd for one core (plan, "focusd, camd and inspectd share one core"). */
    if (set.pin_core0 && pin_to_core0() != 0)
        return 1;

    /* The channel. With camd.inheritance on, no _NTO_CHF_FIXED_PRIORITY: priority inheritance
     * stays on, so camd runs at its caller's priority. With it off, _NTO_CHF_FIXED_PRIORITY:
     * camd stays at its own 10 whoever sends (measurement 3; results/bench/checks.txt,
     * check_fixed_priority, shows the flag doing exactly this). */
    unsigned chflags = _NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT;
    if (!set.inheritance)
        chflags |= _NTO_CHF_FIXED_PRIORITY;
    chid = ChannelCreate(chflags);
    if (chid == -1)
        return fail_msg("ChannelCreate: %s", strerror(errno)), 1;
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp)
        return fail_msg("dispatch_create_channel: %s", strerror(errno)), 1;
    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.devctl = io_devctl;
    /* Our own OCBs, one per open(): see "extending the OCB" at the top. nfuncs = 2: only the
     * first two entries (allocate, free) are ours; the library's own locking is used. */
    static iofunc_funcs_t ocb_funcs = { 2, ocb_calloc, ocb_free, NULL, NULL, NULL };
    static iofunc_mount_t mount;
    memset(&mount, 0, sizeof mount);
    mount.funcs = &ocb_funcs;
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    /* Root only until secpol and permissions are set up (a later task); see clearsweep.h. */
    iofunc_attr_init(&attr_cam, S_IFCHR | 0600, NULL, NULL);
    attr_cam.mount = &mount;
    if (resmgr_attach(dpp, &rattr, CS_PATH_CAM, _FTYPE_ANY, 0, &connect_funcs, &io_funcs,
                      &attr_cam) == -1)
        return fail_msg("resmgr_attach %s: %s", CS_PATH_CAM, strerror(errno)), 1;

    /* The stop thread's pulse, to our own channel. */
    stop_pulse_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_stop_pulse, NULL);
    if (stop_pulse_code == -1)
        return fail_msg("pulse_attach: %s", strerror(errno)), 1;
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
            /* Leave through the log-writing path below, then exit 1 (m11 review). */
            dispatch_err = errno;
            fail_msg("dispatch_block: %s; writing the log and stopping", strerror(errno));
            break;
        }
        ctp = got;
        dispatch_handler(ctp);
        if (hang_before_ns > 0) {
            /* hang_before: the trigger capture has been answered; now receive nothing. */
            int64_t ns = hang_before_ns;
            hang_before_ns = 0;
            record_fault_start(CS_FAULT_HANG_BEFORE);
            sleep_until(now_ns() + ns);
            printf("camd: hang_before ended after %.3f s; carrying on\n", ns / 1e9);
            fflush(stdout);
        }
    }

    /* Stopped, between requests (or after dispatch_block failed): write the log. */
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
