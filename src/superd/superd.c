/*
 * src/superd/superd.c: the supervisor. Task 11 built its loader (the frame store); task 13 adds
 * supervision: restarts, pings, WAIT_CAMERA_OK, priority 60.
 *
 *     superd -c <config file> -f <frames folder> -l <stacks.conf> [-s <store name>]
 *            [-x <camd program>] [-o <log folder> -r <run-info.txt>] [-p <counters name>]
 *            [-F] [-n]
 *
 * What it does (docs/plan.md, "Frames sit in shared memory, built once by superd", "superd is
 * camd's parent", "superd has one loop and two helper threads", "superd's ping deadline is
 * longer than any AI burst", "When things fail"):
 *   1. Reads the config (it knows no superd.* key, so any superd.* or unknown run.* key is
 *      refused, as in every process), then plans the store with lib/store from
 *      <frames folder>/index.txt and stacks.conf.
 *   2. Reuses an existing store of that name if it is ready, passes store_check() and was built
 *      from the same files: the same index.txt and stacks.conf text and every loaded frame
 *      file's size and modification time (its source_hash; m11 review). Otherwise, or with -F,
 *      it removes the name (anyone still mapping the old object keeps it until they unmap it)
 *      and builds a new store: create, size, map read-write, copy every frame in with
 *      store_fill(), which sets the ready flag last, unmap. superd is the only process that
 *      ever maps the store writable, and only here.
 *   3. Creates its counters (include/clearsweep.h, "superd's counters"): a small shared-memory
 *      object, mode 0444, that superd alone writes and everyone else maps read-only. If the
 *      object already exists (made before staged started, so that staged could map it), superd
 *      takes it over: it gives it the counters' size and sets every counter to 0.
 *   4. Runs at priority 60, SCHED_FIFO, the highest of all, so a busy system never starves the
 *      watchdog; it is idle almost all the time.
 *   5. Waits up to 30 s for staged's /dev/focus_sim (camd needs it), then starts camd with
 *      posix_spawn(), passing -c, -s and, with -o, -o, -r and -p. superd is camd's parent, so
 *      it learns of camd's death through ordinary child-exit notification.
 *   6. Supervises, with one receive loop and two helper threads:
 *        - the exit thread waits in waitid() for any child to end and turns each exit into a
 *          pulse on superd's own channel;
 *        - the ping thread sends camd PING every 500 ms, each with a 2 s TimerTimeout()
 *          deadline, and reports each result (answered, missed, or camd gone) as a pulse;
 *        - the main loop receives those pulses and scand's WAIT_CAMERA_OK requests:
 *            camd exited       log camd_exit; start a new camd (camd_started);
 *            a ping missed     log ping_missed (with the wait); kill camd with SIGKILL
 *                              (camd_killed); its exit then starts a new one. The ping
 *                              thread's open() still blocked after 2 s counts the same;
 *            a ping answered   the first after a start: log camd_ok; answer every
 *                              WAIT_CAMERA_OK that arrived before that ping was sent
 *                              (wait_ok_reply);
 *            WAIT_CAMERA_OK    remember it and ask the ping thread to ping at once. It is
 *                              answered only by a ping sent after it arrived, never from an
 *                              older result (plan, "Camera crash" step 4). If that ping misses,
 *                              camd is killed and restarted, and the new camd's first answer
 *                              replies.
 *      Nothing is handled in a signal handler. If camd exits five times in a row without ever
 *      answering a ping (it cannot start), superd gives up restarting it and answers
 *      WAIT_CAMERA_OK with ENODEV.
 *   7. Counts pings sent, restarts and the longest ping wait, in the counters (3); every CSV
 *      writer reads the ping count from there for its closing line.
 *   8. On SIGTERM or SIGINT: stops pinging, sends camd SIGTERM so it writes its log, waits up to
 *      10 s (then SIGKILL), answers any waiting WAIT_CAMERA_OK with ENODEV, and with -o writes
 *      <log folder>/fault-log-superd.csv (format fault-log: every event above, then
 *      pings_total, ping_wait_max and restarts_total) as its last act. The rows stay in memory
 *      until then, so superd never writes to disk while a sweep runs. The store and the
 *      counters are left in place.
 *
 * Options:
 *   -c  the run's config file.         -f  the frames folder (index.txt and the frames).
 *   -l  stacks.conf.                    -s  the store's name; default CS_STORE_NAME.
 *   -x  the camd program; default "camd" in superd's own folder.
 *   -o  the log folder, for superd's fault-log file and camd's logs; needs -r.
 *       fault-log-superd.csv must not exist there yet.
 *   -r  run-info.txt, for the stamp.
 *   -p  the counters' name; default CS_PINGS_NAME ("/clearsweep-pings"). Passed on to camd.
 *   -F  build a new store even if the existing one matches (m11 review).
 *   -n  no supervision: start camd once and never ping or restart it; do not create the
 *       counters (with -o, -p must then name counters that already exist). This is task 11's
 *       loader behaviour, for the tests that start and stop camd by hand
 *       (tests/qnx/test_camd.c, tests/qnx/test_focusd.c).
 *
 * Exit code: 0 after a clean stop (camd exited 0 on SIGTERM, or was not running) with the
 * fault-log file written; 1 on any error.
 *
 * QNX and POSIX calls (SDP docs: com.qnx.doc.neutrino.lib_ref/topic/<letter>/<name>.html):
 *   shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0444)
 *       create a new named shared-memory object; fails if the name exists. Mode 0444: once
 *       superd closes its own descriptor, no other process can open the object for writing.
 *   ftruncate(fd, size)  give the object its size (all zero bytes at first).
 *   mmap(PROT_READ | PROT_WRITE, MAP_SHARED), munmap()
 *       map it into superd; MAP_SHARED means the bytes are the object's, not a private copy.
 *   shm_open(name, O_RDONLY), fstat()  open an existing store to check it.
 *   shm_unlink(name)  remove the name; the memory is freed once nobody maps it.
 *   stat()  a frame file's size and modification time, for the store's hash.
 *   sched_setscheduler(0, SCHED_FIFO, 60)  make superd real-time at priority 60; threads it
 *       creates afterwards inherit that.
 *   ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT)
 *       c/channelcreate.html: superd's channel. _NTO_CHF_FIXED_PRIORITY: receiving scand's
 *       message (priority 30) does not lower superd's main thread to 30, so the watchdog keeps
 *       60. _NTO_CHF_DISCONNECT: a pulse says when a client has gone.
 *   dispatch_create_channel(), name_attach(dpp, CS_SUPERD_NAME, 0)
 *       register the name scand finds with name_open(), on our own channel (as focusd).
 *   MsgReceive(), MsgReply(), MsgError()  wait for the next pulse or message; answer one.
 *   ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0), MsgSendPulse()
 *       a connection to our own channel, through which the helper threads send their pulses.
 *       A pulse is a tiny one-way message: the sender never waits.
 *   posix_spawn(), posix_spawnattr_setsigmask()
 *       start camd as superd's child, with an empty signal mask (superd's own mask blocks the
 *       stop signals, and a child would otherwise inherit that).
 *   waitid(P_ALL, 0, &info, WEXITED)
 *       w/waitid.html: wait until any child ends and collect it; info says which child and how
 *       (exit code or signal). Fails with ECHILD at once when there is no child; the exit
 *       thread then waits on a semaphore (sem_wait) until the main loop starts one.
 *   open("/dev/cam0"), devctl(fd, CS_DCMD_PING, NULL, 0, NULL)  the ping.
 *   TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
 *       t/timertimeout.html: a 2 s deadline on the ping's devctl(): if camd has not answered
 *       by then, devctl() returns ETIMEDOUT (CLAUDE.md hard rule 5). Its return value is
 *       checked (decisions.md): on -1 no ping is sent and the attempt counts as missed.
 *       open() itself has no deadline (decisions.md: TimerTimeout() does not reach it; it is
 *       bounded by superd). The ping thread keeps one connection open and opens a new one at
 *       once after camd has died. That open() is watched by a timer (below): if it has not
 *       returned within the 2 s ping deadline (a new camd that hung at once), the main loop
 *       counts a missed ping and kills camd, which also frees the ping thread.
 *   pthread_cond_timedwait() with a CLOCK_MONOTONIC condition variable
 *       the ping thread's wait for the next ping time, or for the main loop asking for a ping
 *       at once.
 *   kill(pid, SIGKILL), kill(pid, SIGTERM)  end camd at once / ask it to stop and write its log.
 *   timer_create(CLOCK_MONOTONIC, SIGEV_PULSE), timer_settime()  the 10 s stop deadline, and
 *       the 2 s watch on the ping thread's open(), each as a pulse on superd's own channel;
 *       timer_settime() with all zeros disarms a timer.
 *   pthread_sigmask(), sigwait()  the stop thread waits for SIGTERM/SIGINT as plain events and
 *       turns the first into a pulse, as in every ClearSweep process.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/store/store.h"

extern char **environ;

#define SUPERD_PRIO       60                         /* plan: the highest of all */
#define PING_INTERVAL_NS  (500 * INT64_C(1000000))   /* plan: a ping every 500 ms ... */
#define PING_DEADLINE_NS  (2000 * INT64_C(1000000))  /* ... each with a 2 s deadline */
#define STOP_WAIT_NS      (10 * INT64_C(1000000000)) /* camd's time to write its log on stop */
#define FOCUS_SIM_WAIT_S  30                         /* first start: wait for staged */
#define FAILED_STARTS_MAX 5     /* camd exits this often in a row with no ping answered: give up */
#define WAITERS_MAX       16    /* WAIT_CAMERA_OK requests waiting at once */
#define ROWS_MAX          4096  /* fault-log rows kept in memory */

