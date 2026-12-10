// Focus controller: AUTOFOCUS by one of four methods -> focusd-frame and focusd-sweep CSVs.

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
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/focus/focus.h"
#include "../../lib/frameclock/frameclock.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/stats/stats.h"
#include "../../lib/store/store.h"
#include "../../lib/sweep/sweep.h"

// focusd's fixed priority, above scand (30) and httpd (15)
#define FOCUSD_PRIO    50
// K: late frames or timeouts in a row that end a sweep
#define LATE_RUN_MAX   3
// Stops in a stop-and-go sweep
#define STOPGO_IMAGES  9
// Capture attempts per sweep; the fit takes this many
#define MAX_CAPTURES   FOCUS_MAX_FRAMES

// The frame timer
#define PULSE_FRAME (_PULSE_CODE_MINAVAIL + 0)
// The one-shot wait timer
#define PULSE_WAIT  (_PULSE_CODE_MINAVAIL + 1)
// SIGTERM or SIGINT arrived
#define PULSE_STOP  (_PULSE_CODE_MINAVAIL + 2)

// Rows kept in memory: a blood sweep is about 15 captures, a whole zea sweep about 300, far below
// these (about 20 MB). A request that might not fit is refused ENOSPC before anything moves.
#define SWEEP_ROWS 4000
#define FRAME_ROWS 200000

struct settings {
    double sweep_speed_um_s;
    double takeup_um;
    double stopgo_step_um;
    double settle_ms;
    double deadline_periods;
    double clock_deadline_ms;
    double pulse_margin_ms;
    double reconnect_max_ms;
    struct focus_params fp;
    int64_t settle_ns, clock_deadline_ns, pulse_margin_ns, reconnect_max_ns;
    // focusd.pin_core0: 1 = run on core 0 only
    int pin_core0;
};

// About 90 KB: kept off the stack
static struct config cfg;
static struct stamp_run_info run_info;
static struct settings set;

static int fail_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("focusd: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return -1;
}

// Takes the config path, reads every focusd.* key into *s and refuses any unknown focusd.* or run.*
// key. Returns -1 after printing the error.
static int load_settings(const char *path, struct settings *s)
{
    focus_params_default(&s->fp);
    char metric[32];
    int rc = config_load(&cfg, path);
    // One speed, µm/s, for every sweep method.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.sweep_speed_um_s", 10.0,
                                                &s->sweep_speed_um_s);
    // ASSUMPTION: takeup 10 µm, more than staged's default backlash of 6.9 µm.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.takeup_um", 10.0, &s->takeup_um);
    // Stop-and-go: 0.5 µm steps, the smart stack's stepping, and a 50 ms settle.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.stopgo_step_um", 0.5,
                                                &s->stopgo_step_um);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.settle_ms", 50.0, &s->settle_ms);
    // Capture deadline: about two frame periods.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.deadline_periods", 2.0,
                                                &s->deadline_periods);
    // ASSUMPTION: GET_CLOCK deadline 66.7 ms, two periods at 30 fps, as T is not yet known.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.clock_deadline_ms", 66.7,
                                                &s->clock_deadline_ms);
    // ASSUMPTION: the frame pulse comes 1 ms after each frame time.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.pulse_margin_ms", 1.0,
                                                &s->pulse_margin_ms);
    // ASSUMPTION: a request keeps trying to reopen /dev/cam0 for 10,000 ms.
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.reconnect_max_ms", 10000.0,
                                                &s->reconnect_max_ms);
    // The loop's metric, Brenner by default (lib/focus's).
    if (rc == CONFIG_OK) rc = config_get_str(&cfg, "focusd.metric",
                                             focus_metric_name(s->fp.metric), metric,
                                             sizeof metric);
    // on pins focusd to core 0, the core camd and inspectd share.
    if (rc == CONFIG_OK) rc = config_get_bool(&cfg, "focusd.pin_core0", 1, &s->pin_core0);
    if (rc == CONFIG_OK) rc = config_finish(&cfg, "focusd");
    if (rc != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg));

    int found = 0;
    for (int m = 0; m < FOCUS_N_METRICS; m++)
        if (strcmp(metric, focus_metric_name((enum focus_metric)m)) == 0) {
            s->fp.metric = (enum focus_metric)m;
            found = 1;
        }
    if (!found)
        return fail_msg("config: %s: focusd.metric '%s' is not one of brenner, tenengrad, "
                        "laplacian, normvar", cfg.name, metric);
    if (!(s->sweep_speed_um_s > 0 && s->sweep_speed_um_s <= 1000) ||
        !(s->takeup_um > 0 && s->takeup_um <= 1000) ||
        !(s->stopgo_step_um > 0 && s->stopgo_step_um <= 100) ||
        !(s->settle_ms >= 0 && s->settle_ms <= 10000) ||
        !(s->deadline_periods > 0 && s->deadline_periods <= 100) ||
        !(s->clock_deadline_ms > 0 && s->clock_deadline_ms <= 10000) ||
        !(s->pulse_margin_ms >= 0 && s->pulse_margin_ms <= 100) ||
        !(s->reconnect_max_ms >= 0 && s->reconnect_max_ms <= 600000))
        return fail_msg("config: %s: a focusd.* value is out of range (sweep_speed_um_s above 0 "
                        "up to 1000; takeup_um above 0 up to 1000; stopgo_step_um above 0 up to "
                        "100; settle_ms 0 to 10000; deadline_periods above 0 up to 100; "
                        "clock_deadline_ms above 0 up to 10000; pulse_margin_ms 0 to 100; "
                        "reconnect_max_ms 0 to 600000)", cfg.name);
    s->settle_ns = llround(s->settle_ms * 1e6);
    s->clock_deadline_ns = llround(s->clock_deadline_ms * 1e6);
    s->pulse_margin_ns = llround(s->pulse_margin_ms * 1e6);
    s->reconnect_max_ns = llround(s->reconnect_max_ms * 1e6);
    return 0;
}

