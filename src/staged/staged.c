// Simulated stage on /dev/focus and /dev/focus_sim: moves, reported and true z -> staged-move.csv.

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <secpol/secpol.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/motion/motion.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/tiles/tiles.h"

// staged's own priority; with inheritance it runs at its caller's
#define STAGED_PRIO     10
#define STOP_PULSE_PRIO 10

// Most AUTOFOCUS calls a config may make: at most 13 move rows each, and the 100-tile demo with
// every tile retried is 200 calls; 13,000 rows of 32 bytes (416 KB) allocated once at start.
#define LOG_MAX_CALLS 1000
#define LOG_ROWS      (13 * LOG_MAX_CALLS)

// Targets beyond +-100,000 µm (10 cm) are refused as nonsense
#define Z_LIMIT_UM 100000.0
// SWEEP: "already at z_start" to within this, µm
#define SWEEP_START_TOL_UM 1e-6
// Tile changes kept for POS_AT
#define TILE_HISTORY 8

struct settings {
    // Speed, accel, step, backlash, drift, drift seed, command delay
    struct motion_params mp;
    double  cmd_delay_ms;
    double  xy_delay_ms;
    int64_t xy_delay_ns;
    uint64_t seed;
};

// About 90 KB: kept off the stack
static struct config cfg;
static struct tiles tiles;
static struct stamp_run_info run_info;

static int fail_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("staged: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return -1;
}

// Takes the config path, reads every staged.* key into *s and refuses any unknown staged.* or run.*
// key. Returns -1 after printing the error.
static int load_settings(const char *path, struct settings *s)
{
    struct motion_params *p = &s->mp;
    motion_params_default(p);
    double speed = p->speed_um_s, accel = p->accel_um_s2, step = p->step_um;
    double backlash = p->backlash_um, drift = p->drift_um_s;

    int rc = config_load(&cfg, path);
    if (rc == CONFIG_OK) rc = config_seed(&cfg, &s->seed);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.speed_um_s", speed, &speed);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.accel_um_s2", accel, &accel);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.step_um", step, &step);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.backlash_um", backlash, &backlash);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.drift_um_s", drift, &drift);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.cmd_delay_ms", 0.0,
                                                &s->cmd_delay_ms);
    // ASSUMPTION: xy_delay_ms = 1000 ms, about one tile pitch (800 to 1000 steps) at the firmware's
    // default 1000 steps/s.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "staged.xy_delay_ms", 1000.0,
                                                &s->xy_delay_ms);
    if (rc == CONFIG_OK) rc = config_finish(&cfg, "staged");
    if (rc != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg));

    if (!(speed > 0 && speed <= 1000) || !(accel >= 0 && accel <= 1e6) ||
        !(step > 0 && step <= 10) || !(backlash >= 0 && backlash <= 1000) ||
        !(drift >= 0 && drift <= 10) || !(s->cmd_delay_ms >= 0 && s->cmd_delay_ms <= 10000) ||
        !(s->xy_delay_ms >= 0 && s->xy_delay_ms <= 60000))
        return fail_msg("config: %s: a staged.* value is out of range (speed_um_s above 0 up "
                        "to 1000; accel_um_s2 0 (no ramp) to 1e6; step_um above 0 up to 10; "
                        "backlash_um 0 to 1000; drift_um_s 0 to 10; cmd_delay_ms 0 to 10000; "
                        "xy_delay_ms 0 to 60000)", cfg.name);

    p->speed_um_s = speed;
    p->accel_um_s2 = accel;
    p->step_um = step;
    p->backlash_um = backlash;
    p->drift_um_s = drift;
    // The run's drift rate is drawn from its seed
    p->drift_seed = s->seed;
    p->cmd_delay_ns = llround(s->cmd_delay_ms * 1e6);
    s->xy_delay_ns = llround(s->xy_delay_ms * 1e6);
    return 0;
}

// ---- the stage's state

static struct settings set;
static struct motion_stage stage;

// Tile changes, newest first; an entry's tile counts from t_from_ns on, the start tile's from
// INT64_MIN.
static struct { int64_t t_from_ns; int tile; } tile_hist[TILE_HISTORY];
static int tile_hist_n;
// 1 once the start entry has fallen off
static int tile_hist_evicted;