#define PULSE_EXIT        (_PULSE_CODE_MINAVAIL + 0)  /* value: the child's pid */
#define PULSE_PING_OK     (_PULSE_CODE_MINAVAIL + 1)  /* value: the ping's sequence number */
#define PULSE_PING_MISSED (_PULSE_CODE_MINAVAIL + 2)  /* value: as above */
#define PULSE_PING_GONE   (_PULSE_CODE_MINAVAIL + 3)  /* value: as above */
#define PULSE_STOP        (_PULSE_CODE_MINAVAIL + 4)  /* SIGTERM or SIGINT arrived */
#define PULSE_STOP_LATE   (_PULSE_CODE_MINAVAIL + 5)  /* camd did not stop within 10 s */
#define PULSE_OPEN_LATE   (_PULSE_CODE_MINAVAIL + 6)  /* the ping thread's open() timer ran out */

static struct config cfg;               /* about 90 KB: kept off the stack */
static struct store_plan plan;          /* about 300 KB */
static struct stamp_run_info run_info;

static int fail_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("superd: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return -1;
}

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* ---- the frame store (task 11; the hash and -F from the m11 review) ----------------------- */

/* Fold every loaded frame file's size and modification time into the plan's source_hash, so a
 * store built from other frame files (re-converted with an unchanged index.txt) is not reused. */