struct frame_row {
    int64_t frame_no, t_send_ns, t_reply_ns, t_frame_ns, age_ns, camd_missed;
    double  z_est_um, z_naive_um, score;
    int32_t sweep_id, seq;
    // enum sweep_frame_status
    int8_t  status;
    // 1 if a frame came back (frame_no ... z_naive_um are filled)
    int8_t  has_frame;
    int8_t  in_fit;
    int8_t  zero;
};

struct sweep_row {
    int64_t sweep_id, t_request_ns, t_reply_ns, clock_t0_ns, final_move_t0_ns, pings;
    double  z_start_um, z_end_um, peak_z_um;
    int32_t method, status, frames_captured, frames_used, frames_late, frames_timeout;
    int8_t  has_clock, has_final;
};

static struct frame_row frame_rows[FRAME_ROWS];
static long frame_n;
static struct sweep_row sweep_rows[SWEEP_ROWS];
static long sweep_n;

static int chid, self_coid;
static timer_t frame_timer, wait_timer;
static int fd_focus = -1, fd_cam = -1;
static const struct cs_store_header *store;
static size_t store_len;
static const volatile uint64_t *ping_counter;
static volatile int stop_requested;
// The last z move's commanded end (ns): no move before it
static int64_t stage_free_at;
static int64_t sweep_counter;
static int write_failed;
// The stats ring, or NULL if it could not be made (focusd then runs exactly as without it)
static struct cs_stats_header *stats_ring;
// Each ring write's time (ns), for the median and maximum printed at stop
static int32_t stats_write_ns[FRAME_ROWS + SWEEP_ROWS];
static long stats_writes;

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static int64_t pings_now(void)
{
    if (!ping_counter)
        return 0;
    uint64_t p = *ping_counter;
    return p <= INT64_MAX ? (int64_t)p : INT64_MAX;
}

// What can arrive on our channel; name_open()'s larger _IO_CONNECT is received cut short, which is
// fine, as only its 16-bit type is read.
union rx {
    uint16_t             type;
    struct _pulse        pulse;
    struct cs_af_request af;
};

static void reply_busy(rcvid_t rcvid)
{
    struct cs_af_reply r;
    memset(&r, 0, sizeof r);
    r.status = CS_AF_BUSY;
    r.peak_z_um = NAN;
    MsgReply(rcvid, EOK, &r, sizeof r);
}

// Takes anything but the pulse a caller waits for (rcvid 0 is a pulse) and handles it; an AUTOFOCUS
// here arrived mid-request, so it is answered BUSY at once.
static void handle_other(rcvid_t rcvid, const union rx *m)
{
    if (rcvid == 0) {
        switch (m->pulse.code) {
        case PULSE_STOP:
            // Honoured between requests
            stop_requested = 1;
            break;
        case _PULSE_CODE_DISCONNECT:
            // A client process dropped all its connections (_NTO_CHF_DISCONNECT): free our side of
            // them.
            ConnectDetach(m->pulse.scoid);
            break;
        default:
            // A stale timer pulse: nothing to do
            break;
        }
        return;
    }
    if (m->type == _IO_CONNECT)
        // name_open() connecting
        MsgReply(rcvid, EOK, NULL, 0);
    else if (m->type == CS_FOCUSD_MSG_AUTOFOCUS)
        reply_busy(rcvid);
    else
        // Any other I/O or unknown message
        MsgError(rcvid, ENOSYS);
}

// Waits on the channel until a pulse with this code arrives, answering everything else, so a second
// AUTOFOCUS is never left waiting.
static void wait_pulse(int code)
{
    for (;;) {
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        if (rcvid == -1)
            // EINTR: try again
            continue;
        if (rcvid == 0 && m.pulse.code == code)
            return;
        handle_other(rcvid, &m);
    }
}

// Takes every queued pulse with this code without blocking, answering anything else queued; returns
// how many there were.
static int drain_pulses(int code)
{
    int n = 0;
    for (;;) {
        uint64_t zero = 0;
        // A zero receive timeout makes MsgReceive() return ETIMEDOUT at once when nothing is
        // queued.
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &zero, NULL) == -1)
            return n;
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        if (rcvid == -1) {
            if (errno == ETIMEDOUT)
                // Nothing more queued
                return n;
            continue;
        }
        if (rcvid == 0 && m.pulse.code == code)
            n++;
        else
            handle_other(rcvid, &m);
    }
}

static int set_timer(timer_t t, int64_t first_ns, int64_t interval_ns)
{
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_sec = first_ns / 1000000000;
    its.it_value.tv_nsec = first_ns % 1000000000;
    its.it_interval.tv_sec = interval_ns / 1000000000;
    its.it_interval.tv_nsec = interval_ns % 1000000000;
    return timer_settime(t, TIMER_ABSTIME, &its, NULL);
}

static void stop_timer(timer_t t)
{
    struct itimerspec its;
    // it_value 0 disarms the timer
    memset(&its, 0, sizeof its);
    timer_settime(t, 0, &its, NULL);
}

// Waits on the channel, not in a sleep, until CLOCK_MONOTONIC reaches t (ns).
static void wait_until(int64_t t)
{
    if (t <= now_ns())
        return;
    if (set_timer(wait_timer, t, 0) == -1) {
        // Cannot happen with a valid timer; sleeping only delays BUSY.
        struct timespec ts = { (time_t)(t / 1000000000), (long)(t % 1000000000) };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
        return;
    }
    wait_pulse(PULSE_WAIT);
}

// ---- the stats ring

// Takes a record; puts it in the ring (if there is one) and keeps how long that took.
static void stats_put(const struct cs_stats_entry *e)
{
    if (!stats_ring)
        return;
    int64_t t0 = now_ns();
    stats_ring_write(stats_ring, e);
    int64_t dt = now_ns() - t0;
    if (stats_writes < (long)(sizeof stats_write_ns / sizeof stats_write_ns[0]))
        stats_write_ns[stats_writes++] = dt > INT32_MAX ? INT32_MAX : (int32_t)dt;
}