// The XY move in progress, if any.
static struct {
    // 0 before the first XY move
    int64_t t_arrive_ns;
    // 1 while a client waits for its answer
    int     pending;
    // That client's receive ID
    rcvid_t rcvid;
    // The answer it will get
    struct cs_move_xy_out out;
    timer_t timer;
    int     timer_live;
} xy;

// staged-move log rows, 32 bytes each, written only when staged stops.
enum { KIND_MOVE, KIND_SWEEP, KIND_MOVE_XY };
static const char *const kind_name[] = { "move", "sweep", "move_xy" };
struct log_row {
    int64_t t0_ns;
    // NAN for move_xy: written as an empty field
    double  z_target_um;
    // NAN for move_xy
    double  true_z_end_um;
    int32_t tile;
    int32_t kind;
};
_Static_assert(sizeof(struct log_row) <= 32, "results-format: at most 32 bytes per row");
static struct log_row log_rows[LOG_ROWS];
static long log_n, log_dropped;

// Set by main() for the main loop.
static int chid, self_coid, xy_pulse_code, stop_pulse_code;
static iofunc_attr_t attr_focus, attr_sim;
// The policy's clearsweep_stage permissions a client's type needs to open /dev/focus (move) or
// /dev/focus_sim (true_z) for read or write.
static secpol_permission_t *perm_move, *perm_true_z;
static volatile int stop_requested;

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

// Returns the tile at time t (ns), or -1 if t is older than the oldest change kept.
static int tile_at(int64_t t)
{
    for (int i = 0; i < tile_hist_n; i++)
        if (t >= tile_hist[i].t_from_ns)
            return tile_hist[i].tile;
    return tile_hist_evicted ? -1 : tile_hist[tile_hist_n - 1].tile;
}

static void tile_push(int64_t t_from, int tile)
{
    int keep = tile_hist_n < TILE_HISTORY ? tile_hist_n : TILE_HISTORY - 1;
    if (tile_hist_n == TILE_HISTORY)
        tile_hist_evicted = 1;
    memmove(&tile_hist[1], &tile_hist[0], (size_t)keep * sizeof tile_hist[0]);
    tile_hist[0].t_from_ns = t_from;
    tile_hist[0].tile = tile;
    tile_hist_n = keep + 1;
}

static void log_add(int64_t t0, int kind, int tile, double z_target, double true_z_end)
{
    if (log_n == LOG_ROWS) {
        log_dropped++;
        return;
    }
    log_rows[log_n++] = (struct log_row){ t0, z_target, true_z_end, tile, kind };
}

// ---- the commands

// Returns 1 if a z move or an XY move has not ended by now.
static int stage_busy(int64_t now)
{
    return now < motion_stage_last_move(&stage)->t_end_ns || now < xy.t_arrive_ns;
}

// MOVE and SWEEP: commands a z move from the last target and fills *plan. Returns EOK, EBUSY,
// EINVAL or EOVERFLOW.
static int do_z_move(int64_t now, int kind, double target, double speed, struct cs_plan *plan)
{
    if (stage_busy(now))
        return EBUSY;
    if (!isfinite(target) || fabs(target) > Z_LIMIT_UM || !isfinite(speed) || speed < 0 ||
        speed > set.mp.speed_um_s)
        return EINVAL;
    if (speed == 0)
        speed = set.mp.speed_um_s;
    int rc = motion_stage_command(&stage, now, target, speed, set.mp.accel_um_s2);
    if (rc == MOTION_EBUSY)
        return EBUSY;
    if (rc != MOTION_OK)
        return EINVAL;
    const struct motion_move *m = motion_stage_last_move(&stage);
    *plan = (struct cs_plan){ m->t0_ns, m->t_end_ns, m->z0_um, m->z1_um, m->speed_um_s,
                              m->accel_um_s2 };
    // True z once the true motion has ended (planned end plus the delay). No later command changes
    // it: the next is accepted only from t_end on and its true motion starts a delay after that.
    double true_end = NAN;
    if (motion_stage_true_z(&stage, m->t_end_ns + set.mp.cmd_delay_ns, &true_end) != MOTION_OK)
        true_end = NAN;
    log_add(now, kind, tile_at(now), target, true_end);
    return EOK;
}