static int hash_frame_files(void)
{
    uint64_t h = plan.h.source_hash;
    h = store_fnv1a(h, "\0frames\0", 8);
    for (uint32_t i = 0; i < plan.h.frame_count; i++) {
        char path[STORE_PATH_LEN * 2];
        snprintf(path, sizeof path, "%s/%s", plan.frames_dir, plan.file[i]);
        struct stat st;
        if (stat(path, &st) != 0)
            return fail_msg("frame file %s: %s", path, strerror(errno));
        int64_t size = (int64_t)st.st_size, mtime = (int64_t)st.st_mtime;
        h = store_fnv1a(h, &size, sizeof size);
        h = store_fnv1a(h, &mtime, sizeof mtime);
    }
    plan.h.source_hash = h;
    return 0;
}

/* 1 if the store called name exists, is ready, is sane and was built from the same files as
 * the plan; 0 if not (it may not exist). */
static int existing_store_matches(const char *name)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1)
        return 0;
    struct stat st;
    int ok = 0;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        size_t len = (size_t)st.st_size;
        void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
            char err[STORE_ERR_LEN];
            const struct cs_store_header *h = p;
            if (store_check(p, len, err, sizeof err) != STORE_OK)
                printf("superd: the existing store %s is not usable (%s); building a new one\n",
                       name, err);
            else if (h->source_hash != plan.h.source_hash ||
                     h->total_bytes != plan.h.total_bytes)
                printf("superd: the existing store %s was built from other files; building a "
                       "new one\n", name);
            else
                ok = 1;
            munmap(p, len);
        }
    }
    close(fd);
    return ok;
}

/* Build a new store called name from the plan. */
static int build_store(const char *name)
{
    shm_unlink(name);   /* a stale or different store goes (it may not exist: fine) */
    size_t len = (size_t)plan.h.total_bytes;
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0444);
    if (fd == -1)
        return fail_msg("frame store %s: shm_open: %s", name, strerror(errno));
    if (ftruncate(fd, (off_t)len) == -1) {
        int e = errno;
        close(fd);
        shm_unlink(name);
        return fail_msg("frame store %s: ftruncate to %zu bytes: %s", name, len, strerror(e));
    }
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        int e = errno;
        shm_unlink(name);
        return fail_msg("frame store %s: mmap: %s", name, strerror(e));
    }
    int rc = store_fill(&plan, p, len);
    munmap(p, len);
    if (rc != STORE_OK) {
        shm_unlink(name);   /* not ready; nobody may use it */
        return fail_msg("frame store %s: %s", name, plan.err);
    }
    return 0;
}

/* ---- the counters --------------------------------------------------------------------------- */

static struct cs_superd_counters *counters;   /* superd's read-write mapping */

/* Create the counters object, or take over one that exists, and set every counter to 0. */
static int make_counters(const char *name)
{
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0444);
    if (fd == -1 && errno == EEXIST)
        fd = shm_open(name, O_RDWR, 0);   /* made before staged started: take it over */
    if (fd == -1)
        return fail_msg("counters %s: shm_open: %s", name, strerror(errno));
    struct stat st;
    if (fstat(fd, &st) == -1 ||
        ((size_t)st.st_size < sizeof *counters &&
         ftruncate(fd, (off_t)sizeof *counters) == -1)) {
        int e = errno;
        close(fd);
        return fail_msg("counters %s: size: %s", name, strerror(e));
    }
    void *p = mmap(NULL, sizeof *counters, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return fail_msg("counters %s: mmap: %s", name, strerror(errno));
    counters = p;
    /* One aligned 64-bit store each, so a reader never sees half a value. */
    __atomic_store_n(&counters->pings, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&counters->restarts, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&counters->ping_wait_max_ns, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&counters->camd_pid, 0, __ATOMIC_RELEASE);
    return 0;
}

/* ---- the fault-log rows, kept in memory until superd stops --------------------------------- */

static char rows[ROWS_MAX][96];
static int  row_n, rows_dropped;

