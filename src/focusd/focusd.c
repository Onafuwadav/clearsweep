/*
 * src/focusd/focusd.c: the focus controller (task 12).
 *
 *     focusd -c <config file> [-s <store name>] [-o <log folder> -r <run-info.txt> -p <ping shm>]
 *
 * What it does (docs/plan.md, "The processes", "Flow A", "Flow B", "Flow C" and the focusd
 * sections under "Why each is built this way"):
 *   - Registers the name CS_FOCUSD_NAME and waits for AUTOFOCUS requests (include/clearsweep.h,
 *     "focusd"), from scand or httpd. It runs at priority 50, SCHED_FIFO, on a channel made
 *     with _NTO_CHF_FIXED_PRIORITY, so receiving a request from scand (30) or httpd (15) never
 *     lowers it to the sender's priority ("focusd uses a fixed-priority channel").
 *   - Runs one request at a time. Every wait inside a request (for the next frame, for a move
 *     to end, for a stop to settle) is a wait on its own channel, so a second AUTOFOCUS that
 *     arrives meanwhile is received at once and answered BUSY ("focusd takes one request at a
 *     time").
 *   - Before every sweep, in all four methods, takes up the stage's backlash: a move
 *     focusd.takeup_um below the start, then up to the start, with no frame scored (plan,
 *     "Backlash is taken up before every sweep").
 *   - The four methods, all scoring with the loop's metric (Brenner, docs/notes/decisions.md;
 *     the config key focusd.metric, default focus_params_default()'s), the dark-frame guard and
 *     the parabola fit of lib/focus, and all sweeping at one speed, focusd.sweep_speed_um_s:
 *       clearsweep   (Flow A) SWEEP; a timer pulse just after each frame time; CAPTURE_LATEST;
 *                    each frame's z is its camera timestamp put into SWEEP's commanded plan.
 *       flowb        (Flow B) the same frames, but z by straight-line interpolation between
 *                    two (time, reported z) readings (GET_POS), one just before the SWEEP and
 *                    one after it ends (docs/notes/flowb-method.md).
 *       flowb_ramps  Flow B with the frames whose timestamp lies in the plan's speed-up or
 *                    slow-down dropped (status "ramp").
 *       stopgo       (Flow C) 9 stops focusd.stopgo_step_um apart around the centre: MOVE, wait
 *                    for the arrival time plus focusd.settle_ms, capture the first frame
 *                    exposed after that, z = the stop's reported z.
 *     If the fit's status is OK, a final approach from below: a move focusd.takeup_um below the
 *     peak, then up to it, so backlash is taken up the same way every time (Flow A, step 8).
 *   - Learns the frame clock (GET_CLOCK) before each sweep. Every message to camd has a
 *     TimerTimeout() deadline (CLAUDE.md, hard rule 5): captures focusd.deadline_periods frame
 *     periods, GET_CLOCK focusd.clock_deadline_ms. A frame whose age is past the capture
 *     deadline is late: one missed frame, not scored. A frame number already seen is skipped.
 *     The sweep is abandoned, with CAMERA_FAULT, on a server-gone error (ESRCH or EBADF,
 *     results/bench/checks.txt) or after 3 late frames or timeouts in a row (lib/sweep).
 *   - Reconnects only when camd is gone: after a server-gone error it closes /dev/cam0; the next
 *     request opens it again with backoff (10 ms, doubling up to 1 s, for at most
 *     focusd.reconnect_max_ms) and sends GET_CLOCK again, because a new camd has a new t0. A
 *     server-gone error before the sweep has started (camd died between requests) is
 *     reconnected the same way within that request; one during the sweep gives CAMERA_FAULT.
 *   - Keeps per-frame and per-sweep rows in memory and, if -o is given, writes the whole of
 *     <log folder>/focusd-frame.csv and focusd-sweep.csv (docs/results-format.md) after each
 *     reply, never during a sweep ("focusd never touches the disk or the network mid-sweep").
 *     Each file is written to a temporary name and renamed over the old one, so a reader never
 *     sees half a file.
 *
 * Options:
 *   -c  the run's config file. focusd reads the keys in src/focusd/README.md and refuses any
 *       other focusd.* or run.* key.
 *   -s  the frame store's shared-memory name; default CS_STORE_NAME ("/clearsweep-frames").
 *   -o  the folder for the CSVs; needs -r and -p. focusd-frame.csv and focusd-sweep.csv must
 *       not exist there yet.
 *   -r  run-info.txt, for the stamp (read at start).
 *   -p  the name of superd's shared-memory ping counter: the same ASSUMPTION as staged's and
 *       camd's until task 13 fixes it (the first 8 bytes are the count, a uint64_t).
 *
 * Stops on SIGTERM or SIGINT, between requests. Exit code: 0 after a clean stop with every CSV
 * written; 1 on any start-up error or if a CSV could not be written.
 *
 * QNX calls (SDP docs: com.qnx.doc.neutrino.lib_ref/topic/<letter>/<name>.html):
 *   sched_setscheduler(0, SCHED_FIFO, 50)  make this thread real-time at priority 50.
 *   ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask)  t/threadctl.html: with focusd.pin_core0
 *       on (the default; task 14), run this thread on core 0 only, the core camd and inspectd
 *       are pinned to (plan, "focusd, camd and inspectd share one core").
 *   ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT)
 *       c/channelcreate.html: make the channel clients send to. _NTO_CHF_FIXED_PRIORITY: a
 *       message received here does NOT change this thread's priority to the sender's
 *       (results/bench/checks.txt, check_fixed_priority, shows 50 kept for senders at 30 and
 *       15). _NTO_CHF_DISCONNECT: a pulse tells us when a client process has dropped all its
 *       connections, so we can free our side of them.
 *   dispatch_create_channel(chid, 0), name_attach(dpp, CS_FOCUSD_NAME, 0)
 *       d/dispatch_create_channel.html, n/name_attach.html: register a name in the process
 *       manager's /dev/name/local/ so clients can find us with name_open(). name_attach()
 *       normally makes its own channel; handing it a dispatch structure built on our channel
 *       makes it use ours, with the fixed-priority flag.
 *   MsgReceive(chid, ...), MsgReply(), MsgError()
 *       m/msgreceive.html, m/msgreply.html, m/msgerror.html: wait for the next message or
 *       pulse; answer a client (MsgReply) or fail its send with an error (MsgError).
 *       name_open() itself sends an _IO_CONNECT message, which we answer EOK.
 *   ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0), ConnectDetach()
 *       c/connectattach.html: a connection to our own channel, which the timers and the stop
 *       thread send their pulses through; ConnectDetach frees a departed client's side.
 *   timer_create(CLOCK_MONOTONIC, SIGEV_PULSE), timer_settime(TIMER_ABSTIME)
 *       t/timer_create.html, t/timer_settime.html: two timers that send a pulse to our channel.
 *       The frame timer repeats every frame period, starting just after the sweep's first
 *       frame time; the wait timer fires once, at an exact CLOCK_MONOTONIC time. A pulse is a
 *       tiny message that does not block its sender; MsgReceive() returns 0 for it.
 *   TimerTimeout(CLOCK_MONOTONIC, flags, NULL, &ns, NULL)
 *       t/timertimeout.html: a deadline on the NEXT blocking kernel call only.
 *       _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY before each devctl() to camd: if camd has not
 *       answered within ns, devctl() returns ETIMEDOUT. _NTO_TIMEOUT_RECEIVE with ns = 0 before
 *       a MsgReceive() makes it return at once with ETIMEDOUT when nothing is queued: that is
 *       how extra frame pulses are drained (checked in the guest before this was written).
 *       Its return value is always checked (decisions.md): on -1 the message is not sent.
 *   devctl(fd, cmd, &buf, size, NULL)
 *       d/devctl.html: one command to a resource manager (staged's /dev/focus, camd's
 *       /dev/cam0); returns EOK or an error number.
 *   shm_open(O_RDONLY), mmap(PROT_READ)  map the frame store and the ping counter read-only.
 *   pthread_sigmask(), sigwait(), MsgSendPulse()
 *       the stop thread waits for SIGTERM/SIGINT as plain events and turns the first into a
 *       pulse on our channel, so nothing runs inside a signal handler.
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
#include "../../lib/store/store.h"
#include "../../lib/sweep/sweep.h"

#define FOCUSD_PRIO    50       /* plan: focusd's fixed priority */
#define LATE_RUN_MAX   3        /* plan: K = 3 late frames in a row end the sweep */
#define STOPGO_IMAGES  9        /* plan, Flow C; decisions.md */
#define MAX_CAPTURES   FOCUS_MAX_FRAMES   /* capture attempts per sweep; the fit takes this many */