// Takes a row that holds a frame and its method; records what focusd knows of it now.
static void stats_frame(const struct frame_row *r, int method)
{
    struct cs_stats_entry e;
    memset(&e, 0, sizeof e);
    e.kind = CS_STATS_KIND_FRAME;
    e.method = method;
    e.sweep_id = r->sweep_id;
    e.frame_no = r->frame_no;
    e.t_frame_ns = r->t_frame_ns;
    e.z_est_um = r->z_est_um;
    e.score = r->status == SWEEP_SCORED ? r->score : NAN;
    e.peak_z_um = NAN;
    stats_put(&e);
}

static void stats_sweep_end(const struct cs_af_reply *rep, int method)
{
    struct cs_stats_entry e;
    memset(&e, 0, sizeof e);
    e.kind = CS_STATS_KIND_SWEEP_END;
    e.method = method;
    e.sweep_id = rep->sweep_id;
    e.z_est_um = NAN;
    e.score = NAN;
    e.peak_z_um = rep->peak_z_um;
    e.t_taken_ns = rep->t_taken_ns;
    e.status = rep->status;
    e.frames_used = rep->frames_used;
    e.frames_missed = rep->frames_missed;
    stats_put(&e);
}

// ---- staged

// Takes a target (µm), waits for the last move's planned end (staged refuses earlier with EBUSY),
// then MOVEs at top speed; fills *plan. Returns EOK or staged's error.
static int stage_move(double target, struct cs_plan *plan)
{
    wait_until(stage_free_at);
    union cs_move_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_target_um = target;
    // 0 means staged.speed_um_s
    m.i.speed_um_s = 0;
    int rc = devctl(fd_focus, CS_DCMD_MOVE, &m, sizeof m, NULL);
    if (rc == EOK) {
        *plan = m.o;
        stage_free_at = m.o.t_end_ns;
    }
    return rc;
}

static int stage_sweep(double z0, double z1, double speed, struct cs_plan *plan)
{
    wait_until(stage_free_at);
    union cs_sweep_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_start_um = z0;
    m.i.z_end_um = z1;
    m.i.speed_um_s = speed;
    int rc = devctl(fd_focus, CS_DCMD_SWEEP, &m, sizeof m, NULL);
    if (rc == EOK) {
        *plan = m.o;
        stage_free_at = m.o.t_end_ns;
    }
    return rc;
}

static int stage_get_pos(struct cs_pos *pos)
{
    memset(pos, 0, sizeof *pos);
    return devctl(fd_focus, CS_DCMD_GET_POS, pos, sizeof *pos, NULL);
}

// Takes the sweep start (µm), moves takeup_um below it then up to it, so the last approach is
// upward and true z follows commanded z from the sweep's first step. Returns EOK or staged's error.
static int takeup(double z_start)
{
    struct cs_plan p;
    int rc = stage_move(z_start - set.takeup_um, &p);
    if (rc == EOK)
        rc = stage_move(z_start, &p);
    if (rc == EOK)
        wait_until(stage_free_at);
    return rc;
}

// ---- camd

// One devctl() to camd under a deadline (ns); returns EOK or an error number, ETIMEDOUT if it
// passed. If TimerTimeout() fails, nothing is sent and its errno is returned.
static int cam_devctl(int cmd, void *buf, size_t n, int64_t deadline_ns)
{
    if (fd_cam == -1)
        return EBADF;
    uint64_t ns = (uint64_t)deadline_ns;
    // The deadline covers only the next kernel call, the devctl() below, both while it waits to
    // be received and for the reply.
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
        == -1)
        return errno;
    return devctl(fd_cam, cmd, buf, n, NULL);
}

static void cam_close(void)
{
    if (fd_cam != -1)
        close(fd_cam);
    fd_cam = -1;
}

// Opens /dev/cam0 if not open, retrying after 10 ms doubling to 1 s for at most reconnect_max_ns;
// open() has no deadline, as superd bounds how long camd is gone. Returns EOK or the error.
static int cam_open(void)
{
    if (fd_cam != -1)
        return EOK;
    int64_t give_up = now_ns() + set.reconnect_max_ns;
    int64_t backoff = 10 * INT64_C(1000000);
    for (;;) {
        fd_cam = open(CS_PATH_CAM, O_RDWR);
        if (fd_cam != -1)
            return EOK;
        int e = errno;
        int64_t next = now_ns() + backoff;
        if (next > give_up)
            return e;
        wait_until(next);
        backoff = backoff * 2 > 1000000000 ? 1000000000 : backoff * 2;
    }
}

// Fills *c by GET_CLOCK, reconnecting once if camd turns out to be gone. Returns EOK or the error.
static int cam_clock(struct cs_clock *c)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        int rc = cam_open();
        if (rc != EOK)
            return rc;
        memset(c, 0, sizeof *c);
        rc = cam_devctl(CS_DCMD_GET_CLOCK, c, sizeof *c, set.clock_deadline_ns);
        if (sweep_capture_rc_from_errno(rc) != SWEEP_CAP_GONE)
            return rc;
        // camd died since we last used it: a new camd has a new t0, so reopen and ask again
        cam_close();
    }
    return ESRCH;
}

// ---- one request

// What a method leaves for the reply and the sweep row.
struct outcome {
    // CS_AF_ code
    int     status;
    // For CS_AF_ERROR
    int     err;
    double  peak_z_um;
    int64_t final_move_t0_ns;
    int     has_final;
    struct cs_clock clk;
    int     has_clock;
    // For the sweep row
    double  z_start_um, z_end_um;
};

// The request in progress: its frames are frame_rows[first .. frame_n-1].
static long first;
static int64_t cur_sweep_id;

static struct frame_row *new_row(void)
{
    struct frame_row *r = &frame_rows[frame_n];
    memset(r, 0, sizeof *r);
    r->sweep_id = (int32_t)cur_sweep_id;
    r->seq = (int32_t)(frame_n - first + 1);
    frame_n++;
    return r;
}