static void event(const char *name, int64_t value, int has_value)
{
    int64_t t = now_ns();
    printf("superd: %s%s", name, has_value ? " " : "");
    if (has_value)
        printf("%lld", (long long)value);
    printf(" (t %lld)\n", (long long)t);
    fflush(stdout);
    if (row_n == ROWS_MAX) {
        rows_dropped++;
        return;
    }
    if (has_value)
        snprintf(rows[row_n++], sizeof rows[0], "%lld,superd,%s,,,%lld", (long long)t, name,
                 (long long)value);
    else
        snprintf(rows[row_n++], sizeof rows[0], "%lld,superd,%s,,,", (long long)t, name);
}

/* ---- shared between the threads ----------------------------------------------------------- */

static int chid, self_coid;
static atomic_int  camd_gen;            /* +1 at each camd start: which camd a ping reached */
static atomic_long ping_started_seq;    /* the last ping's sequence number (from 1) */
/* The ping thread's open() of /dev/cam0, watched by the main loop (open() can take no
 * TimerTimeout() deadline): when it started (0: no open() in progress), and for which camd. */
static atomic_llong open_started_ns;
static atomic_int  open_gen;
static timer_t     open_timer;          /* sends PULSE_OPEN_LATE 2 s after an open() starts */
static atomic_int  stopping;

/* The exit thread's findings, read by the main loop on PULSE_EXIT. */
#define EXITS_MAX 16
static pthread_mutex_t exits_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { pid_t pid; int code, status; } exits[EXITS_MAX];
static sem_t child_started;

/* The ping thread's results, by sequence number; read by the main loop on its pulses. */
#define RESULTS_MAX 64
static pthread_mutex_t ping_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  ping_cond;
static int ping_now;                    /* the main loop asks for a ping at once */
static struct { long seq; int gen; int64_t wait_ns, t_ns; } results[RESULTS_MAX];

/* ---- the exit thread ------------------------------------------------------------------------ */

static void *exit_thread(void *arg)
{
    (void)arg;
    for (;;) {
        siginfo_t info;
        memset(&info, 0, sizeof info);
        if (waitid(P_ALL, 0, &info, WEXITED) == -1) {
            if (errno == ECHILD) {
                /* No child at all: wait until the main loop starts one. */
                while (sem_wait(&child_started) == -1 && errno == EINTR)
                    ;
            }
            continue;   /* EINTR, or a child has started */
        }
        pthread_mutex_lock(&exits_lock);
        int slot = (int)(info.si_pid % EXITS_MAX);
        exits[slot].pid = info.si_pid;
        exits[slot].code = info.si_code;      /* CLD_EXITED, CLD_KILLED or CLD_DUMPED */
        exits[slot].status = info.si_status;  /* the exit code, or the signal */
        pthread_mutex_unlock(&exits_lock);
        MsgSendPulse(self_coid, SUPERD_PRIO, PULSE_EXIT, (int)info.si_pid);
    }
    return NULL;
}

/* ---- the ping thread ------------------------------------------------------------------------ */

static void *ping_thread(void *arg)
{
    (void)arg;
    int fd = -1, fd_gen = 0;
    int64_t next = now_ns();
    for (;;) {
        /* Wait for the next ping time, or for the main loop asking for a ping now. */
        pthread_mutex_lock(&ping_lock);
        struct timespec until = { .tv_sec = next / 1000000000, .tv_nsec = next % 1000000000 };
        while (!ping_now && !atomic_load(&stopping) && now_ns() < next)
            pthread_cond_timedwait(&ping_cond, &ping_lock, &until);
        ping_now = 0;
        pthread_mutex_unlock(&ping_lock);
        if (atomic_load(&stopping))
            break;
        int64_t t0 = now_ns();
        next = t0 + PING_INTERVAL_NS;

        if (fd == -1) {
            /* open() is a message to camd too, and takes no deadline (see the top). A camd
             * that hangs right after its start (an armed fault) would hold this thread in
             * open() for good, with no ping ever missed. So a timer watches it: if open() has
             * not returned after the ping deadline, the main loop counts a missed ping and
             * kills that camd, which also ends this open() with an error. */
            fd_gen = atomic_load(&camd_gen);
            atomic_store(&open_gen, fd_gen);
            atomic_store(&open_started_ns, (long long)now_ns());
            struct itimerspec its;
            memset(&its, 0, sizeof its);
            its.it_value.tv_sec = PING_DEADLINE_NS / 1000000000;
            its.it_value.tv_nsec = PING_DEADLINE_NS % 1000000000;
            timer_settime(open_timer, 0, &its, NULL);
            fd = open(CS_PATH_CAM, O_RDWR);
            memset(&its, 0, sizeof its);
            timer_settime(open_timer, 0, &its, NULL);   /* all zero: disarm */
            atomic_store(&open_started_ns, 0);
            if (fd == -1) {
                /* camd is not registered (yet): no ping sent; try again in 50 ms. */
                next = t0 + 50 * INT64_C(1000000);
                continue;
            }
        }
        long seq = atomic_fetch_add(&ping_started_seq, 1) + 1;
        __atomic_add_fetch(&counters->pings, 1, __ATOMIC_RELEASE);
        int rc;
        uint64_t ns = (uint64_t)PING_DEADLINE_NS;
        t0 = now_ns();
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns,
                         NULL) == -1)
            rc = ETIMEDOUT;   /* no deadline could be set: never send without one */
        else
            rc = devctl(fd, CS_DCMD_PING, NULL, 0, NULL);
        int64_t t1 = now_ns(), wait = t1 - t0;
        if (wait > __atomic_load_n(&counters->ping_wait_max_ns, __ATOMIC_ACQUIRE))
            __atomic_store_n(&counters->ping_wait_max_ns, wait, __ATOMIC_RELEASE);

        pthread_mutex_lock(&ping_lock);
        results[seq % RESULTS_MAX].seq = seq;
        results[seq % RESULTS_MAX].gen = fd_gen;
        results[seq % RESULTS_MAX].wait_ns = wait;
        results[seq % RESULTS_MAX].t_ns = t1;
        pthread_mutex_unlock(&ping_lock);

        int code;
        if (rc == EOK) {
            code = PULSE_PING_OK;
        } else if (rc == ETIMEDOUT) {
            code = PULSE_PING_MISSED;
        } else {
            code = PULSE_PING_GONE;   /* ESRCH or EBADF: that camd has died; reopen next time */
            close(fd);
            fd = -1;
            next = now_ns();          /* reopen at once: the new camd is pinged within 50 ms */
        }
        MsgSendPulse(self_coid, SUPERD_PRIO, code, (int)seq);
    }
    if (fd != -1)
        close(fd);
    return NULL;
}