#define PULSE_FRAME (_PULSE_CODE_MINAVAIL + 0)   /* the frame timer */
#define PULSE_WAIT  (_PULSE_CODE_MINAVAIL + 1)   /* the one-shot wait timer */
#define PULSE_STOP  (_PULSE_CODE_MINAVAIL + 2)   /* SIGTERM or SIGINT arrived */

/*
 * Rows kept in memory (docs/results-format.md, "Memory bound per config"). A blood-tile sweep
 * is about 15 captures and a zea sweep across the whole stack about 300; 4,000 requests and
 * 200,000 frame rows (about 20 MB) are far above any planned config (the 100-tile demo with
 * every tile retried once is 200 requests). A request that might not fit is refused with
 * ERROR ENOSPC before anything moves, so rows are never dropped.
 */
#define SWEEP_ROWS 4000
#define FRAME_ROWS 200000

/* ---- settings ---------------------------------------------------------------------------- */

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
    int pin_core0;              /* focusd.pin_core0: 1 = run on core 0 only (task 14) */
};

static struct config cfg;               /* about 90 KB: kept off the stack */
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

/* Read every focusd.* key (defaults and sources: src/focusd/README.md), then refuse any
 * focusd.* or run.* key that was not asked for. */
static int load_settings(const char *path, struct settings *s)
{
    focus_params_default(&s->fp);
    char metric[32];
    int rc = config_load(&cfg, path);
    /* One sweep speed for every sweep method (decisions.md). */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.sweep_speed_um_s", 10.0,
                                                &s->sweep_speed_um_s);
    /* More than staged's default backlash, 6.9 um (plan: "moves more than the backlash below
     * the start"). ASSUMPTION: 10 um. */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.takeup_um", 10.0, &s->takeup_um);
    /* Flow C: 0.5 um, the smart stack's stepping, and a 0.05 s settle (decisions.md). */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.stopgo_step_um", 0.5,
                                                &s->stopgo_step_um);
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.settle_ms", 50.0, &s->settle_ms);
    /* Capture deadline: about two frame periods (plan, "A slow frame is a missed frame"). */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.deadline_periods", 2.0,
                                                &s->deadline_periods);
    /* GET_CLOCK's deadline, before T is known: two periods at 30 fps. ASSUMPTION. */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.clock_deadline_ms", 66.7,
                                                &s->clock_deadline_ms);
    /* "a timer pulse just after each frame time" (plan). ASSUMPTION: 1 ms after. */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.pulse_margin_ms", 1.0,
                                                &s->pulse_margin_ms);
    /* How long a request keeps trying to reopen /dev/cam0. ASSUMPTION: 10 s. */
    if (rc == CONFIG_OK) rc = config_get_double(&cfg, "focusd.reconnect_max_ms", 10000.0,
                                                &s->reconnect_max_ms);
    /* The loop's metric (decisions.md: Brenner), default lib/focus's. */
    if (rc == CONFIG_OK) rc = config_get_str(&cfg, "focusd.metric",
                                             focus_metric_name(s->fp.metric), metric,
                                             sizeof metric);
    /* Plan, "focusd, camd and inspectd share one core": on pins focusd to core 0 (task 14).
     * Default on, as in every measurement ("Guest setup for every run"). */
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
        return fail_msg("config: %s: a focusd.* value is out of range (see focusd in README_info.md)",
                        cfg.name);
    s->settle_ns = llround(s->settle_ms * 1e6);
    s->clock_deadline_ns = llround(s->clock_deadline_ms * 1e6);
    s->pulse_margin_ns = llround(s->pulse_margin_ms * 1e6);
    s->reconnect_max_ns = llround(s->reconnect_max_ms * 1e6);
    return 0;
}