// The XY timer's pulse: the delay has passed, so answer the waiting client if it still waits.
static int on_xy_pulse(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    if (xy.timer_live) {
        timer_delete(xy.timer);
        xy.timer_live = 0;
    }
    if (xy.pending) {
        struct {
            struct _io_devctl_reply hdr;
            struct cs_move_xy_out   out;
        } r;
        memset(&r, 0, sizeof r);
        r.hdr.nbytes = sizeof r.out;
        r.out = xy.out;
        // Fails with ESRCH if the client has gone; nothing more to do then.
        MsgReply(xy.rcvid, EOK, &r, sizeof r);
        xy.pending = 0;
    }
    return 0;
}

// MOVE_XY: returns EOK with *out filled for an answer now, _RESMGR_NOREPLY when the answer is held
// until the delay has passed, or an error number.
static int do_move_xy(resmgr_context_t *ctp, int64_t now, int tile, struct cs_move_xy_out *out)
{
    // A held reply not yet sent also counts as busy, so its client and timer are never replaced
    if (stage_busy(now) || xy.pending)
        return EBUSY;
    if (tile < 0 || tile >= tiles.n)
        return EINVAL;
    int same = (tile == tile_at(now));
    int64_t t_arrive = same ? now : now + set.xy_delay_ns;
    *out = (struct cs_move_xy_out){ now, t_arrive, tile, 0 };
    if (same || set.xy_delay_ns == 0) {
        if (!same)
            tile_push(t_arrive, tile);
        log_add(now, KIND_MOVE_XY, tile, NAN, NAN);
        return EOK;
    }

    // Hold the reply: the client stays reply-blocked while the thread serves others. The one-shot
    // timer's pulse carries the client's priority, so the answer goes out at that priority.
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self_coid, ctp->info.priority, xy_pulse_code, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1)
        return errno;
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_sec = t_arrive / 1000000000;
    its.it_value.tv_nsec = t_arrive % 1000000000;
    if (timer_settime(tid, TIMER_ABSTIME, &its, NULL) == -1) {
        int e = errno;
        timer_delete(tid);
        return e;
    }
    xy.timer = tid;
    xy.timer_live = 1;
    xy.pending = 1;
    xy.rcvid = ctp->rcvid;
    xy.out = *out;
    xy.t_arrive_ns = t_arrive;
    tile_push(t_arrive, tile);
    log_add(now, KIND_MOVE_XY, tile, NAN, NAN);
    return _RESMGR_NOREPLY;
}

// The open handler for both paths: a read or write open needs the path's permission for the
// client's type, then opens as usual. EPERM if the policy refuses it.
static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    // stat() opens with neither access and gets no devctl, so only access needs the check.
    if (msg->connect.ioflag & (_IO_FLAG_RD | _IO_FLAG_WR)) {
        const secpol_permission_t *perm = handle == &attr_sim ? perm_true_z : perm_move;
        // ctp->info carries the client's security type; staged's own type names the object.
        // With no policy loaded this allows root clients only.
        if (secpol_check_permission(&ctp->info, secpol_type_id(), perm) != 0)
            return EPERM;
    }
    return iofunc_open_default(ctp, msg, handle, extra);
}