static void ask_ping(void)
{
    pthread_mutex_lock(&ping_lock);
    ping_now = 1;
    pthread_cond_signal(&ping_cond);
    pthread_mutex_unlock(&ping_lock);
}

/* ---- the stop thread ------------------------------------------------------------------------ */

static void *stop_thread(void *arg)
{
    sigset_t *sigs = arg;
    int sig;
    if (sigwait(sigs, &sig) == 0)
        MsgSendPulse(self_coid, SUPERD_PRIO, PULSE_STOP, sig);
    return NULL;
}

/* ---- starting camd -------------------------------------------------------------------------- */

static const char *camd_prog, *conf_path, *store_name, *outdir, *runinfo, *pings_name;

static pid_t start_camd(void)
{
    char *args[12];
    int n = 0;
    args[n++] = (char *)camd_prog;
    args[n++] = "-c"; args[n++] = (char *)conf_path;
    args[n++] = "-s"; args[n++] = (char *)store_name;
    if (outdir) {
        args[n++] = "-o"; args[n++] = (char *)outdir;
        args[n++] = "-r"; args[n++] = (char *)runinfo;
        args[n++] = "-p"; args[n++] = (char *)pings_name;
    }
    args[n] = NULL;

    posix_spawnattr_t attr;
    sigset_t none;
    sigemptyset(&none);
    pid_t pid = -1;
    int rc = posix_spawnattr_init(&attr);
    if (rc == 0) rc = posix_spawnattr_setsigmask(&attr, &none);
    if (rc == 0) rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    if (rc == 0) rc = posix_spawn(&pid, camd_prog, NULL, &attr, args, environ);
    posix_spawnattr_destroy(&attr);
    if (rc != 0) {
        fail_msg("posix_spawn %s: %s", camd_prog, strerror(rc));
        return -1;
    }
    sem_post(&child_started);   /* wake the exit thread if it found no child */
    return pid;
}

static void describe_exit(pid_t pid, int code, int status)
{
    if (code == CLD_EXITED)
        printf("superd: camd (pid %d) exited with code %d\n", (int)pid, status);
    else
        printf("superd: camd (pid %d) was ended by signal %d\n", (int)pid, status);
    fflush(stdout);
}

/* ---- writing the fault-log file ------------------------------------------------------------- */

static void write_rows(FILE *f)
{
    for (int i = 0; i < row_n; i++)
        fprintf(f, "%s\n", rows[i]);
}

static int write_fault_log(void)
{
    char path[1024];
    if (snprintf(path, sizeof path, "%s/fault-log-superd.csv", outdir) >= (int)sizeof path)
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
    int ok = stamp_write(f, STAMP_FAULT_LOG, "superd", &cfg, &run_info, err, sizeof err) ==
             STAMP_OK;
    if (ok) {
        write_rows(f);
        uint64_t pings = __atomic_load_n(&counters->pings, __ATOMIC_ACQUIRE);
        ok = stamp_close(f, STAMP_FAULT_LOG, (int64_t)pings, err, sizeof err) == STAMP_OK;
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        remove(path);
        return fail_msg("writing %s failed: %s", path, err);
    }
    return 0;
}

/* ---- the main loop -------------------------------------------------------------------------- */

union rx {
    uint16_t                  type;
    struct _pulse             pulse;
    struct cs_wait_ok_request wait;
};

static struct { rcvid_t rcvid; long mark; } waiters[WAITERS_MAX];
static int waiter_n;