// One CAPTURE_LATEST, recorded and judged by lib/sweep; returns its row (SCORED: good, not yet
// scored) and the slot. *abandon ends the sweep, *fault then CAMERA_FAULT or ERROR (with *err).
static struct frame_row *capture(struct sweep_track *tr, int64_t deadline_ns, int *slot,
                                 int *abandon, int *fault, int *err)
{
    struct frame_row *r = new_row();
    union cs_capture_msg m;
    memset(&m, 0, sizeof m);
    m.i.client = CS_CLIENT_FOCUSD;
    r->t_send_ns = now_ns();
    int rc = cam_devctl(CS_DCMD_CAPTURE_LATEST, &m, sizeof m, deadline_ns);
    r->t_reply_ns = now_ns();
    enum sweep_capture_rc cls = sweep_capture_rc_from_errno(rc);
    if (cls == SWEEP_CAP_REPLY) {
        r->has_frame = 1;
        r->frame_no = m.o.frame_no;
        r->t_frame_ns = m.o.t_frame_ns;
        r->age_ns = m.o.age_ns;
        r->camd_missed = m.o.missed;
        *slot = m.o.slot;
        if (m.o.slot < 0 || (uint32_t)m.o.slot >= store->frame_count) {
            // camd named a slot the store does not have
            cls = SWEEP_CAP_ERROR;
            rc = EIO;
        }
    }
    int st = sweep_track_capture(tr, cls, r->frame_no, r->age_ns, abandon);
    if (st < 0) {
        // Another error (such as ENODATA, tile not in the store) is not the camera dying: the
        // request ends with ERROR and its rows are dropped.
        *fault = CS_AF_ERROR;
        *err = rc;
        r->status = SWEEP_ERROR;
        return r;
    }
    r->status = (int8_t)st;
    if (st == SWEEP_GONE)
        // Reconnect on the next request, as camd is gone
        cam_close();
    if (*abandon)
        *fault = CS_AF_CAMERA_FAULT;
    return r;
}

// Scores a good frame with the loop's metric, or rejects it as dark; sets r->status.
static void score_frame(struct frame_row *r, int slot)
{
    const uint8_t *px = store_pixels(store, slot);
    struct focus_guard_info g;
    int w = (int)store->width, h = (int)store->height;
    if (focus_guard(&set.fp, px, w, h, &g) != FOCUS_OK || !g.accepted) {
        r->status = SWEEP_DARK;
        return;
    }
    double s;
    if (focus_score(set.fp.metric, px, w, h, &s) != FOCUS_OK) {
        // Cannot happen for a checked store's frame
        r->status = SWEEP_DARK;
        return;
    }
    r->score = s;
    r->status = SWEEP_SCORED;
}

// Fits the peak over this request's scored and dark frames into *peak and marks in_fit; returns a
// CS_AF_ status.
static int fit_peak(double *peak)
{
    static double z[MAX_CAPTURES], score[MAX_CAPTURES];
    static uint8_t acc[MAX_CAPTURES], in_fit[MAX_CAPTURES];
    static long idx[MAX_CAPTURES];
    int n = 0;
    for (long i = first; i < frame_n && n < MAX_CAPTURES; i++) {
        struct frame_row *r = &frame_rows[i];
        if (r->status != SWEEP_SCORED && r->status != SWEEP_DARK)
            continue;
        z[n] = r->z_est_um;
        score[n] = r->status == SWEEP_SCORED ? r->score : 0.0;
        acc[n] = r->status == SWEEP_SCORED;
        idx[n] = i;
        n++;
    }
    struct focus_result res;
    if (focus_fit(&set.fp, z, score, acc, n, in_fit, &res) != FOCUS_OK)
        // Cannot happen: n is in range and z, score are finite
        return CS_AF_LOW_SIGNAL;
    for (int j = 0; j < n; j++)
        frame_rows[idx[j]].in_fit = (int8_t)in_fit[j];
    switch (res.status) {
    case FOCUS_STATUS_OK:
        *peak = res.peak_z;
        return CS_AF_OK;
    case FOCUS_STATUS_EDGE:
        return CS_AF_EDGE;
    default:
        return CS_AF_LOW_SIGNAL;
    }
}