/* ---- rows kept in memory ------------------------------------------------------------------ */

struct frame_row {
    int64_t frame_no, t_send_ns, t_reply_ns, t_frame_ns, age_ns, camd_missed;
    double  z_est_um, z_naive_um, score;
    int32_t sweep_id, seq;
    int8_t  status;       /* enum sweep_frame_status */
    int8_t  has_frame;    /* 1 if a frame came back (frame_no ... z_naive_um are filled) */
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

/* ---- the process's state ------------------------------------------------------------------ */

static int chid, self_coid;
static timer_t frame_timer, wait_timer;
static int fd_focus = -1, fd_cam = -1;
static const struct cs_store_header *store;
static size_t store_len;
static const volatile uint64_t *ping_counter;
static volatile int stop_requested;
static int64_t stage_free_at;          /* the last z move's commanded end: no move before it */
static int64_t sweep_counter;
static int write_failed;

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

/* ---- the channel: requests, pulses, BUSY --------------------------------------------------- */

/* What can arrive on our channel. A message larger than this (name_open()'s _IO_CONNECT) is
 * received cut short, which is fine: only its first 16 bits, the type, are read. */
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

/*
 * Everything that is not the pulse a caller waits for. rcvid 0 is a pulse; otherwise a
 * message. An AUTOFOCUS here arrived while another request runs, so it is answered BUSY at
 * once (plan: "focusd takes one request at a time").
 */
static void handle_other(rcvid_t rcvid, const union rx *m)
{
    if (rcvid == 0) {
        switch (m->pulse.code) {
        case PULSE_STOP:
            stop_requested = 1;     /* honoured between requests */
            break;
        case _PULSE_CODE_DISCONNECT:
            /* A client process has dropped all its connections: free our side of them. */
            ConnectDetach(m->pulse.scoid);
            break;
        default:
            break;                  /* a stale timer pulse: nothing to do */
        }
        return;
    }
    if (m->type == _IO_CONNECT)
        MsgReply(rcvid, EOK, NULL, 0);          /* name_open() connecting */
    else if (m->type == CS_FOCUSD_MSG_AUTOFOCUS)
        reply_busy(rcvid);
    else
        MsgError(rcvid, ENOSYS);                /* any other I/O or unknown message */
}

/* Wait on the channel until a pulse with this code arrives, answering everything else. */
static void wait_pulse(int code)
{
    for (;;) {
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        if (rcvid == -1)
            continue;               /* EINTR: try again */
        if (rcvid == 0 && m.pulse.code == code)
            return;
        handle_other(rcvid, &m);
    }
}

/* Take every pulse with this code that is already queued, without blocking, answering anything
 * else that is queued too. Returns how many there were. */
static int drain_pulses(int code)
{
    int n = 0;
    for (;;) {
        uint64_t zero = 0;
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &zero, NULL) == -1)
            return n;
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        if (rcvid == -1) {
            if (errno == ETIMEDOUT)
                return n;           /* nothing more queued */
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
    memset(&its, 0, sizeof its);    /* it_value 0: disarm */
    timer_settime(t, 0, &its, NULL);
}

/* Wait (on the channel) until CLOCK_MONOTONIC reaches t. */
static void wait_until(int64_t t)
{
    if (t <= now_ns())
        return;
    if (set_timer(wait_timer, t, 0) == -1) {
        /* Cannot happen with a valid timer; fall back to sleeping, which only delays BUSY. */
        struct timespec ts = { (time_t)(t / 1000000000), (long)(t % 1000000000) };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
        return;
    }
    wait_pulse(PULSE_WAIT);
}

/* ---- staged ------------------------------------------------------------------------------- */

/* MOVE to target at the stage's top speed. Waits first until the last move's planned end
 * (staged refuses a new move before it, EBUSY). Returns EOK or staged's error. */
static int stage_move(double target, struct cs_plan *plan)
{
    wait_until(stage_free_at);
    union cs_move_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_target_um = target;
    m.i.speed_um_s = 0;             /* 0 = staged.speed_um_s */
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

/* The backlash take-up before a sweep: below the start by takeup_um, then up to it, so the
 * last approach is upward and the true z follows the commanded z from the first step of the
 * sweep. No frame is captured during either move. Waits until the stage is at the start. */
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

/* ---- camd --------------------------------------------------------------------------------- */

/* One devctl() to camd with a deadline. Returns EOK or an error number (ETIMEDOUT if the
 * deadline passed; TimerTimeout()'s own errno if it could not be set, and then nothing is
 * sent). */
static int cam_devctl(int cmd, void *buf, size_t n, int64_t deadline_ns)
{
    if (fd_cam == -1)
        return EBADF;
    uint64_t ns = (uint64_t)deadline_ns;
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

/* Open /dev/cam0 if it is not open, with backoff: 10 ms, doubling up to 1 s, for at most
 * reconnect_max_ns in all. open() itself has no deadline (decisions.md: bounded by superd). */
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

/* GET_CLOCK, reconnecting once if camd turns out to be gone. Returns EOK or the error. */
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
        cam_close();                /* camd died since we last used it: reopen, ask again */
    }
    return ESRCH;
}

/* ---- one request -------------------------------------------------------------------------- */

/* What a method leaves for the reply and the sweep row. */
struct outcome {
    int     status;                 /* CS_AF_ */
    int     err;                    /* for CS_AF_ERROR */
    double  peak_z_um;
    int64_t final_move_t0_ns;
    int     has_final;
    struct cs_clock clk;
    int     has_clock;
    double  z_start_um, z_end_um;   /* for the sweep row */
};

/* The request in progress: its frames are frame_rows[first .. frame_n-1]. */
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

/*
 * One CAPTURE_LATEST, recorded as a row and judged by lib/sweep's rules. Returns the row (its
 * status SCORED means "a good frame, not yet scored"); *abandon = 1 ends the sweep, and then
 * *fault is CS_AF_CAMERA_FAULT or CS_AF_ERROR (with *err). *slot gets the frame's slot.
 */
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
            cls = SWEEP_CAP_ERROR;  /* camd named a slot the store does not have */
            rc = EIO;
        }
    }
    int st = sweep_track_capture(tr, cls, r->frame_no, r->age_ns, abandon);
    if (st < 0) {
        /* Another error (for example ENODATA: the tile is not in the store). Not the
         * camera dying: the request ends with ERROR and its rows are dropped. */
        *fault = CS_AF_ERROR;
        *err = rc;
        r->status = SWEEP_TIMEOUT;
        return r;
    }
    r->status = (int8_t)st;
    if (st == SWEEP_GONE)
        cam_close();                /* reconnect on the next request (plan) */
    if (*abandon)
        *fault = CS_AF_CAMERA_FAULT;
    return r;
}