static void reply_wait(rcvid_t rcvid, int status, int64_t t_ok)
{
    struct cs_wait_ok_reply r;
    memset(&r, 0, sizeof r);
    r.status = status;
    r.t_ok_ns = t_ok;
    r.restarts = counters ? __atomic_load_n(&counters->restarts, __ATOMIC_ACQUIRE) : 0;
    MsgReply(rcvid, EOK, &r, sizeof r);
}

static int usage(void)
{
    fprintf(stderr, "usage: superd -c <config file> -f <frames folder> -l <stacks.conf> "
            "[-s <store name>] [-x <camd program>] [-o <log folder> -r <run-info.txt>] "
            "[-p <counters name>] [-F] [-n]\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *frames = NULL, *stacks = NULL;
    int force = 0, supervise = 1, opt;
    store_name = CS_STORE_NAME;
    while ((opt = getopt(argc, argv, "c:f:l:s:x:o:r:p:Fn")) != -1) {
        switch (opt) {
        case 'c': conf_path = optarg; break;
        case 'f': frames = optarg; break;
        case 'l': stacks = optarg; break;
        case 's': store_name = optarg; break;
        case 'x': camd_prog = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pings_name = optarg; break;
        case 'F': force = 1; break;
        case 'n': supervise = 0; break;
        default: return usage();
        }
    }
    if (!conf_path || !frames || !stacks || optind != argc)
        return usage();
    if ((outdir != NULL) != (runinfo != NULL)) {
        fprintf(stderr, "superd: -o and -r go together\n");
        return usage();
    }
    if (!supervise && outdir && !pings_name) {
        fprintf(stderr, "superd: with -n and -o, -p must name existing counters\n");
        return usage();
    }
    if (!pings_name)
        pings_name = CS_PINGS_NAME;
    /* Default camd program: "camd" in the same folder as superd. */
    static char camd_default[1024];
    if (!camd_prog) {
        const char *slash = strrchr(argv[0], '/');
        int dirlen = slash ? (int)(slash - argv[0]) : 1;
        snprintf(camd_default, sizeof camd_default, "%.*s/camd", dirlen, slash ? argv[0] : ".");
        camd_prog = camd_default;
    }

    if (config_load(&cfg, conf_path) != CONFIG_OK || config_finish(&cfg, "superd") != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg)), 1;
    if (supervise && outdir) {
        if (stamp_read_run_info(&run_info, runinfo) != STAMP_OK)
            return fail_msg("run-info: %s", run_info.err), 1;
        char path[1024];
        snprintf(path, sizeof path, "%s/fault-log-superd.csv", outdir);
        if (access(outdir, W_OK) != 0)
            return fail_msg("log folder %s: %s", outdir, strerror(errno)), 1;
        if (access(path, F_OK) == 0)
            return fail_msg("%s exists already; superd never overwrites an earlier run's file",
                            path), 1;
    }

    /* The counters first, so that processes started meanwhile can map them. */
    if (supervise && make_counters(pings_name) != 0)
        return 1;

    int64_t t_start = now_ns();
    if (store_plan_load(&plan, frames, stacks) != STORE_OK)
        return fail_msg("%s", plan.err), 1;
    if (hash_frame_files() != 0)
        return 1;
    const char *how;
    if (!force && existing_store_matches(store_name)) {
        how = "reused (already loaded from the same files)";
    } else {
        if (build_store(store_name) != 0)
            return 1;
        how = force ? "built (-F: rebuild forced)" : "built";
    }
    printf("superd: frame store %s %s: %u frames of %ux%u from %s, %u tiles numbered, "
           "%llu bytes, in %.1f s\n", store_name, how, plan.h.frame_count, plan.h.width,
           plan.h.height, stacks, plan.h.tile_count, (unsigned long long)plan.h.total_bytes,
           (now_ns() - t_start) / 1e9);
    fflush(stdout);

    /* The stop signals become plain events for the stop thread. Blocked here, before any
     * thread starts, so every thread inherits the block. */
    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = SUPERD_PRIO;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", SUPERD_PRIO,
                        strerror(errno)), 1;

    chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT);
    if (chid == -1)
        return fail_msg("ChannelCreate: %s", strerror(errno)), 1;
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp)
        return fail_msg("dispatch_create_channel: %s", strerror(errno)), 1;
    name_attach_t *na = NULL;
    if (supervise) {
        na = name_attach(dpp, CS_SUPERD_NAME, 0);
        if (!na)
            return fail_msg("name_attach %s: %s (is another superd running?)", CS_SUPERD_NAME,
                            strerror(errno)), 1;
        if (na->chid != chid)
            return fail_msg("name_attach used channel %d, not ours (%d)", na->chid, chid), 1;
    }
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1)
        return fail_msg("ConnectAttach: %s", strerror(errno)), 1;
    timer_t stop_timer;
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self_coid, SUPERD_PRIO, PULSE_STOP_LATE, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &stop_timer) == -1)
        return fail_msg("timer_create: %s", strerror(errno)), 1;
    SIGEV_PULSE_INIT(&ev, self_coid, SUPERD_PRIO, PULSE_OPEN_LATE, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &open_timer) == -1)
        return fail_msg("timer_create: %s", strerror(errno)), 1;

    if (sem_init(&child_started, 0, 0) == -1)
        return fail_msg("sem_init: %s", strerror(errno)), 1;
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&ping_cond, &ca);

    pthread_t th_stop, th_exit, th_ping;
    if (pthread_create(&th_stop, NULL, stop_thread, &stop_sigs) != 0 ||
        pthread_create(&th_exit, NULL, exit_thread, NULL) != 0)
        return fail_msg("pthread_create failed"), 1;

    /* camd opens staged's /dev/focus_sim at start: wait for staged, up to FOCUS_SIM_WAIT_S. */
    for (int i = 0; i < FOCUS_SIM_WAIT_S * 10; i++) {
        struct stat st;
        if (stat(CS_PATH_FOCUS_SIM, &st) == 0)
            break;
        if (i == 0) {
            printf("superd: waiting for %s (staged) before starting camd\n", CS_PATH_FOCUS_SIM);
            fflush(stdout);
        }
        usleep(100000);
    }

    atomic_fetch_add(&camd_gen, 1);
    pid_t pid = start_camd();
    if (pid == -1)
        return 1;
    if (counters)
        __atomic_store_n(&counters->camd_pid, (int64_t)pid, __ATOMIC_RELEASE);
    printf("superd: started camd (%s), pid %d; priority %d; %s\n", camd_prog, (int)pid,
           SUPERD_PRIO, supervise ? "supervising (ping every 500 ms, deadline 2 s)"
                                  : "not supervising (-n)");
    fflush(stdout);
    if (supervise) {
        event("camd_started", 0, 0);
        if (pthread_create(&th_ping, NULL, ping_thread, NULL) != 0)
            return fail_msg("pthread_create failed"), 1;
    }

    int camd_ok = 0;        /* the running camd has answered a ping */
    int failed_starts = 0;  /* camd exits in a row with no ping answered */
    int gave_up = 0, rc = 0, camd_stop_code = -1, camd_stop_status = 0;
    int64_t restarts = 0;
    for (;;) {
        union rx m;
        rcvid_t rcvid = MsgReceive(chid, &m, sizeof m, NULL);
        if (rcvid == -1)
            continue;   /* EINTR */

        if (rcvid > 0) {
            if (m.type == _IO_CONNECT) {
                MsgReply(rcvid, EOK, NULL, 0);            /* name_open() connecting */
            } else if (m.type == CS_SUPERD_MSG_WAIT_CAMERA_OK && supervise) {
                struct _msg_info info;
                if (MsgInfo(rcvid, &info) == -1 || info.srcmsglen < (ssize_t)sizeof m.wait ||
                    m.wait.zero16 != 0 || m.wait.zero != 0) {
                    reply_wait(rcvid, EINVAL, 0);
                } else if (gave_up || atomic_load(&stopping)) {
                    reply_wait(rcvid, ENODEV, 0);
                } else if (waiter_n == WAITERS_MAX) {
                    MsgError(rcvid, EAGAIN);
                } else {
                    /* Only a ping sent after now may answer it. */
                    waiters[waiter_n].rcvid = rcvid;
                    waiters[waiter_n].mark = atomic_load(&ping_started_seq);
                    waiter_n++;
                    ask_ping();
                }
            } else {
                MsgError(rcvid, ENOSYS);
            }
            continue;
        }

        /* A pulse. */
        int code = m.pulse.code, value = m.pulse.value.sival_int;
        if (code == _PULSE_CODE_DISCONNECT) {
            ConnectDetach(m.pulse.scoid);
        } else if (code == PULSE_EXIT) {
            pthread_mutex_lock(&exits_lock);
            int slot = value % EXITS_MAX;
            int ecode = exits[slot].code, estatus = exits[slot].status;
            pthread_mutex_unlock(&exits_lock);
            if (value != pid)
                continue;   /* not camd (cannot happen: camd is our only child) */
            describe_exit(pid, ecode, estatus);
            pid = -1;
            if (counters)
                __atomic_store_n(&counters->camd_pid, 0, __ATOMIC_RELEASE);
            if (atomic_load(&stopping)) {
                camd_stop_code = ecode;
                camd_stop_status = estatus;
                break;
            }
            if (!supervise)
                continue;   /* -n: not restarted */
            event("camd_exit", 0, 0);
            failed_starts = camd_ok ? 0 : failed_starts + 1;
            camd_ok = 0;
            if (failed_starts >= FAILED_STARTS_MAX) {
                gave_up = 1;
                fail_msg("camd exited %d times in a row without answering a ping; not "
                         "restarting it again", failed_starts);
                for (int i = 0; i < waiter_n; i++)
                    reply_wait(waiters[i].rcvid, ENODEV, 0);
                waiter_n = 0;
                continue;
            }
            atomic_fetch_add(&camd_gen, 1);
            pid = start_camd();
            if (pid == -1) {
                gave_up = 1;
                for (int i = 0; i < waiter_n; i++)
                    reply_wait(waiters[i].rcvid, ENODEV, 0);
                waiter_n = 0;
                continue;
            }
            restarts++;
            __atomic_store_n(&counters->restarts, (uint64_t)restarts, __ATOMIC_RELEASE);
            __atomic_store_n(&counters->camd_pid, (int64_t)pid, __ATOMIC_RELEASE);
            event("camd_started", 0, 0);
            ask_ping();
        } else if (code == PULSE_PING_OK || code == PULSE_PING_MISSED ||
                   code == PULSE_PING_GONE) {
            pthread_mutex_lock(&ping_lock);
            int gen = results[value % RESULTS_MAX].gen;
            int64_t wait = results[value % RESULTS_MAX].wait_ns;
            int64_t t_ok = results[value % RESULTS_MAX].t_ns;
            pthread_mutex_unlock(&ping_lock);
            int current = gen == atomic_load(&camd_gen) && pid > 0;
            if (code == PULSE_PING_MISSED) {
                event("ping_missed", wait, 1);
                if (current && !atomic_load(&stopping)) {
                    kill(pid, SIGKILL);     /* hung: from here it is the crash case */
                    event("camd_killed", 0, 0);
                }
            } else if (code == PULSE_PING_OK && current) {
                if (!camd_ok) {
                    camd_ok = 1;
                    failed_starts = 0;
                    event("camd_ok", 0, 0);
                }
                /* Answer every waiter whose request came before this ping was sent. */
                int k = 0;
                for (int i = 0; i < waiter_n; i++) {
                    if ((long)value > waiters[i].mark) {
                        reply_wait(waiters[i].rcvid, EOK, t_ok);
                        event("wait_ok_reply", 0, 0);
                    } else {
                        waiters[k++] = waiters[i];
                    }
                }
                waiter_n = k;
            } else if (waiter_n > 0) {
                ask_ping();   /* gone, or a ping to an old camd: a waiter needs a fresh one */
            }
        } else if (code == PULSE_OPEN_LATE) {
            /* The ping thread's open() has not returned within the ping deadline: camd is
             * hung. This counts as a ping sent and missed. A late pulse from an open() that
             * has since returned (or a newer one not yet due) is ignored. */
            int64_t t = (int64_t)atomic_load(&open_started_ns);
            int64_t wait = now_ns() - t;
            if (t == 0 || wait < PING_DEADLINE_NS)
                continue;
            __atomic_add_fetch(&counters->pings, 1, __ATOMIC_RELEASE);
            if (wait > __atomic_load_n(&counters->ping_wait_max_ns, __ATOMIC_ACQUIRE))
                __atomic_store_n(&counters->ping_wait_max_ns, wait, __ATOMIC_RELEASE);
            event("ping_missed", wait, 1);
            if (atomic_load(&open_gen) == atomic_load(&camd_gen) && pid > 0 &&
                !atomic_load(&stopping)) {
                kill(pid, SIGKILL);
                event("camd_killed", 0, 0);
            }
        } else if (code == PULSE_STOP) {
            if (atomic_load(&stopping))
                continue;
            atomic_store(&stopping, 1);
            pthread_mutex_lock(&ping_lock);
            pthread_cond_signal(&ping_cond);
            pthread_mutex_unlock(&ping_lock);
            for (int i = 0; i < waiter_n; i++)
                reply_wait(waiters[i].rcvid, ENODEV, 0);
            waiter_n = 0;
            if (pid <= 0)
                break;
            kill(pid, SIGTERM);     /* camd writes its log, then exits */
            struct itimerspec its;
            memset(&its, 0, sizeof its);
            its.it_value.tv_sec = STOP_WAIT_NS / 1000000000;
            timer_settime(stop_timer, 0, &its, NULL);
        } else if (code == PULSE_STOP_LATE) {
            if (pid > 0) {
                printf("superd: camd did not stop within 10 s; sending SIGKILL\n");
                fflush(stdout);
                kill(pid, SIGKILL);   /* its exit pulse ends the loop */
                rc = 1;
            }
        }
    }

    /* Stopped. camd has exited (or was never running). */
    if (camd_stop_code != -1 && !(camd_stop_code == CLD_EXITED && camd_stop_status == 0))
        rc = 1;
    if (supervise) {
        pthread_join(th_ping, NULL);
        event("pings_total", (int64_t)__atomic_load_n(&counters->pings, __ATOMIC_ACQUIRE), 1);
        event("ping_wait_max",
              __atomic_load_n(&counters->ping_wait_max_ns, __ATOMIC_ACQUIRE), 1);
        event("restarts_total", restarts, 1);
        if (rows_dropped)
            fail_msg("%d fault-log rows did not fit in memory and are not in the file",
                     rows_dropped);
        if (outdir && write_fault_log() != 0)
            rc = 1;
    }
    if (na)
        name_detach(na, 0);
    printf("superd: stopped; %lld restarts; frame store %s left in place%s\n",
           (long long)restarts, store_name, rc ? "; NOT A CLEAN STOP" : "");
    return rc;
}