// Runs a ClearSweep, Flow B or Flow B ramps-dropped sweep over centre +- range/2 (µm) into *o.
static void run_sweep(int method, double centre, double range, struct outcome *o)
{
    double z0 = centre - range / 2, z1 = centre + range / 2;
    o->z_start_um = z0;
    o->z_end_um = z1;

    int rc = cam_clock(&o->clk);
    if (rc != EOK) {
        o->status = (rc == ETIMEDOUT || sweep_capture_rc_from_errno(rc) == SWEEP_CAP_GONE ||
                     rc == ENOENT) ? CS_AF_CAMERA_FAULT : CS_AF_ERROR;
        o->err = rc;
        return;
    }
    o->has_clock = 1;
    int64_t T = o->clk.period_ns;
    // The capture count must fit the fit's arrays: range / speed in frames, plus one at each end.
    double n_est = range / set.sweep_speed_um_s * 1e9 / (double)T + 2;
    int64_t deadline = llround(set.deadline_periods * (double)T);
    struct sweep_track tr;
    if (!(T > 0) || n_est > MAX_CAPTURES ||
        sweep_track_init(&tr, deadline, LATE_RUN_MAX) != SWEEP_OK) {
        o->status = CS_AF_ERROR;
        o->err = EINVAL;
        return;
    }

    if ((rc = takeup(z0)) != EOK) {
        o->status = CS_AF_ERROR;
        o->err = rc;
        return;
    }
    struct cs_pos before, after;
    if (method != CS_METHOD_CLEARSWEEP && (rc = stage_get_pos(&before)) != EOK) {
        o->status = CS_AF_ERROR;
        o->err = rc;
        return;
    }
    struct cs_plan plan;
    if ((rc = stage_sweep(z0, z1, set.sweep_speed_um_s, &plan)) != EOK) {
        o->status = CS_AF_ERROR;
        o->err = rc;
        return;
    }

    // Every frame exposed from the plan's start to its end; the timer fires just after each
    // exposure.
    int64_t k_first = sweep_first_frame_from(o->clk.t0_ns, T, plan.t0_ns);
    int64_t k_last = sweep_last_frame_to(o->clk.t0_ns, T, plan.t_end_ns);
    int fault = 0, err = 0;
    if (set_timer(frame_timer, frameclock_t_k(o->clk.t0_ns, T, k_first) + set.pulse_margin_ns,
                  T) == -1) {
        o->status = CS_AF_ERROR;
        o->err = errno;
        return;
    }
    while (frame_n - first < MAX_CAPTURES) {
        wait_pulse(PULSE_FRAME);
        // Fell behind: one capture for all of them
        drain_pulses(PULSE_FRAME);
        if (frameclock_frame_at(o->clk.t0_ns, T, now_ns()) > k_last)
            // The newest frame is past the sweep's end
            break;
        int slot = -1, abandon = 0;
        struct frame_row *r = capture(&tr, deadline, &slot, &abandon, &fault, &err);
        if (r->has_frame) {
            double zp;
            if (method == CS_METHOD_CLEARSWEEP && sweep_z_plan(&plan, r->t_frame_ns, &zp) ==
                SWEEP_OK) {
                r->z_est_um = zp;
                sweep_z_plan(&plan, r->t_reply_ns, &r->z_naive_um);
            }
            if (r->status == SWEEP_SCORED) {
                if (method == CS_METHOD_FLOWB_RAMPS && sweep_in_ramp(&plan, r->t_frame_ns) == 1)
                    r->status = SWEEP_RAMP;
                else
                    score_frame(r, slot);
            }
            // Flow B's z is known only after the sweep, so its records go out below.
            if (method == CS_METHOD_CLEARSWEEP)
                stats_frame(r, method);
        }
        if (abandon || (r->has_frame && r->frame_no >= k_last))
            break;
    }
    stop_timer(frame_timer);
    // None left over for the next request
    drain_pulses(PULSE_FRAME);
    if (fault) {
        o->status = fault;
        o->err = err;
        return;
    }

    if (method != CS_METHOD_CLEARSWEEP) {
        // Flow B's second reading comes after the sweep has ended.
        wait_until(plan.t_end_ns);
        if ((rc = stage_get_pos(&after)) != EOK) {
            o->status = CS_AF_ERROR;
            o->err = rc;
            return;
        }
        for (long i = first; i < frame_n; i++) {
            struct frame_row *r = &frame_rows[i];
            if (!r->has_frame)
                continue;
            r->z_est_um = sweep_z_twopoint(before.t_ns, before.z_reported_um, after.t_ns,
                                           after.z_reported_um, r->t_frame_ns);
            r->z_naive_um = sweep_z_twopoint(before.t_ns, before.z_reported_um, after.t_ns,
                                             after.z_reported_um, r->t_reply_ns);
            stats_frame(r, method);
        }
    }
    o->status = fit_peak(&o->peak_z_um);
}

// Runs a stop-and-go sweep into *o; the stops depend only on the centre and stopgo_step_um, but the
// sweep row records the requested range as z_start_um / z_end_um.
static void run_stopgo(double centre, double range, struct outcome *o)
{
    double zs[STOPGO_IMAGES];
    if (sweep_stopgo_z(centre, set.stopgo_step_um, STOPGO_IMAGES, zs) != SWEEP_OK) {
        o->status = CS_AF_ERROR;
        o->err = EINVAL;
        return;
    }
    o->z_start_um = centre - range / 2;
    o->z_end_um = centre + range / 2;

    int rc = cam_clock(&o->clk);
    if (rc != EOK) {
        o->status = (rc == ETIMEDOUT || sweep_capture_rc_from_errno(rc) == SWEEP_CAP_GONE ||
                     rc == ENOENT) ? CS_AF_CAMERA_FAULT : CS_AF_ERROR;
        o->err = rc;
        return;
    }
    o->has_clock = 1;
    int64_t T = o->clk.period_ns;
    int64_t deadline = llround(set.deadline_periods * (double)T);
    struct sweep_track tr;
    if (!(T > 0) || sweep_track_init(&tr, deadline, LATE_RUN_MAX) != SWEEP_OK) {
        o->status = CS_AF_ERROR;
        o->err = EINVAL;
        return;
    }

    if ((rc = takeup(zs[0])) != EOK) {
        o->status = CS_AF_ERROR;
        o->err = rc;
        return;
    }
    for (int i = 0; i < STOPGO_IMAGES; i++) {
        struct cs_plan p;
        if (i > 0 && (rc = stage_move(zs[i], &p)) != EOK) {
            o->status = CS_AF_ERROR;
            o->err = rc;
            return;
        }
        // Arrival (the commanded end) plus the settle time; then the first frame exposed after
        // that.
        int64_t ready = stage_free_at + set.settle_ns;
        wait_until(ready);
        struct cs_pos pos;
        if ((rc = stage_get_pos(&pos)) != EOK) {
            o->status = CS_AF_ERROR;
            o->err = rc;
            return;
        }
        int64_t k = sweep_first_frame_from(o->clk.t0_ns, T, ready);
        for (;;) {
            if (frame_n - first >= MAX_CAPTURES) {
                o->status = CS_AF_ERROR;
                o->err = ENOSPC;
                return;
            }
            wait_until(frameclock_t_k(o->clk.t0_ns, T, k) + set.pulse_margin_ns);
            int slot = -1, abandon = 0, fault = 0, err = 0;
            struct frame_row *r = capture(&tr, deadline, &slot, &abandon, &fault, &err);
            if (r->has_frame)
                r->z_est_um = r->z_naive_um = pos.z_reported_um;
            if (r->status == SWEEP_SCORED)
                score_frame(r, slot);
            if (r->has_frame)
                stats_frame(r, CS_METHOD_STOPGO);
            if (abandon) {
                o->status = fault;
                o->err = err;
                return;
            }
            if (r->status == SWEEP_SCORED || r->status == SWEEP_DARK)
                break;
            // Late, timed out or a repeat: try the next frame (3 in a row end the sweep).
            int64_t k_now = frameclock_frame_at(o->clk.t0_ns, T, now_ns());
            k = (k_now >= k ? k_now : k) + 1;
        }
    }
    o->status = fit_peak(&o->peak_z_um);
}