/* Score a good frame, or reject it as dark. Sets r->status to SCORED or DARK. */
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
        r->status = SWEEP_DARK;     /* cannot happen for a checked store's frame */
        return;
    }
    r->score = s;
    r->status = SWEEP_SCORED;
}

/* Fit the peak over this request's scored and dark frames, and mark in_fit. */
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
        return CS_AF_LOW_SIGNAL;    /* cannot happen: n is in range and z, score are finite */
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

/* The three sweep methods (Flow A, Flow B, Flow B ramps dropped). */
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
    /* The sweep's capture count must fit the fit's arrays: frames in range / speed seconds,
     * plus one at each end. */
    double n_est = range / set.sweep_speed_um_s * 1e9 / (double)T + 2;
    if (!(T > 0) || n_est > MAX_CAPTURES) {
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

    /* Every frame exposed from the plan's start to its end; the timer fires just after each
     * one's exposure time. */
    int64_t k_first = sweep_first_frame_from(o->clk.t0_ns, T, plan.t0_ns);
    int64_t k_last = sweep_last_frame_to(o->clk.t0_ns, T, plan.t_end_ns);
    int64_t deadline = llround(set.deadline_periods * (double)T);
    struct sweep_track tr;
    sweep_track_init(&tr, deadline, LATE_RUN_MAX);
    int fault = 0, err = 0;
    if (set_timer(frame_timer, frameclock_t_k(o->clk.t0_ns, T, k_first) + set.pulse_margin_ns,
                  T) == -1) {
        o->status = CS_AF_ERROR;
        o->err = errno;
        return;
    }
    while (frame_n - first < MAX_CAPTURES) {
        wait_pulse(PULSE_FRAME);
        drain_pulses(PULSE_FRAME);  /* fell behind: one capture for all of them */
        if (frameclock_frame_at(o->clk.t0_ns, T, now_ns()) > k_last)
            break;                  /* the newest frame is past the sweep's end */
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
        }
        if (abandon || (r->has_frame && r->frame_no >= k_last))
            break;
    }
    stop_timer(frame_timer);
    drain_pulses(PULSE_FRAME);      /* none left over for the next request */
    if (fault) {
        o->status = fault;
        o->err = err;
        return;
    }

    if (method != CS_METHOD_CLEARSWEEP) {
        /* Flow B's second reading: after the sweep has ended. */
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
        }
    }
    o->status = fit_peak(&o->peak_z_um);
}