// The devctl handler for both paths: checks access, size and padding, runs the command, replies.
static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;

    // RESMGR_OCB_T is void here; ours are the default OCBs
    const iofunc_ocb_t *o = ocb;
    // A handle opened without read or write skipped io_open's check, so it may not command.
    if (!(o->ioflag & (_IO_FLAG_RD | _IO_FLAG_WR)))
        return EPERM;
    int sim = (o->attr == &attr_sim);
    int dcmd = msg->i.dcmd;
    // Bytes of client data actually received after the header.
    size_t have = ctp->size > sizeof msg->i ? ctp->size - sizeof msg->i : 0;
    // A devctl's data sits after its header.
    void *in = _IO_INPUT_PAYLOAD(msg);
    void *out = _IO_OUTPUT_PAYLOAD(msg);
    int64_t now = now_ns();
    size_t nbytes = 0;
    int rc;

    if (sim != (dcmd == CS_DCMD_POS_AT))
        // POS_AT only on /dev/focus_sim, the others only on /dev/focus, so only camd sees true z
        return ENOTTY;

    switch (dcmd) {
    case CS_DCMD_MOVE: {
        union cs_move_msg m;
        if (have < sizeof m.i)
            return EINVAL;
        memcpy(&m.i, in, sizeof m.i);
        rc = do_z_move(now, KIND_MOVE, m.i.z_target_um, m.i.speed_um_s, &m.o);
        if (rc != EOK)
            return rc;
        memcpy(out, &m.o, sizeof m.o);
        nbytes = sizeof m.o;
        break;
    }
    case CS_DCMD_SWEEP: {
        union cs_sweep_msg m;
        if (have < sizeof m.i)
            return EINVAL;
        memcpy(&m.i, in, sizeof m.i);
        if (stage_busy(now))
            return EBUSY;
        if (!isfinite(m.i.z_start_um) ||
            fabs(motion_stage_last_move(&stage)->z1_um - m.i.z_start_um) > SWEEP_START_TOL_UM)
            // Not at the sweep's start
            return EINVAL;
        double z_end = m.i.z_end_um, speed = m.i.speed_um_s;
        rc = do_z_move(now, KIND_SWEEP, z_end, speed, &m.o);
        if (rc != EOK)
            return rc;
        memcpy(out, &m.o, sizeof m.o);
        nbytes = sizeof m.o;
        break;
    }
    case CS_DCMD_GET_POS: {
        struct cs_pos p;
        memset(&p, 0, sizeof p);
        p.t_ns = now;
        if (motion_stage_reported_z(&stage, now, &p.z_reported_um) != MOTION_OK)
            // Cannot happen: now is never older than the newest move
            return EIO;
        p.step_um = set.mp.step_um;
        p.tile = tile_at(now);
        memcpy(out, &p, sizeof p);
        nbytes = sizeof p;
        break;
    }
    case CS_DCMD_MOVE_XY: {
        union cs_move_xy_msg m;
        if (have < sizeof m.i)
            return EINVAL;
        memcpy(&m.i, in, sizeof m.i);
        struct cs_move_xy_out o;
        rc = do_move_xy(ctp, now, m.i.tile, &o);
        if (rc != EOK)
            // An error number, or _RESMGR_NOREPLY
            return rc;
        memcpy(out, &o, sizeof o);
        nbytes = sizeof o;
        break;
    }
    case CS_DCMD_POS_AT: {
        union cs_pos_at_msg m;
        if (have < sizeof m.i)
            return EINVAL;
        memcpy(&m.i, in, sizeof m.i);
        int64_t t = m.i.t_ns;
        if (t > now)
            // The future can still change
            return ERANGE;
        double z;
        int tile = tile_at(t);
        if (tile < 0 || motion_stage_true_z(&stage, t, &z) != MOTION_OK)
            // Older than what is kept
            return ERANGE;
        memset(&m.o, 0, sizeof m.o);
        m.o.t_ns = t;
        m.o.true_z_um = z;
        m.o.tile = tile;
        memcpy(out, &m.o, sizeof m.o);
        nbytes = sizeof m.o;
        break;
    }
    default:
        return ENOTTY;
    }
    memset(&msg->o, 0, sizeof msg->o);
    msg->o.nbytes = (uint32_t)nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nbytes);
}

// A held client wants to give up (signal or TimerTimeout(), seen through _NTO_CHF_UNBLOCK): free
// the MOVE_XY waiter with EINTR. The tile change still happens at t_arrive.
static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_unblock_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;
    struct _msg_info info;
    // MsgInfo()'s _NTO_MI_UNBLOCK_REQ says this held client asked to be unblocked.
    if (xy.pending && xy.rcvid == ctp->rcvid && MsgInfo(ctp->rcvid, &info) != -1 &&
        (info.flags & _NTO_MI_UNBLOCK_REQ)) {
        MsgError(ctp->rcvid, EINTR);
        xy.pending = 0;
    }
    return _RESMGR_NOREPLY;
}

// ---- stopping

static int on_stop_pulse(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    stop_requested = 1;
    return 0;
}

// Waits for SIGTERM or SIGINT, blocked in every other thread, and turns the first into a pulse on
// staged's own channel, so the log is written between requests.
static void *stop_thread(void *arg)
{
    sigset_t *set_ = arg;
    int sig;
    if (sigwait(set_, &sig) == 0)
        MsgSendPulse(self_coid, STOP_PULSE_PRIO, stop_pulse_code, sig);
    return NULL;
}

// ---- writing the log

static const volatile uint64_t *ping_counter;