// Returns EOK if the request is well formed, else EINVAL.
static int check_request(const struct cs_af_request *q)
{
    if (q->zero16 != 0 || !sweep_method_name(q->method))
        return EINVAL;
    if (!isfinite(q->z_centre_um) || fabs(q->z_centre_um) > 100000.0 ||
        !isfinite(q->z_range_um) || q->z_range_um < 0 || q->z_range_um > 100000.0)
        return EINVAL;
    if (q->method != CS_METHOD_STOPGO && !(q->z_range_um > 0))
        return EINVAL;
    return EOK;
}

static void print_outcome(const struct sweep_row *s, const struct cs_af_reply *r)
{
    char peak[32] = "-";
    if (r->status == CS_AF_OK)
        snprintf(peak, sizeof peak, "%.3f", r->peak_z_um);
    printf("focusd: sweep %lld %s centre %.3f: %s, peak %s um, %d captured, %d used, %d late, "
           "%d timeouts, %.1f ms\n", (long long)s->sweep_id, sweep_method_name(s->method),
           (s->z_start_um + s->z_end_um) / 2, sweep_af_status_name(r->status), peak,
           r->frames_captured, r->frames_used, r->frames_late, r->frames_timeout,
           (double)r->t_taken_ns / 1e6);
}

static void write_csvs(void);
static const char *outdir;

// Takes one AUTOFOCUS received at t_request (ns); replies, then writes the CSVs, never mid-sweep.
static void run_request(rcvid_t rcvid, const struct cs_af_request *q, int64_t t_request)
{
    struct cs_af_reply rep;
    memset(&rep, 0, sizeof rep);
    rep.peak_z_um = NAN;

    int bad = check_request(q);
    if (bad == EOK && (sweep_n >= SWEEP_ROWS || frame_n + MAX_CAPTURES > FRAME_ROWS))
        // The rows might not fit: refuse rather than drop rows
        bad = ENOSPC;
    if (bad != EOK) {
        rep.status = CS_AF_ERROR;
        rep.err = bad;
        rep.t_taken_ns = now_ns() - t_request;
        MsgReply(rcvid, EOK, &rep, sizeof rep);
        printf("focusd: request refused: %s\n", strerror(bad));
        fflush(stdout);
        return;
    }

    int64_t pings0 = pings_now();
    cur_sweep_id = ++sweep_counter;
    first = frame_n;
    struct outcome o;
    memset(&o, 0, sizeof o);
    o.peak_z_um = NAN;

    // Do not start while a sweep abandoned earlier is still moving the stage.
    wait_until(stage_free_at);
    if (q->method == CS_METHOD_STOPGO)
        run_stopgo(q->z_centre_um, q->z_range_um, &o);
    else
        run_sweep(q->method, q->z_centre_um, q->z_range_um, &o);

    // Final approach from below, only for OK, so backlash is taken up the same way every time.
    if (o.status == CS_AF_OK) {
        struct cs_plan p;
        int rc = stage_move(o.peak_z_um - set.takeup_um, &p);
        if (rc == EOK)
            rc = stage_move(o.peak_z_um, &p);
        if (rc == EOK) {
            o.final_move_t0_ns = p.t0_ns;
            o.has_final = 1;
            // At focus before the reply
            wait_until(stage_free_at);
        } else {
            o.status = CS_AF_ERROR;
            o.err = rc;
        }
    }

    rep.status = o.status;
    rep.err = o.status == CS_AF_ERROR ? o.err : 0;
    if (o.status == CS_AF_OK)
        rep.peak_z_um = o.peak_z_um;
    for (long i = first; i < frame_n; i++) {
        int st = frame_rows[i].status;
        rep.frames_captured++;
        rep.frames_used += st == SWEEP_SCORED;
        rep.frames_late += st == SWEEP_LATE;
        rep.frames_timeout += st == SWEEP_TIMEOUT;
    }
    rep.frames_missed = rep.frames_late + rep.frames_timeout;
    if (o.status == CS_AF_ERROR) {
        // Not a measurement: no rows
        frame_n = first;
        cur_sweep_id = 0;
        sweep_counter--;
    }
    rep.sweep_id = cur_sweep_id;
    int64_t t_reply = now_ns();
    rep.t_taken_ns = t_reply - t_request;
    MsgReply(rcvid, EOK, &rep, sizeof rep);
    stats_sweep_end(&rep, q->method);

    // After the reply: the sweep row, the console line, the CSVs.
    if (o.status == CS_AF_ERROR) {
        printf("focusd: %s request at centre %.3f ended with ERROR: %s\n",
               sweep_method_name(q->method), q->z_centre_um, strerror(o.err));
        fflush(stdout);
        return;
    }
    struct sweep_row *s = &sweep_rows[sweep_n++];
    memset(s, 0, sizeof *s);
    s->sweep_id = cur_sweep_id;
    s->method = q->method;
    s->t_request_ns = t_request;
    s->t_reply_ns = t_reply;
    s->z_start_um = o.z_start_um;
    s->z_end_um = o.z_end_um;
    s->clock_t0_ns = o.clk.t0_ns;
    s->has_clock = (int8_t)o.has_clock;
    s->frames_captured = rep.frames_captured;
    s->frames_used = rep.frames_used;
    s->frames_late = rep.frames_late;
    s->frames_timeout = rep.frames_timeout;
    s->peak_z_um = rep.peak_z_um;
    s->status = o.status;
    s->final_move_t0_ns = o.final_move_t0_ns;
    s->has_final = (int8_t)o.has_final;
    s->pings = pings_now() - pings0;
    print_outcome(s, &rep);
    fflush(stdout);
    write_csvs();
}

// ---- the CSVs