/* Flow C: stop-and-go. The stops depend only on the centre and focusd.stopgo_step_um; the
 * requested range is not used to place them, but the sweep row records it, as
 * docs/results-format.md defines z_start_um / z_end_um ("requested start/end of the range";
 * docs/notes/decisions.md, "z_start_um / z_end_um are always the requested range"). */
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
    sweep_track_init(&tr, deadline, LATE_RUN_MAX);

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
        /* Arrival (the commanded end) plus the settle time; then the first frame exposed
         * after that, captured just after its exposure time. */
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
            if (abandon) {
                o->status = fault;
                o->err = err;
                return;
            }
            if (r->status == SWEEP_SCORED || r->status == SWEEP_DARK)
                break;
            /* Late, timed out or a repeat: try the next frame (3 in a row end the sweep). */
            int64_t k_now = frameclock_frame_at(o->clk.t0_ns, T, now_ns());
            k = (k_now >= k ? k_now : k) + 1;
        }
    }
    o->status = fit_peak(&o->peak_z_um);
}

/* Is the request well formed? EOK or EINVAL. */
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

/* One AUTOFOCUS request, received at t_request. Replies, then writes the CSVs. */
static void run_request(rcvid_t rcvid, const struct cs_af_request *q, int64_t t_request)
{
    struct cs_af_reply rep;
    memset(&rep, 0, sizeof rep);
    rep.peak_z_um = NAN;

    int bad = check_request(q);
    if (bad == EOK && (sweep_n >= SWEEP_ROWS || frame_n + MAX_CAPTURES > FRAME_ROWS))
        bad = ENOSPC;               /* the rows might not fit: refuse rather than drop rows */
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

    /* Do not start while a sweep abandoned earlier is still moving the stage. */
    wait_until(stage_free_at);
    if (q->method == CS_METHOD_STOPGO)
        run_stopgo(q->z_centre_um, q->z_range_um, &o);
    else
        run_sweep(q->method, q->z_centre_um, q->z_range_um, &o);

    /* Final approach from below, only for OK (plan, Flow A step 8). */
    if (o.status == CS_AF_OK) {
        struct cs_plan p;
        int rc = stage_move(o.peak_z_um - set.takeup_um, &p);
        if (rc == EOK)
            rc = stage_move(o.peak_z_um, &p);
        if (rc == EOK) {
            o.final_move_t0_ns = p.t0_ns;
            o.has_final = 1;
            wait_until(stage_free_at);   /* at focus before the reply */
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
        frame_n = first;            /* not a measurement: no rows (README) */
        cur_sweep_id = 0;
        sweep_counter--;
    }
    rep.sweep_id = cur_sweep_id;
    int64_t t_reply = now_ns();
    rep.t_taken_ns = t_reply - t_request;
    MsgReply(rcvid, EOK, &rep, sizeof rep);

    /* After the reply: the sweep row, the console line, the CSVs. */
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

/* ---- the CSVs ----------------------------------------------------------------------------- */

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

/* Write dir/file whole: to dir/file.tmp first, then rename it over dir/file. */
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

/* ---- start-up ----------------------------------------------------------------------------- */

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
    fprintf(stderr, "usage: focusd -c <config file> [-s <store name>] "
            "[-o <log folder> -r <run-info.txt> -p <ping counter shm name>]\n");
    return 1;
}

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
    /* /dev/cam0 may not be there yet; then the first request opens it (with backoff). */
    fd_cam = open(CS_PATH_CAM, O_RDWR);

    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    /* Pin this thread, which runs every sweep, to core 0 (task 14): ThreadCtl(
     * _NTO_TCTL_RUNMASK_GET_AND_SET, &mask) sets the cores the calling thread may run on
     * (bit 0 = core 0) and hands back the previous set (t/threadctl.html; results/bench/
     * checks.txt, check_runmask). The stop thread, started later, is not pinned; it only
     * waits for a signal. */
    if (set.pin_core0) {
        unsigned mask = 0x1;
        if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1)
            return fail_msg("ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, core 0): %s",
                            strerror(errno)), 1;
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = FOCUSD_PRIO;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", FOCUSD_PRIO,
                        strerror(errno)), 1;

    chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT);
    if (chid == -1)
        return fail_msg("ChannelCreate: %s", strerror(errno)), 1;
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp)
        return fail_msg("dispatch_create_channel: %s", strerror(errno)), 1;
    name_attach_t *na = name_attach(dpp, CS_FOCUSD_NAME, 0);
    if (!na)
        return fail_msg("name_attach %s: %s (is another focusd running?)", CS_FOCUSD_NAME,
                        strerror(errno)), 1;
    if (na->chid != chid)
        return fail_msg("name_attach used channel %d, not ours (%d)", na->chid, chid), 1;
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1)
        return fail_msg("ConnectAttach: %s", strerror(errno)), 1;
    struct sigevent ev;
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
           "store %s: %u frames of %ux%u; %s; CSVs %s\n", (int)getpid(), FOCUSD_PRIO,
           set.pin_core0 ? "pinned to core 0" : "not pinned", CS_FOCUSD_NAME, focus_metric_name(set.fp.metric), set.sweep_speed_um_s,
           set.takeup_um, STOPGO_IMAGES, set.stopgo_step_um, set.settle_ms,
           set.deadline_periods, store_name, store->frame_count, store->width, store->height,
           fd_cam == -1 ? "/dev/cam0 not open yet" : "/dev/cam0 open",
           outdir ? outdir : "not written (no -o)");
    fflush(stdout);

    while (!stop_requested) {
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        int64_t t = now_ns();
        if (rcvid == -1)
            continue;   /* EINTR */
        if (rcvid > 0 && m.type == CS_FOCUSD_MSG_AUTOFOCUS) {
            struct _msg_info info;
            /* Only a whole request is taken: MsgInfo gives the size the client sent. */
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
    printf("focusd: stopped; %lld sweeps, %ld frame rows%s\n", (long long)sweep_n, frame_n,
           write_failed ? "; WRITING A CSV FAILED" : "");
    return write_failed ? 1 : 0;
}