// Takes a folder, file and format, creates the file (it must not exist), writes the stamp and
// rows(), closes it. Returns -1 after printing the error, removing a half-written file.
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
    int ok = stamp_write(f, format, "staged", &cfg, &run_info, err, sizeof err) == STAMP_OK;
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

static void write_move_rows(FILE *f)
{
    for (long i = 0; i < log_n; i++) {
        const struct log_row *r = &log_rows[i];
        if (r->kind == KIND_MOVE_XY)
            fprintf(f, "%lld,%s,%d,,\n", (long long)r->t0_ns, kind_name[r->kind], r->tile);
        else
            fprintf(f, "%lld,%s,%d,%.6f,%.6f\n", (long long)r->t0_ns, kind_name[r->kind],
                    r->tile, r->z_target_um, r->true_z_end_um);
    }
}

static void write_dropped_row(FILE *f)
{
    fprintf(f, "%lld,staged,log_rows_dropped,,,%ld\n", (long long)now_ns(), log_dropped);
}

// ---- start-up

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

static int usage(void)
{
    fprintf(stderr, "usage: staged -c <config file> -f <frames folder> "
            "[-o <log folder> -r <run-info.txt> -p <ping counter shm name>]\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *frames = NULL, *outdir = NULL, *runinfo = NULL, *pingshm = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:f:o:r:p:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 'f': frames = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pingshm = optarg; break;
        default: return usage();
        }
    }
    if (!conf || !frames || optind != argc)
        return usage();
    if ((outdir || runinfo || pingshm) && !(outdir && runinfo && pingshm)) {
        fprintf(stderr, "staged: -o, -r and -p go together\n");
        return usage();
    }

    if (load_settings(conf, &set) != 0)
        return 1;
    char index[1024];
    if (snprintf(index, sizeof index, "%s/index.txt", frames) >= (int)sizeof index)
        return fail_msg("frames folder name too long"), 1;
    if (tiles_load(&tiles, index) != TILES_OK)
        return fail_msg("tile list: %s", tiles.err), 1;
    if (outdir) {
        if (stamp_read_run_info(&run_info, runinfo) != STAMP_OK)
            return fail_msg("run-info: %s", run_info.err), 1;
        if (map_ping_counter(pingshm) != 0)
            return 1;
        if (access(outdir, W_OK) != 0)
            return fail_msg("log folder %s: %s", outdir, strerror(errno)), 1;
        char path[1024];
        if (snprintf(path, sizeof path, "%s/staged-move.csv", outdir) >= (int)sizeof path)
            return fail_msg("log folder name too long: %s", outdir), 1;
        if (access(path, F_OK) == 0)
            return fail_msg("%s exists already; staged never overwrites an earlier run's file",
                            path), 1;
    }

    // Blocked before any thread starts, so every thread inherits it and only the stop thread's
    // sigwait() takes them.
    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = STAGED_PRIO;
    // SCHED_FIFO at 10: real-time, raised to each client's priority while serving it.
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", STAGED_PRIO,
                        strerror(errno)), 1;

    // ASSUMPTION: the stage starts on tile 0 at its stack middle, rounded to a whole step; every
    // sweep begins with an absolute move anyway.
    const struct tiles_tile *t0 = &tiles.t[0];
    double z_start = round((t0->z_min_um + t0->z_max_um) / 2.0 / set.mp.step_um) *
                     set.mp.step_um;
    if (motion_stage_init(&stage, &set.mp, now_ns(), z_start) != MOTION_OK)
        return fail_msg("motion_stage_init refused the settings"), 1;
    tile_push(INT64_MIN, 0);

    // Handles to the policy's custom permissions; without a policy they fall back to root only.
    perm_move = secpol_get_permission(NULL, "clearsweep_stage", "move", 0);
    perm_true_z = secpol_get_permission(NULL, "clearsweep_stage", "true_z", 0);
    if (!perm_move || !perm_true_z)
        return fail_msg("secpol_get_permission: %s", strerror(errno)), 1;

    // No _NTO_CHF_FIXED_PRIORITY, so priority inheritance stays on; _NTO_CHF_UNBLOCK tells us with
    // a pulse when a held client wants to give up, which the resource-manager library needs.
    chid = ChannelCreate(_NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT);
    if (chid == -1)
        return fail_msg("ChannelCreate: %s", strerror(errno)), 1;
    // The resource-manager library dispatches on our own channel, so the flags above apply.
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp)
        return fail_msg("dispatch_create_channel: %s", strerror(errno)), 1;
    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    connect_funcs.open = io_open;
    io_funcs.devctl = io_devctl;
    io_funcs.unblock = io_unblock;
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    // Root only (mode 0600); a policy limits each path to its client types on top.
    iofunc_attr_init(&attr_focus, S_IFCHR | 0600, NULL, NULL);
    iofunc_attr_init(&attr_sim, S_IFCHR | 0600, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, CS_PATH_FOCUS, _FTYPE_ANY, 0, &connect_funcs, &io_funcs,
                      &attr_focus) == -1)
        return fail_msg("resmgr_attach %s: %s", CS_PATH_FOCUS, strerror(errno)), 1;
    if (resmgr_attach(dpp, &rattr, CS_PATH_FOCUS_SIM, _FTYPE_ANY, 0, &connect_funcs,
                      &io_funcs, &attr_sim) == -1)
        return fail_msg("resmgr_attach %s: %s", CS_PATH_FOCUS_SIM, strerror(errno)), 1;

    // Pulses: the XY timer's and the stop thread's, to our own channel.
    xy_pulse_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_xy_pulse, NULL);
    stop_pulse_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_stop_pulse, NULL);
    if (xy_pulse_code == -1 || stop_pulse_code == -1)
        return fail_msg("pulse_attach: %s", strerror(errno)), 1;
    // A connection to our own channel, for the stop thread's MsgSendPulse().
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1)
        return fail_msg("ConnectAttach: %s", strerror(errno)), 1;
    pthread_t stopper;
    if (pthread_create(&stopper, NULL, stop_thread, &stop_sigs) != 0)
        return fail_msg("pthread_create failed"), 1;

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp)
        return fail_msg("dispatch_context_alloc: %s", strerror(errno)), 1;

    printf("staged: ready: pid %d, priority %d, %d tiles, start tile 0 at z %.4f um; "
           "speed %g um/s, accel %g um/s^2%s, step %g um, backlash %g um, drift %g um/s "
           "(seed %llu: rate %.10f um/s), cmd delay %g ms, xy delay %g ms; log %s\n",
           (int)getpid(), STAGED_PRIO, tiles.n, z_start, set.mp.speed_um_s,
           set.mp.accel_um_s2, set.mp.accel_um_s2 == 0 ? " (no ramp)" : "", set.mp.step_um,
           set.mp.backlash_um, set.mp.drift_um_s, (unsigned long long)set.seed,
           stage.drift_rate_um_s, set.cmd_delay_ms, set.xy_delay_ms,
           outdir ? outdir : "not written (no -o)");
    fflush(stdout);

    int dispatch_err = 0;
    while (!stop_requested) {
        // Wait for one message or pulse, then run its handler.
        dispatch_context_t *got = dispatch_block(ctp);
        if (!got) {
            if (errno == EINTR)
                continue;
            // Leave through the log-writing path below, then exit 1, so no log is lost.
            dispatch_err = errno;
            fail_msg("dispatch_block: %s; writing the log and stopping", strerror(errno));
            break;
        }
        ctp = got;
        dispatch_handler(ctp);
    }

    // Stopped between requests, or after dispatch_block failed: free a client still waiting for
    // MOVE_XY, then write.
    if (xy.pending) {
        MsgError(xy.rcvid, EINTR);
        xy.pending = 0;
    }
    int rc = dispatch_err ? 1 : 0, write_failed = 0;
    if (outdir) {
        if (write_csv(outdir, "staged-move.csv", STAMP_STAGED_MOVE, write_move_rows) != 0)
            write_failed = 1;
        if (log_dropped > 0 &&
            write_csv(outdir, "fault-log-staged.csv", STAMP_FAULT_LOG, write_dropped_row) != 0)
            write_failed = 1;
        rc |= write_failed;
        printf("staged: stopped; %ld log rows written to %s/staged-move.csv, %ld dropped%s\n",
               log_n, outdir, log_dropped, write_failed ? "; WRITING FAILED" : "");
    } else {
        printf("staged: stopped; %ld log rows kept, none written (no -o), %ld dropped\n",
               log_n, log_dropped);
    }
    return rc;
}