static void write_frame_rows(FILE *f)
{
    for (long i = 0; i < frame_n; i++) {
        const struct frame_row *r = &frame_rows[i];
        fprintf(f, "%d,%d,", r->sweep_id, r->seq);
        if (r->has_frame)
            fprintf(f, "%lld,", (long long)r->frame_no);
        else
            fputc(',', f);
        fprintf(f, "%lld,%lld,", (long long)r->t_send_ns, (long long)r->t_reply_ns);
        if (r->has_frame)
            fprintf(f, "%lld,%lld,%lld,", (long long)r->t_frame_ns, (long long)r->age_ns,
                    (long long)r->camd_missed);
        else
            fputs(",,,", f);
        fprintf(f, "%s,", sweep_frame_status_name(r->status));
        if (r->has_frame)
            fprintf(f, "%.6f,%.6f,", r->z_est_um, r->z_naive_um);
        else
            fputs(",,", f);
        if (r->status == SWEEP_SCORED)
            fprintf(f, "%.17g,", r->score);
        else
            fputc(',', f);
        fprintf(f, "%d\n", r->in_fit);
    }
}

static void write_sweep_rows(FILE *f)
{
    for (long i = 0; i < sweep_n; i++) {
        const struct sweep_row *s = &sweep_rows[i];
        fprintf(f, "%lld,%s,%lld,%lld,%.6f,%.6f,", (long long)s->sweep_id,
                sweep_method_name(s->method), (long long)s->t_request_ns,
                (long long)s->t_reply_ns, s->z_start_um, s->z_end_um);
        if (s->has_clock)
            fprintf(f, "%lld,", (long long)s->clock_t0_ns);
        else
            fputc(',', f);
        fprintf(f, "%d,%d,%d,%d,", s->frames_captured, s->frames_used, s->frames_late,
                s->frames_timeout);
        if (s->status == CS_AF_OK)
            fprintf(f, "%.6f,", s->peak_z_um);
        else
            fputc(',', f);
        fprintf(f, "%s,", sweep_af_status_name(s->status));
        if (s->has_final)
            fprintf(f, "%lld,", (long long)s->final_move_t0_ns);
        else
            fputc(',', f);
        fprintf(f, "%lld\n", (long long)s->pings);
    }
}

// Takes a file name, its format and a row writer; writes dir/file.tmp, then renames it over
// dir/file so a reader never sees half a file. Returns -1 after printing the error.
static int write_csv(const char *file, const char *format, void (*rows)(FILE *))
{
    char path[1024], tmp[1040];
    if (snprintf(path, sizeof path, "%s/%s", outdir, file) >= (int)sizeof path)
        return fail_msg("log folder name too long: %s", outdir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return fail_msg("cannot create %s: %s", tmp, strerror(errno));
    char err[STAMP_ERR_LEN] = "a write to the file failed";
    int ok = stamp_write(f, format, "focusd", &cfg, &run_info, err, sizeof err) == STAMP_OK;
    if (ok) {
        rows(f);
        ok = stamp_close(f, format, pings_now(), err, sizeof err) == STAMP_OK;
    }
    ok = (fclose(f) == 0) && ok;
    if (ok && rename(tmp, path) != 0) {
        snprintf(err, sizeof err, "rename: %s", strerror(errno));
        ok = 0;
    }
    if (!ok) {
        remove(tmp);
        return fail_msg("writing %s failed: %s", path, err);
    }
    return 0;
}

static void write_csvs(void)
{
    if (!outdir)
        return;
    if (write_csv("focusd-sweep.csv", STAMP_FOCUSD_SWEEP, write_sweep_rows) != 0 ||
        write_csv("focusd-frame.csv", STAMP_FOCUSD_FRAME, write_frame_rows) != 0)
        write_failed = 1;
}

// ---- start-up

// Waits for SIGTERM or SIGINT as plain events and turns the first into a pulse, so nothing runs in
// a signal handler.
static void *stop_thread(void *arg)
{
    sigset_t *sigs = arg;
    int sig;
    if (sigwait(sigs, &sig) == 0)
        MsgSendPulse(self_coid, FOCUSD_PRIO, PULSE_STOP, sig);
    return NULL;
}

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

// The stats ring's shared-memory name (-R)
static const char *stats_name = CS_STATS_NAME;

// Makes a fresh stats ring under stats_name (mode 0644: httpd reads it), replacing an earlier
// focusd's. Returns NULL, after saying once why, if it cannot; focusd then runs without one.
static struct cs_stats_header *make_stats_ring(void)
{
    size_t len = stats_ring_bytes(CS_STATS_SLOTS);
    // Only one focusd runs (name_attach() refuses a second), so an existing ring is a stale one.
    shm_unlink(stats_name);
    int fd = shm_open(stats_name, O_RDWR | O_CREAT | O_EXCL, 0644);
    const char *step = "shm_open";
    void *p = MAP_FAILED;
    if (fd != -1) {
        step = "fchmod";
        if (fchmod(fd, 0644) == 0) {
            step = "ftruncate";
            if (ftruncate(fd, (off_t)len) == 0) {
                step = "mmap";
                p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            }
        }
    }
    int e = errno;
    if (fd != -1)
        close(fd);
    if (p == MAP_FAILED || stats_ring_init(p, len, CS_STATS_SLOTS) != STATS_OK) {
        printf("focusd: stats ring %s: %s: %s; carrying on without it\n", stats_name, step,
               p == MAP_FAILED ? strerror(e) : "init refused");
        if (p != MAP_FAILED)
            munmap(p, len);
        if (fd != -1)
            shm_unlink(stats_name);
        return NULL;
    }
    return p;
}

static int cmp_i32(const void *a, const void *b)
{
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

// Prints the ring writes' median (nearest rank) and maximum time; sorts stats_write_ns.
static void print_stats_times(void)
{
    if (!stats_ring) {
        printf("focusd: stats ring: none, so no records written\n");
        return;
    }
    if (stats_writes == 0) {
        printf("focusd: stats ring: 0 records written\n");
        return;
    }
    qsort(stats_write_ns, (size_t)stats_writes, sizeof stats_write_ns[0], cmp_i32);
    printf("focusd: stats ring: %ld records written; write time median %.3f us, max %.3f us "
           "(CLOCK_MONOTONIC)\n", stats_writes,
           stats_write_ns[(stats_writes + 1) / 2 - 1] / 1e3,
           stats_write_ns[stats_writes - 1] / 1e3);
}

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
    store_len = (size_t)st.st_size;
    void *p = mmap(NULL, store_len, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return fail_msg("frame store %s: mmap: %s", name, strerror(errno));
    char err[STORE_ERR_LEN];
    if (store_check(p, store_len, err, sizeof err) != STORE_OK) {
        munmap(p, store_len);
        return fail_msg("frame store %s: refused: %s", name, err);
    }
    store = p;
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: focusd -c <config file> [-s <store name>] [-R <stats ring name>] "
            "[-o <log folder> -r <run-info.txt> -p <ping counter shm name>]\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *store_name = CS_STORE_NAME, *runinfo = NULL, *pingshm = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:s:o:r:p:R:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 's': store_name = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pingshm = optarg; break;
        case 'R': stats_name = optarg; break;
        default: return usage();
        }
    }
    if (!conf || optind != argc)
        return usage();
    if ((outdir || runinfo || pingshm) && !(outdir && runinfo && pingshm)) {
        fprintf(stderr, "focusd: -o, -r and -p go together\n");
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
        const char *names[] = { "focusd-frame.csv", "focusd-sweep.csv" };
        for (int i = 0; i < 2; i++) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", outdir, names[i]);
            if (access(path, F_OK) == 0)
                return fail_msg("%s exists already; focusd never overwrites an earlier run's "
                                "file", path), 1;
        }
    }
    fd_focus = open(CS_PATH_FOCUS, O_RDWR);
    if (fd_focus == -1)
        return fail_msg("%s: %s (is staged running?)", CS_PATH_FOCUS, strerror(errno)), 1;
    // /dev/cam0 may not be there yet; the first request then opens it with backoff.
    fd_cam = open(CS_PATH_CAM, O_RDWR);

    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    // ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET) pins this thread, which runs every sweep, to core 0
    // (bit 0); the stop thread only waits for a signal and is not pinned.
    if (set.pin_core0) {
        unsigned mask = 0x1;
        if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1)
            return fail_msg("ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, core 0): %s",
                            strerror(errno)), 1;
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = FOCUSD_PRIO;
    // SCHED_FIFO at 50: a real-time priority that only higher priorities can preempt.
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", FOCUSD_PRIO,
                        strerror(errno)), 1;

    // _NTO_CHF_FIXED_PRIORITY: a request from scand (30) or httpd (15) never lowers focusd to
    // its sender's priority; _NTO_CHF_DISCONNECT: a pulse says when a client has gone.
    chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT);
    if (chid == -1)
        return fail_msg("ChannelCreate: %s", strerror(errno)), 1;
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp)
        return fail_msg("dispatch_create_channel: %s", strerror(errno)), 1;
    // name_attach() on a dispatch built from our channel registers the name there, keeping the
    // fixed-priority flag; clients find it with name_open().
    name_attach_t *na = name_attach(dpp, CS_FOCUSD_NAME, 0);
    if (!na)
        return fail_msg("name_attach %s: %s (is another focusd running?)", CS_FOCUSD_NAME,
                        strerror(errno)), 1;
    if (na->chid != chid)
        return fail_msg("name_attach used channel %d, not ours (%d)", na->chid, chid), 1;
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1)
        return fail_msg("ConnectAttach: %s", strerror(errno)), 1;
    stats_ring = make_stats_ring();
    struct sigevent ev;
    // Timers that deliver pulses to our own channel, so every wait is a MsgReceive() that can
    // also answer a second AUTOFOCUS BUSY.
    SIGEV_PULSE_INIT(&ev, self_coid, FOCUSD_PRIO, PULSE_FRAME, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &frame_timer) == -1)
        return fail_msg("timer_create: %s", strerror(errno)), 1;
    SIGEV_PULSE_INIT(&ev, self_coid, FOCUSD_PRIO, PULSE_WAIT, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &wait_timer) == -1)
        return fail_msg("timer_create: %s", strerror(errno)), 1;
    pthread_t stopper;
    if (pthread_create(&stopper, NULL, stop_thread, &stop_sigs) != 0)
        return fail_msg("pthread_create failed"), 1;

    printf("focusd: ready: pid %d, priority %d (fixed), %s, name %s; metric %s; sweep %g um/s; "
           "take-up %g um; stop-and-go %d x %g um, settle %g ms; capture deadline %g periods; "
           "store %s: %u frames of %ux%u; %s; CSVs %s; stats ring %s\n", (int)getpid(),
           FOCUSD_PRIO, set.pin_core0 ? "pinned to core 0" : "not pinned", CS_FOCUSD_NAME,
           focus_metric_name(set.fp.metric), set.sweep_speed_um_s,
           set.takeup_um, STOPGO_IMAGES, set.stopgo_step_um, set.settle_ms,
           set.deadline_periods, store_name, store->frame_count, store->width, store->height,
           fd_cam == -1 ? "/dev/cam0 not open yet" : "/dev/cam0 open",
           outdir ? outdir : "not written (no -o)", stats_ring ? stats_name : "none");
    fflush(stdout);

    while (!stop_requested) {
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        int64_t t = now_ns();
        if (rcvid == -1)
            // EINTR
            continue;
        if (rcvid > 0 && m.type == CS_FOCUSD_MSG_AUTOFOCUS) {
            struct _msg_info info;
            // Only a whole request is taken: MsgInfo gives the size the client sent.
            if (MsgInfo(rcvid, &info) == -1 || info.srcmsglen < (ssize_t)sizeof m.af) {
                MsgError(rcvid, EINVAL);
                continue;
            }
            run_request(rcvid, &m.af, t);
        } else {
            handle_other(rcvid, &m);
        }
    }

    name_detach(na, 0);
    print_stats_times();
    if (stats_ring)
        shm_unlink(stats_name);
    printf("focusd: stopped; %lld sweeps, %ld frame rows%s\n", (long long)sweep_n, frame_n,
           write_failed ? "; WRITING A CSV FAILED" : "");
    return write_failed ? 1 : 0;
}
