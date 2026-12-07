/*
 * tests/qnx/test_camd.c: the frame store, superd's loader and camd, in the QNX guest.
 * Run by `make qnx-test`, from the guest folder qnx/qnx-test.sh copies into: there it finds
 * ./bin/staged, ./bin/superd, ./bin/camd and ./tests/fixtures/run-info.txt (made up). It writes
 * a made-up frames folder (tiny 8 x 4 frames), its config files and the logs under
 * ./camd-test/, emptied first. Needs root and no other staged or camd running.
 *
 * The made-up frames (tile numbers as lib/tiles gives them: all blood tiles have y = 800, so
 * they sort by x; USAF/11 comes last):
 *   tile 0  tile_example (-4000, 800)  9 planes, z -83.0, -82.5, ... -79.0   listed
 *   tile 1  tile_example (500, 800)    3 planes, z -60.0, -59.5, -59.0       listed
 *   tile 2  tile_example (1000, 800)   2 planes, z -45.0, -44.5              NOT listed
 *   tile 3  USAF/11                    4 planes, z 56.0, 58.5, 61.0, 63.5    listed
 * so the store holds 16 slots: tile 0 in slots 0-8, tile 1 in 9-11, tile 3 in 12-15. Every
 * pixel of a frame holds 16 x tile + plane + 1, so a slot's bytes show which plane it is.
 *
 * The stage (staged) runs with no ramp, no backlash, no drift and no delays, so its true z is
 * exactly the commanded path, which the test works out itself from each move's plan with
 * lib/motion. For every frame camd hands out, the test works out t_k = t0 + k x T, the stage's
 * tile and z at t_k from its own model, and the plane nearest that z from its own list of the
 * made-up planes, then checks camd's slot against that (and checks its model against staged's
 * POS_AT answer too).
 *
 * Exit code 0 if every check passed.
 *
 * QNX calls, besides those of staged, superd and camd (see their sources):
 *   devctl(fd, cmd, &buf, size, NULL)   d/devctl.html: send one command; EOK or an error.
 *   TimerTimeout()  t/timertimeout.html: a deadline on the next blocking kernel call; set before
 *       every message to camd (CLAUDE.md, hard rule 5), its return value checked.
 *   open("/proc/<pid>/ctl"), devctl(DCMD_PROC_TIDSTATUS)  read a thread's priority and policy.
 *   shm_open(), ftruncate(), mmap()  map the store; make the stand-in ping counter and broken
 *       copies of the store.
 *   fork(), execv(), kill(), waitpid()  start and stop the programs.
 *   pthread_attr_setschedpolicy()/setschedparam() with PTHREAD_EXPLICIT_SCHED
 *       start a thread as SCHED_FIFO at a chosen priority (p/pthread_attr_setschedparam.html).
 *   ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask)  pin a thread to one CPU (t/threadctl.html);
 *       _syspage_ptr->num_cpu  the number of CPUs.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/stat.h>
#include <sys/syspage.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/frameclock/frameclock.h"
#include "../../lib/motion/motion.h"
#include "../../lib/store/store.h"

#define MS INT64_C(1000000)
#define S  INT64_C(1000000000)
#define WORK "camd-test"
#define STORE "/cs-test-camd-frames"
#define NOTREADY "/cs-test-camd-notready"
#define BADMAGIC "/cs-test-camd-badmagic"
#define PING_SHM "/cs-test-camd-pings"
#define RUNINFO "tests/fixtures/run-info.txt"
#define FW 8
#define FH 4
#define T_NS INT64_C(33333333)   /* 1e9 / 30, rounded */

static int passed, failed;

#define CHECK(cond, ...) check_((cond), #cond, __LINE__, __VA_ARGS__)
static void check_(int ok, const char *expr, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("  %s line %d: ", ok ? "ok  " : "FAIL", line);
    vprintf(fmt, ap);
    if (!ok)
        printf("   [%s]", expr);
    printf("\n");
    va_end(ap);
    if (ok) passed++; else failed++;
}

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * S + ts.tv_nsec;
}

static void sleep_until(int64_t t)
{
    struct timespec ts = { .tv_sec = t / S, .tv_nsec = t % S };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

static const char *ename(int e)
{
    switch (e) {
    case EOK: return "EOK";        case EBUSY: return "EBUSY";     case EINVAL: return "EINVAL";
    case ERANGE: return "ERANGE";  case ENOTTY: return "ENOTTY";   case ESRCH: return "ESRCH";
    case EBADF: return "EBADF";    case ENODATA: return "ENODATA"; case ETIMEDOUT: return "ETIMEDOUT";
    default: return "other";
    }
}

static int write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(text, f);
    return fclose(f);
}

static char file_buf[65536];

/* Whole file into buf (NUL-terminated); returns its length or -1. */
static long read_file(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return (long)n;
}

/* ---- the made-up frames ----------------------------------------------------------------- */

struct fx_tile {
    const char *stack;
    int x, y, planes;
    double z0, dz;          /* plane i is at z0 + i x dz */
    int steps0, dsteps;     /* the same in steps, for the file names */
    int listed;             /* in stacks.conf */
    int first_slot;         /* where the store should put it; -1 if not listed */
};
static const struct fx_tile fx[] = {
    { "tile_example", -4000, 800, 9, -83.0, 0.5, -1660, 10, 1, 0 },
    { "tile_example", 500, 800, 3, -60.0, 0.5, -1200, 10, 1, 9 },
    { "tile_example", 1000, 800, 2, -45.0, 0.5, -900, 10, 0, -1 },
    { "USAF/11", 0, 0, 4, 56.0, 2.5, 1120, 50, 1, 12 },
};
#define FX_TILES 4
#define FX_SLOTS 16

static double fx_z(int t, int plane) { return fx[t].z0 + plane * fx[t].dz; }
static int fill_byte(int t, int plane) { return 16 * t + plane + 1; }

static int make_fixture(void)
{
    FILE *idx = fopen(WORK "/frames/index.txt", "w");
    if (!idx) return -1;
    fprintf(idx, "# made-up frames for tests/qnx/test_camd.c\n");
    unsigned char px[FW * FH];
    for (int t = 0; t < FX_TILES; t++) {
        char dir[256], cmd[300];
        if (strcmp(fx[t].stack, "USAF/11") == 0)
            snprintf(dir, sizeof dir, "USAF/11");
        else
            snprintf(dir, sizeof dir, "tile_example/%d_%d", fx[t].x, fx[t].y);
        snprintf(cmd, sizeof cmd, "mkdir -p " WORK "/frames/%s", dir);
        if (system(cmd) != 0) return -1;
        for (int p = 0; p < fx[t].planes; p++) {
            int steps = fx[t].steps0 + p * fx[t].dsteps;
            char rel[300], path[400];
            snprintf(rel, sizeof rel, "%s/%d.raw", dir, steps);
            snprintf(path, sizeof path, WORK "/frames/%s", rel);
            fprintf(idx, "%s %d %d %d %d %.4f %d %d %s\n", fx[t].stack, fx[t].x, fx[t].y, p,
                    steps, fx_z(t, p), FW, FH, rel);
            memset(px, fill_byte(t, p), sizeof px);
            FILE *f = fopen(path, "wb");
            if (!f || fwrite(px, 1, sizeof px, f) != sizeof px) return -1;
            fclose(f);
        }
    }
    fclose(idx);
    return write_file(WORK "/stacks.conf",
                      "# test_camd: tiles 0, 1 and USAF/11; tile 2 is left out\n"
                      "tile_example -4000 800\ntile_example 500 800\nUSAF/11\n");
}

/* The plane of made-up tile t nearest z, the lower one on a tie. *amb = 1 if two planes are
 * within 1e-9 um of equally near (then either is accepted); *oos = 1 if z is outside the
 * stack (and *oos_amb = 1 if z is within 1e-9 um of an edge, where either is accepted). */
static int fx_nearest(int t, double z, int *amb, int *oos, int *oos_amb)
{
    int best = 0;
    double best_d = fabs(fx_z(t, 0) - z);
    *amb = 0;
    for (int p = 1; p < fx[t].planes; p++) {
        double d = fabs(fx_z(t, p) - z);
        if (d < best_d - 1e-9) {
            best = p;
            best_d = d;
            *amb = 0;
        } else if (fabs(d - best_d) <= 1e-9) {
            *amb = 1;
        }
    }
    double lo = fx_z(t, 0), hi = fx_z(t, fx[t].planes - 1);
    *oos = (z < lo || z > hi);
    *oos_amb = (fabs(z - lo) <= 1e-9 || fabs(z - hi) <= 1e-9);
    return best;
}

/* ---- starting and stopping programs ------------------------------------------------------ */

/* Start args[0] with args; stdout and stderr go to WORK/<tag>.out and WORK/<tag>.err. */
static pid_t start_prog(char *const args[], const char *tag)
{
    char out[256], err[256];
    snprintf(out, sizeof out, WORK "/%s.out", tag);
    snprintf(err, sizeof err, WORK "/%s.err", tag);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        int fo = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int fe = open(err, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fo == -1 || fe == -1) _exit(127);
        dup2(fo, 1);
        dup2(fe, 2);
        execv(args[0], args);
        _exit(127);
    }
    return pid;
}

/* Wait up to 10 s for path to appear. 0 if it did; -1 if not, or if child (when > 0) exited. */
static int wait_path(const char *path, pid_t child)
{
    for (int i = 0; i < 1000; i++) {
        struct stat st;
        if (stat(path, &st) == 0)
            return 0;
        if (child > 0 && waitpid(child, NULL, WNOHANG) == child)
            return -1;
        usleep(10000);
    }
    return -1;
}

/* Wait up to 10 s for our child pid to exit; its exit code, or -1 (killed by a signal: then
 * *sig gets it), or -2 (did not exit: then it is killed with SIGKILL). */
static int wait_exit(pid_t pid, int *sig)
{
    if (sig) *sig = 0;
    for (int i = 0; i < 1000; i++) {
        int st;
        if (waitpid(pid, &st, WNOHANG) == pid) {
            if (WIFEXITED(st)) return WEXITSTATUS(st);
            if (sig && WIFSIGNALED(st)) *sig = WTERMSIG(st);
            return -1;
        }
        usleep(10000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return -2;
}

/* Wait up to 10 s until pid (not our child) no longer exists. 0 if gone. */
static int wait_gone(pid_t pid)
{
    for (int i = 0; i < 1000; i++) {
        if (kill(pid, 0) == -1 && errno == ESRCH)
            return 0;
        usleep(10000);
    }
    return -1;
}

/* Run args to the end (they are expected to refuse and exit); exit code, and the first line of
 * its stderr in msg. */
static int run_refused(char *const args[], const char *tag, char *msg, size_t len)
{
    pid_t pid = start_prog(args, tag);
    int code = wait_exit(pid, NULL);
    char path[256];
    snprintf(path, sizeof path, WORK "/%s.err", tag);
    msg[0] = '\0';
    if (read_file(path, file_buf, sizeof file_buf) > 0) {
        char *nl = strchr(file_buf, '\n');
        if (nl) *nl = '\0';
        size_t m = strlen(file_buf);
        if (m >= len) m = len - 1;   /* keep the start of a long line */
        memcpy(msg, file_buf, m);
        msg[m] = '\0';
    }
    return code;
}

/* ---- the stage, through staged, and the test's own model of it --------------------------- */

static int fd_focus = -1, fd_sim = -1;
static struct cs_plan plans[64];     /* every z move commanded, oldest first */
static int nplans;
static struct { int64_t from; int tile; } xyh[64];   /* every tile change */
static int nxy;
static const double Z_START = -81.0; /* staged starts at tile 0's stack middle, on a step */

static double commanded(const struct cs_plan *p, int64_t t)
{
    struct motion_move m;
    if (motion_move_plan(&m, p->t0_ns, p->z0_um, p->z1_um, p->speed_um_s, p->accel_um_s2)
        != MOTION_OK)
        return NAN;
    return motion_move_z_at(&m, t);
}

/* The model: the newest move commanded at or before t gives z (staged.cmd_delay_ms = 0,
 * backlash 0, drift 0, so true z = commanded z). */
static double model_z(int64_t t)
{
    for (int i = nplans - 1; i >= 0; i--)
        if (t >= plans[i].t0_ns)
            return commanded(&plans[i], t);
    return Z_START;
}

static int model_tile(int64_t t)
{
    for (int i = nxy - 1; i >= 0; i--)
        if (t >= xyh[i].from)
            return xyh[i].tile;
    return 0;
}

static void wait_still(void)
{
    if (nplans > 0)
        sleep_until(plans[nplans - 1].t_end_ns + 5 * MS);
}

static int stage_move(double target, double speed)
{
    wait_still();
    union cs_move_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_target_um = target;
    m.i.speed_um_s = speed;
    int rc = devctl(fd_focus, CS_DCMD_MOVE, &m, sizeof m, NULL);
    if (rc == EOK) plans[nplans++] = m.o;
    return rc;
}

static int stage_sweep(double z0, double z1, double speed, struct cs_plan *plan)
{
    wait_still();
    union cs_sweep_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_start_um = z0;
    m.i.z_end_um = z1;
    m.i.speed_um_s = speed;
    int rc = devctl(fd_focus, CS_DCMD_SWEEP, &m, sizeof m, NULL);
    if (rc == EOK) plans[nplans++] = *plan = m.o;
    return rc;
}

static int stage_xy(int tile)
{
    wait_still();
    union cs_move_xy_msg m;
    memset(&m, 0, sizeof m);
    m.i.tile = tile;
    int rc = devctl(fd_focus, CS_DCMD_MOVE_XY, &m, sizeof m, NULL);
    if (rc == EOK) {
        xyh[nxy].from = m.o.t_arrive_ns;
        xyh[nxy].tile = tile;
        nxy++;
    }
    return rc;
}

/* ---- camd -------------------------------------------------------------------------------- */

static const struct cs_store_header *store;   /* the test's own read-only mapping */
static size_t store_len;

/* devctl to camd with a 1 s deadline. Returns EOK or an error number. */
static int cam_devctl(int fd, int cmd, void *buf, size_t n)
{
    uint64_t deadline = 1000 * MS;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline,
                     NULL) == -1)
        return errno;
    return devctl(fd, cmd, buf, n, NULL);
}

static int get_clock(int fd, struct cs_clock *c)
{
    memset(c, 0, sizeof *c);
    return cam_devctl(fd, CS_DCMD_GET_CLOCK, c, sizeof *c);
}

struct cap {
    int     rc;
    int     client;
    int64_t t_send, t_back;
    struct cs_capture_out o;
};

static struct cap capture(int fd, int client)
{
    struct cap c;
    union cs_capture_msg m;
    memset(&m, 0, sizeof m);
    m.i.client = client;
    c.client = client;
    c.t_send = now_ns();
    c.rc = cam_devctl(fd, CS_DCMD_CAPTURE_LATEST, &m, sizeof m);
    c.t_back = now_ns();
    c.o = m.o;
    return c;
}

/* Capture at the middle of frame k's period, so the newest frame then is k. */
static struct cap capture_mid(int fd, int client, int64_t t0, int64_t k)
{
    sleep_until(t0 + k * T_NS + T_NS / 2);
    return capture(fd, client);
}

static int64_t next_k(int64_t t0)
{
    return frameclock_frame_at(t0, T_NS, now_ns()) + 1;
}

/* Expected log rows of the first camd, one per frame it handed out, in order. */
#define MAXEXP 512
static struct exp_row {
    int64_t k, t_k;
    int client, tile, slot, oos, oos_amb;
    double z;
} exp1[MAXEXP];
static int nexp1;
static int recording;   /* 1 while the first camd serves */

/* Verdicts on handed-out frames, summed over a group of captures. */
struct verdict {
    int n, ts_exact, ts_ok, slot_ok, pix_ok, age_ok, k_ok, staged_ok, oos, edge_slot;
};

/*
 * Judge one frame: its timestamp (t_k + offset + the seed's jitter for k), its slot (the plane
 * of the model's tile nearest the model's z at t_k), its pixels, its age and its number.
 */
static void judge(const struct cap *c, int64_t t0, int64_t offset_ns, int64_t jitter_ns,
                  uint64_t seed, struct verdict *v)
{
    v->n++;
    int64_t k = c->o.frame_no, tk = frameclock_t_k(t0, T_NS, k);
    int64_t want_ts = tk + offset_ns + frameclock_jitter_ns(seed, k, jitter_ns);
    if (c->o.t_frame_ns == want_ts) v->ts_ok++;
    if (c->o.t_frame_ns == tk) v->ts_exact++;

    int tile = model_tile(tk);
    double z = model_z(tk);
    int amb, oos, oos_amb;
    int plane = fx_nearest(tile, z, &amb, &oos, &oos_amb);
    int s = c->o.slot;
    const struct cs_store_frame *f = (s >= 0 && s < FX_SLOTS) ? &store->frames[s] : NULL;
    if (f && f->tile == tile &&
        (f->plane == plane || (amb && f->plane == plane + 1)))
        v->slot_ok++;
    if (f) {
        const uint8_t *px = store_pixels(store, s);
        int same = 1;
        for (int i = 0; i < FW * FH; i++)
            if (px[i] != fill_byte(f->tile, f->plane)) same = 0;
        if (same) v->pix_ok++;
        if (oos && (f->plane == 0 || f->plane == fx[tile].planes - 1)) v->edge_slot++;
    }
    if (oos) v->oos++;
    if (c->o.age_ns >= 0 && c->o.age_ns <= c->t_back - tk) v->age_ok++;
    if (frameclock_frame_at(t0, T_NS, c->t_send) <= k && k <= frameclock_frame_at(t0, T_NS, c->t_back))
        v->k_ok++;

    /* The model against staged's own answer for t_k. */
    union cs_pos_at_msg m;
    memset(&m, 0, sizeof m);
    m.i.t_ns = tk;
    if (devctl(fd_sim, CS_DCMD_POS_AT, &m, sizeof m, NULL) == EOK && m.o.tile == tile &&
        fabs(m.o.true_z_um - z) < 1e-9)
        v->staged_ok++;

    if (recording && nexp1 < MAXEXP)
        exp1[nexp1++] = (struct exp_row){ k, tk, c->client, tile, s, oos, oos_amb, z };
}

static void report(const struct verdict *v, const char *what, int timestamps_exact)
{
    CHECK(v->n > 0 && v->slot_ok == v->n, "%s: %d of %d slots are the plane nearest the "
          "stage's true z at t_k", what, v->slot_ok, v->n);
    CHECK(v->pix_ok == v->n, "%s: %d of %d slots hold that plane's pixels", what, v->pix_ok, v->n);
    CHECK(v->staged_ok == v->n, "%s: the test's stage model agrees with staged's POS_AT at all "
          "%d t_k (%d)", what, v->n, v->staged_ok);
    CHECK(v->ts_ok == v->n, "%s: %d of %d timestamps are t_k + offset + the seed's jitter for k",
          what, v->ts_ok, v->n);
    if (timestamps_exact)
        CHECK(v->ts_exact == v->n, "%s: %d of %d timestamps exactly t0 + k x T (offset and "
              "jitter 0)", what, v->ts_exact, v->n);
    CHECK(v->age_ok == v->n, "%s: %d of %d ages between 0 and (reply time - t_k)", what,
          v->age_ok, v->n);
    CHECK(v->k_ok == v->n, "%s: %d of %d frame numbers were the newest frame while the request "
          "was in flight", what, v->k_ok, v->n);
    CHECK(v->edge_slot == v->oos, "%s: %d frames out of the stack, each given the nearest edge "
          "plane (%d)", what, v->oos, v->edge_slot);
}

/* ---- the tests --------------------------------------------------------------------------- */

static void test_store_mapping(const char *name)
{
    printf("== the frame store, as superd built it\n");
    int fd = shm_open(name, O_RDONLY, 0);
    struct stat st;
    CHECK(fd != -1 && fstat(fd, &st) == 0, "store %s opened read-only", name);
    if (fd == -1) return;
    store_len = (size_t)st.st_size;
    CHECK((st.st_mode & 0777) == 0444, "its mode is 0444: nobody can open it for writing (%03o)",
          (unsigned)(st.st_mode & 0777));
    void *p = mmap(NULL, store_len, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    char err[STORE_ERR_LEN] = "";
    int rc = p == MAP_FAILED ? -99 : store_check(p, store_len, err, sizeof err);
    CHECK(rc == STORE_OK, "store_check accepts it: %s", rc == STORE_OK ? "ok" : err);
    if (rc != STORE_OK) return;
    store = p;
    /* 36,864 bytes of header (rounded to a page) + 16 frames x 32 bytes = 37,376. */
    CHECK(store->frame_count == FX_SLOTS && store->width == FW && store->height == FH &&
          store->tile_count == FX_TILES && store->total_bytes == 36864 + FX_SLOTS * FW * FH,
          "header: %u frames of %ux%u, %u tiles, %llu bytes (expected 16 of 8x4, 4 tiles, "
          "37376)", store->frame_count, store->width, store->height, store->tile_count,
          (unsigned long long)store->total_bytes);
    int ok = 1;
    for (int t = 0; t < FX_TILES; t++) {
        const struct cs_store_tile *e = &store->tiles[t];
        if (!fx[t].listed) {
            if (e->planes != 0) ok = 0;
            continue;
        }
        if (e->first_slot != fx[t].first_slot || e->planes != fx[t].planes) ok = 0;
        for (int pl = 0; pl < fx[t].planes; pl++) {
            const struct cs_store_frame *f = &store->frames[fx[t].first_slot + pl];
            if (f->tile != t || f->plane != pl || f->z_um != fx_z(t, pl)) ok = 0;
            const uint8_t *px = store_pixels(store, fx[t].first_slot + pl);
            for (int i = 0; i < FW * FH; i++)
                if (px[i] != fill_byte(t, pl)) ok = 0;
        }
    }
    CHECK(ok, "tile table, frame table and every slot's pixels as expected (tile 2 not loaded)");
}

static uint64_t store_sum(const void *p, size_t len)
{
    return store_fnv1a(STORE_FNV_START, p, len);
}

/* A copy of the store under another name, broken by how. */
static int make_broken_copy(const char *name, int how)
{
    shm_unlink(name);
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd == -1 || ftruncate(fd, (off_t)store_len) == -1) return -1;
    void *p = mmap(NULL, store_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return -1;
    memcpy(p, store, store_len);
    struct cs_store_header *h = p;
    if (how == 0) h->ready = 0;
    else h->magic ^= 0xff;
    munmap(p, store_len);
    return 0;
}

static void test_basics(int fd, pid_t camd_pid, int64_t *t0)
{
    printf("== GET_CLOCK, PING, refused requests, priority\n");
    int64_t before = now_ns();
    struct cs_clock c;
    int rc = get_clock(fd, &c);
    CHECK(rc == EOK && c.period_ns == T_NS && c.t0_ns > 0 && c.t0_ns < before,
          "GET_CLOCK: %s, t0 %lld ns (%.1f ms ago), T %lld ns (expected 33333333)", ename(rc),
          (long long)c.t0_ns, (double)(before - c.t0_ns) / 1e6, (long long)c.period_ns);
    *t0 = c.t0_ns;

    int64_t t = now_ns();
    rc = cam_devctl(fd, CS_DCMD_PING, NULL, 0);
    CHECK(rc == EOK, "PING: %s in %.3f ms", ename(rc), (double)(now_ns() - t) / 1e6);

    union cs_capture_msg m;
    memset(&m, 0, sizeof m);
    m.i.client = 0;
    rc = cam_devctl(fd, CS_DCMD_CAPTURE_LATEST, &m, sizeof m);
    CHECK(rc == EINVAL, "CAPTURE_LATEST from client 0: %s (expected EINVAL)", ename(rc));
    memset(&m, 0, sizeof m);
    m.i.client = CS_CLIENT_FOCUSD;
    m.i.zero = 5;
    rc = cam_devctl(fd, CS_DCMD_CAPTURE_LATEST, &m, sizeof m);
    CHECK(rc == EINVAL, "CAPTURE_LATEST with padding not 0: %s (expected EINVAL)", ename(rc));
    struct cs_pos pos;
    rc = cam_devctl(fd, CS_DCMD_GET_POS, &pos, sizeof pos);
    CHECK(rc == ENOTTY, "staged's GET_POS sent to camd: %s (expected ENOTTY)", ename(rc));

    struct stat st;
    CHECK(stat(CS_PATH_CAM, &st) == 0 && (st.st_mode & 0777) == 0600,
          "%s is root-only (mode 0600) until secpol is set up", CS_PATH_CAM);

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", (int)camd_pid);
    int pfd = open(path, O_RDONLY);
    procfs_status ts;
    memset(&ts, 0, sizeof ts);
    ts.tid = 1;
    rc = pfd == -1 ? errno : devctl(pfd, DCMD_PROC_TIDSTATUS, &ts, sizeof ts, NULL);
    if (pfd != -1) close(pfd);
    CHECK(rc == EOK && ts.tid == 1 && ts.priority == 10 && ts.real_priority == 10 &&
          ts.policy == SCHED_FIFO,
          "camd's thread 1 at rest: priority %d (base %d), policy %s (expected 10, FIFO)",
          ts.priority, ts.real_priority, ts.policy == SCHED_FIFO ? "FIFO" : "other");
}

/* A sweep through tile 0's stack and beyond both ends, one capture per frame period. */
static void test_sweep(int fd, int64_t t0)
{
    printf("== sweep: -84 -> -78 um at 10 um/s through tile 0's stack (-83 .. -79), one "
           "CAPTURE_LATEST per frame\n");
    int rc = stage_move(-84.0, 0);
    CHECK(rc == EOK, "MOVE to -84 (below the stack): %s", ename(rc));
    wait_still();
    sleep_until(now_ns() + 50 * MS);
    struct cs_plan sw;
    rc = stage_sweep(-84.0, -78.0, 10.0, &sw);
    CHECK(rc == EOK && sw.t_end_ns - sw.t0_ns == 600 * MS,
          "SWEEP -84 -> -78 at 10 um/s, no ramp: %s, %.1f ms (expected 600)", ename(rc),
          (double)(sw.t_end_ns - sw.t0_ns) / 1e6);
    if (rc != EOK) return;

    struct cap caps[64];
    int n = 0;
    int64_t k = next_k(t0);
    while (n < 64) {
        caps[n] = capture_mid(fd, CS_CLIENT_FOCUSD, t0, k++);
        n++;
        if (frameclock_t_k(t0, T_NS, caps[n - 1].o.frame_no) > sw.t_end_ns + 100 * MS)
            break;
    }
    struct verdict v;
    memset(&v, 0, sizeof v);
    int ok_rc = 0, rising = 0, missed_ok = 0;
    printf("    frame  t_k - sweep start  model z    slot  plane z   out of stack\n");
    for (int i = 0; i < n; i++) {
        const struct cap *c = &caps[i];
        if (c->rc != EOK) continue;
        ok_rc++;
        if (i > 0 && c->o.frame_no == caps[i - 1].o.frame_no + 1) rising++;
        if (c->o.missed == 0) missed_ok++;
        judge(c, t0, 0, 0, 0, &v);
        int64_t tk = frameclock_t_k(t0, T_NS, c->o.frame_no);
        double z = model_z(tk);
        int amb, oos, oa;
        fx_nearest(0, z, &amb, &oos, &oa);
        printf("    %5lld  %9.1f ms       %8.4f   %3d   %8.4f  %s\n", (long long)c->o.frame_no,
               (double)(tk - sw.t0_ns) / 1e6, z, c->o.slot, store->frames[c->o.slot].z_um,
               oos ? "yes (camd's log only)" : "no");
    }
    CHECK(ok_rc == n && n >= 20, "%d of %d captures answered EOK (expected at least 20 over "
          "the 0.6 s sweep and 0.1 s after)", ok_rc, n);
    CHECK(rising == n - 1, "frame numbers rise by exactly 1 per period: %d of %d steps", rising,
          n - 1);
    CHECK(missed_ok == n, "missed count 0 on every one (first frame on this connection, then "
          "one per period): %d of %d", missed_ok, n);
    report(&v, "sweep", 1);
    CHECK(v.oos >= 3 && n - v.oos >= 10, "%d frames had the true z outside the stack (below "
          "-83 at the start, above -79 at the end), %d inside it", v.oos, n - v.oos);
}

static void test_missed(int fd_a, int64_t t0)
{
    printf("== missed frames, per connection\n");
    struct verdict v;
    memset(&v, 0, sizeof v);
    int64_t k = next_k(t0);
    struct cap a1 = capture_mid(fd_a, CS_CLIENT_FOCUSD, t0, k);
    struct cap a2 = capture_mid(fd_a, CS_CLIENT_FOCUSD, t0, k + 6);
    judge(&a1, t0, 0, 0, 0, &v);
    judge(&a2, t0, 0, 0, 0, &v);
    CHECK(a1.rc == EOK && a2.rc == EOK && a2.o.frame_no == a1.o.frame_no + 6 &&
          a2.o.missed == 5,
          "after a pause of 6 periods: frame %lld then %lld, missed %lld (expected +6, 5 missed)",
          (long long)a1.o.frame_no, (long long)a2.o.frame_no, (long long)a2.o.missed);

    /* Two requests in one period: the same frame, 0 missed. */
    struct cap a3 = capture_mid(fd_a, CS_CLIENT_FOCUSD, t0, k + 7);
    struct cap a4 = capture(fd_a, CS_CLIENT_FOCUSD);
    judge(&a3, t0, 0, 0, 0, &v);
    judge(&a4, t0, 0, 0, 0, &v);
    CHECK(a3.rc == EOK && a4.rc == EOK && a4.o.frame_no == a3.o.frame_no && a4.o.missed == 0,
          "two requests in one period: frames %lld and %lld, second missed %lld (expected the "
          "same frame, 0)", (long long)a3.o.frame_no, (long long)a4.o.frame_no,
          (long long)a4.o.missed);

    /* A second connection (as inspectd) asks in between; A's count is its own. */
    int fd_b = open(CS_PATH_CAM, O_RDWR);
    CHECK(fd_b != -1, "a second connection to %s opened", CS_PATH_CAM);
    struct cap b[4];
    k = next_k(t0);
    struct cap a5 = capture_mid(fd_a, CS_CLIENT_FOCUSD, t0, k);
    for (int i = 0; i < 3; i++)
        b[i] = capture_mid(fd_b, CS_CLIENT_INSPECTD, t0, k + 1 + i);
    struct cap a6 = capture_mid(fd_a, CS_CLIENT_FOCUSD, t0, k + 5);
    b[3] = capture_mid(fd_b, CS_CLIENT_INSPECTD, t0, k + 8);
    judge(&a5, t0, 0, 0, 0, &v);
    for (int i = 0; i < 3; i++) judge(&b[i], t0, 0, 0, 0, &v);
    judge(&a6, t0, 0, 0, 0, &v);
    judge(&b[3], t0, 0, 0, 0, &v);
    CHECK(b[0].rc == EOK && b[0].o.missed == 0 && b[1].o.missed == 0 && b[2].o.missed == 0,
          "connection B: first frame missed %lld, then %lld, %lld (expected 0, 0, 0)",
          (long long)b[0].o.missed, (long long)b[1].o.missed, (long long)b[2].o.missed);
    CHECK(a6.rc == EOK && a6.o.frame_no == a5.o.frame_no + 5 && a6.o.missed == 4,
          "connection A, with B's 3 requests in between: frame %lld then %lld, missed %lld "
          "(expected +5, 4: B's requests do not reset A's count)", (long long)a5.o.frame_no,
          (long long)a6.o.frame_no, (long long)a6.o.missed);
    CHECK(b[3].rc == EOK && b[3].o.frame_no == b[2].o.frame_no + 5 && b[3].o.missed == 4,
          "connection B, with A's request in between: frame %lld then %lld, missed %lld "
          "(expected +5, 4)", (long long)b[2].o.frame_no, (long long)b[3].o.frame_no,
          (long long)b[3].o.missed);
    report(&v, "missed-frame captures", 1);
    close(fd_b);
}

static void test_tiles(int fd, int64_t t0)
{
    printf("== other tiles: a tile not in the store, USAF/11\n");
    struct verdict v;
    memset(&v, 0, sizeof v);
    /* To tile 1 (stack -60 .. -59) with the stage still at -78: below its stack, so its lowest
     * plane (slot 9), out of stack. */
    int rc = stage_xy(1);
    CHECK(rc == EOK, "MOVE_XY to tile 1: %s", ename(rc));
    int64_t k = next_k(t0) + 1;
    struct cap c1 = capture_mid(fd, CS_CLIENT_FOCUSD, t0, k);
    judge(&c1, t0, 0, 0, 0, &v);
    CHECK(c1.rc == EOK && c1.o.slot == 9, "tile 1 at z -78: slot %d (expected 9: the lowest "
          "plane, -60.0, as the nearest edge)", c1.o.slot);
    rc = stage_move(-59.5, 0);
    wait_still();
    struct cap c2 = capture_mid(fd, CS_CLIENT_FOCUSD, t0, next_k(t0) + 1);
    judge(&c2, t0, 0, 0, 0, &v);
    CHECK(rc == EOK && c2.rc == EOK && c2.o.slot == 10, "tile 1 at z -59.5: slot %d (expected "
          "10: plane 1, -59.5)", c2.o.slot);

    /* Tile 2 is not in the store. */
    rc = stage_xy(2);
    struct cap c3 = capture_mid(fd, CS_CLIENT_FOCUSD, t0, next_k(t0) + 1);
    CHECK(rc == EOK && c3.rc == ENODATA, "tile 2 (not in stacks.conf): CAPTURE_LATEST %s "
          "(expected ENODATA)", ename(c3.rc));

    /* USAF/11 (planes 56, 58.5, 61, 63.5): at -59.5, below, so slot 12; then at 61.2, plane 2,
     * slot 14 (61.2 is 0.2 from 61.0 and 2.3 from 63.5). */
    rc = stage_xy(3);
    struct cap c4 = capture_mid(fd, CS_CLIENT_FOCUSD, t0, next_k(t0) + 1);
    judge(&c4, t0, 0, 0, 0, &v);
    CHECK(rc == EOK && c4.rc == EOK && c4.o.slot == 12, "USAF/11 at z -59.5: slot %d "
          "(expected 12, its lowest plane)", c4.o.slot);
    rc = stage_move(61.2, 0);
    wait_still();
    struct cap c5 = capture_mid(fd, CS_CLIENT_FOCUSD, t0, next_k(t0) + 1);
    judge(&c5, t0, 0, 0, 0, &v);
    CHECK(rc == EOK && c5.rc == EOK && c5.o.slot == 14, "USAF/11 at z 61.2: slot %d (expected "
          "14: plane 2, 61.0)", c5.o.slot);
    report(&v, "tile captures", 1);
}

/* camd's own log, written when it was stopped: every frame it handed out, in order. */
static void test_log(const char *path, int64_t t0)
{
    printf("== camd's log: %s\n", path);
    long n = read_file(path, file_buf, sizeof file_buf);
    CHECK(n > 0, "the file exists (%ld bytes)", n);
    if (n <= 0) return;
    CHECK(strncmp(file_buf, "# stamp: 1\n# format: camd-frame\n# writer: camd\n", 47) == 0,
          "starts with the stamp, format camd-frame, writer camd");
    const char *cols = "clock_t0_ns,frame_no,client,t_expose_ns,true_z_um,tile,plane_z_um,"
                       "out_of_stack\n";
    char *p = strstr(file_buf, cols);
    CHECK(p != NULL, "column line");
    if (!p) return;
    char *end = file_buf + n;
    CHECK(n >= 11 && strcmp(end - 11, "# pings: 7\n") == 0,
          "ends with the ping counter's value: # pings: 7");
    p += strlen(cols);
    int rows = 0, match = 0, oos_rows = 0, clients_ok = 0;
    while (p < end && *p != '#') {
        long long ct0, k, tex;
        char client[16];
        double tz, pz;
        int tile, oos;
        if (sscanf(p, "%lld,%lld,%15[^,],%lld,%lf,%d,%lf,%d", &ct0, &k, client, &tex, &tz,
                   &tile, &pz, &oos) != 8)
            break;
        if (rows < nexp1) {
            const struct exp_row *e = &exp1[rows];
            int want_client = strcmp(client, "focusd") == 0 ? CS_CLIENT_FOCUSD :
                              strcmp(client, "inspectd") == 0 ? CS_CLIENT_INSPECTD : 0;
            if (want_client == e->client) clients_ok++;
            if (ct0 == t0 && k == e->k && tex == e->t_k && tile == e->tile &&
                fabs(tz - e->z) < 1e-5 && pz == store->frames[e->slot].z_um &&
                (oos == e->oos || e->oos_amb) && want_client == e->client)
                match++;
        }
        if (oos) oos_rows++;
        rows++;
        p = strchr(p, '\n');
        if (!p) break;
        p++;
    }
    CHECK(rows == nexp1 && match == nexp1, "%d rows, one per frame handed out (%d); %d match "
          "the frame number, t_k, the model's true z and tile, the plane's z and the "
          "out-of-stack flag", rows, nexp1, match);
    CHECK(clients_ok == nexp1, "client column: focusd or inspectd as each request said (%d of "
          "%d)", clients_ok, nexp1);
    CHECK(oos_rows > 0, "%d rows flag out_of_stack = 1 (the flag is in this log, and in no "
          "reply)", oos_rows);
}

static void test_jitter(int fd, int64_t t0, uint64_t seed)
{
    printf("== timestamps with camd.ts_offset_ms = 10, camd.ts_jitter_ms = 2 (seed %llu)\n",
           (unsigned long long)seed);
    struct verdict v;
    memset(&v, 0, sizeof v);
    int in_range = 0, n = 0;
    int64_t lo = INT64_MAX, hi = INT64_MIN, sum = 0;
    int64_t k = next_k(t0);
    for (int i = 0; i < 60; i++) {
        struct cap c = capture_mid(fd, CS_CLIENT_FOCUSD, t0, k + i);
        if (c.rc != EOK) continue;
        n++;
        judge(&c, t0, 10 * MS, 2 * MS, seed, &v);
        int64_t j = c.o.t_frame_ns - frameclock_t_k(t0, T_NS, c.o.frame_no) - 10 * MS;
        if (j >= -2 * MS && j <= 2 * MS) in_range++;
        if (j < lo) lo = j;
        if (j > hi) hi = j;
        sum += j;
    }
    double mean_ms = n ? (double)sum / n / 1e6 : 0;
    CHECK(n == 60 && in_range == n, "%d of %d timestamps within t_k + 10 ms +- 2 ms", in_range, n);
    /* 60 even draws over +-2 ms: the spread is almost surely above 2 ms, and the mean's standard
     * error is 2 / sqrt(3 x 60) = 0.15 ms, so 0.75 ms is 5 of those. */
    CHECK(hi - lo > 2 * MS && fabs(mean_ms) < 0.75, "jitter seen: from %.3f to %.3f ms, mean "
          "%.3f ms", (double)lo / 1e6, (double)hi / 1e6, mean_ms);
    report(&v, "jitter captures", 0);

    /* Two connections asking in the same period get the same frame and the same timestamp. */
    int fd2 = open(CS_PATH_CAM, O_RDWR);
    k = next_k(t0);
    struct cap a = capture_mid(fd, CS_CLIENT_FOCUSD, t0, k);
    struct cap b = capture(fd2, CS_CLIENT_INSPECTD);
    CHECK(a.rc == EOK && b.rc == EOK && a.o.frame_no == b.o.frame_no &&
          a.o.t_frame_ns == b.o.t_frame_ns,
          "two clients, one frame (%lld, %lld): the same timestamp (%lld, %lld)",
          (long long)a.o.frame_no, (long long)b.o.frame_no, (long long)a.o.t_frame_ns,
          (long long)b.o.t_frame_ns);
    close(fd2);
}

/* ---- priority inheritance: camd, and staged behind it, run at the caller's priority ------ */

struct hog { unsigned cpu; int64_t until; int64_t started; int pinned; };

/* Busy on one CPU until h->until, doing nothing useful, at the priority it was started with. */
static void *hog_fn(void *arg)
{
    struct hog *h = arg;
    unsigned mask = 1u << h->cpu;
    h->pinned = ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) != -1;
    h->started = now_ns();
    while (now_ns() < h->until) {}
    return NULL;
}

struct prio_call { int fd; int64_t at; struct cap c; };

static void *prio_client_fn(void *arg)
{
    struct prio_call *p = arg;
    sleep_until(p->at);
    p->c = capture(p->fd, CS_CLIENT_FOCUSD);
    return NULL;
}

/* Wakes at p->at and notes when it actually got to run. */
struct observer { int64_t at, ran; };

static void *observer_fn(void *arg)
{
    struct observer *o = arg;
    sleep_until(o->at);
    o->ran = now_ns();
    return NULL;
}

static int start_fifo_thread(pthread_t *t, int prio, void *(*fn)(void *), void *arg)
{
    pthread_attr_t a;
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    pthread_attr_init(&a);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_FIFO);
    pthread_attr_setschedparam(&a, &sp);
    int rc = pthread_create(t, &a, fn, arg);
    pthread_attr_destroy(&a);
    return rc;
}

/*
 * Every CPU is kept busy for 400 ms by a thread at priority 30, above camd's and staged's own
 * 10, so nothing below 30 can run then. 100 ms in, a client at priority 50 sends
 * CAPTURE_LATEST, and an observer thread at 20 asks to run. If camd runs at its caller's
 * priority, and staged at camd's while answering its POS_AT, the client is served at once:
 * both are lifted to 50, above the busy threads. The observer shows the load was real: it can
 * only run once the busy threads stop, about 300 ms late.
 * The client and the observer are created first: once the busy threads run, this thread
 * (priority 10) cannot run until they stop.
 */
static void test_inheritance(int fd)
{
    unsigned ncpu = _syspage_ptr->num_cpu;
    if (ncpu > 8) ncpu = 8;
    printf("== priority inheritance: every CPU (%u) busy at priority 30 for 400 ms; at 100 ms a "
           "request from priority 50, and an observer at 20 asks to run\n", ncpu);
    int64_t start = now_ns();
    struct hog hogs[8];
    pthread_t ht[8], ct, ot;
    struct prio_call call = { fd, start + 100 * MS, { 0 } };
    struct observer obs = { start + 100 * MS, 0 };
    int crc = start_fifo_thread(&ct, 50, prio_client_fn, &call);
    int orc = start_fifo_thread(&ot, 20, observer_fn, &obs);
    unsigned started = 0;
    for (unsigned i = 0; i < ncpu; i++) {
        hogs[i] = (struct hog){ i, start + 400 * MS, 0, 0 };
        if (start_fifo_thread(&ht[i], 30, hog_fn, &hogs[i]) == 0) started++;
    }
    if (crc == 0) pthread_join(ct, NULL);
    if (orc == 0) pthread_join(ot, NULL);
    for (unsigned i = 0; i < started; i++) pthread_join(ht[i], NULL);
    int load_ok = crc == 0 && orc == 0 && started == ncpu;
    for (unsigned i = 0; i < started; i++)
        if (!hogs[i].pinned || hogs[i].started == 0 || hogs[i].started > call.c.t_send)
            load_ok = 0;
    int64_t wait = call.c.t_back - call.c.t_send, late = obs.ran - obs.at;
    CHECK(load_ok && late > 200 * MS, "the load was in place: %u busy threads pinned and "
          "running before the request; the observer at 20 ran %.1f ms late (expected about "
          "300)", started, (double)late / 1e6);
    CHECK(load_ok && call.c.rc == EOK && wait < 20 * MS, "client at 50: %s after %.3f ms, "
          "while nothing below 30 could run (expected at once: camd and staged, base 10, "
          "lifted to 50)", ename(call.c.rc), (double)wait / 1e6);
}

/* Fill camd's log array and one more: the extra row is counted, not kept, and reported. */
static int64_t fill_log(int fd, long capacity)
{
    long ok = 0;
    for (long i = 0; i <= capacity; i++)
        if (capture(fd, CS_CLIENT_INSPECTD).rc == EOK) ok++;
    return ok;
}

/* Count the data rows (lines not starting with '#', after the column line) of a CSV. */
static long count_rows(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    long rows = -1;   /* the column line is not a row */
    while (fgets(line, sizeof line, f))
        if (line[0] != '#') rows++;
    fclose(f);
    return rows;
}

/* ---- main -------------------------------------------------------------------------------- */

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("TEST camd: the frame store, superd's loader and camd\n");
    struct stat st;
    if (stat(CS_PATH_FOCUS, &st) == 0 || stat(CS_PATH_CAM, &st) == 0) {
        printf("FAIL: %s or %s already exists; is another staged or camd running?\n",
               CS_PATH_FOCUS, CS_PATH_CAM);
        return 1;
    }
    if (system("rm -rf " WORK " && mkdir -p " WORK "/frames " WORK "/log " WORK "/log2 "
               WORK "/log3 " WORK "/log4 " WORK "/log5") != 0 || make_fixture() != 0) {
        printf("FAIL: cannot write %s\n", WORK);
        return 1;
    }
    shm_unlink(STORE);
    shm_unlink(NOTREADY);
    shm_unlink(BADMAGIC);
    /* The stand-in for superd's ping counter: 8 bytes holding 7. */
    shm_unlink(PING_SHM);
    int sfd = shm_open(PING_SHM, O_RDWR | O_CREAT, 0600);
    uint64_t *pings = MAP_FAILED;
    if (sfd != -1 && ftruncate(sfd, sizeof *pings) == 0)
        pings = mmap(NULL, sizeof *pings, PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
    if (pings == MAP_FAILED) {
        printf("FAIL: cannot make the ping counter %s\n", PING_SHM);
        return 1;
    }
    *pings = 7;

    write_file(WORK "/main.conf",
               "# test_camd: staged with no ramp, backlash, drift or delays; camd with no "
               "offset or jitter\n"
               "run.base_seed = 1\nrun.repeat = 0\n"
               "staged.speed_um_s = 100\nstaged.accel_um_s2 = 0\nstaged.backlash_um = 0\n"
               "staged.drift_um_s = 0\nstaged.cmd_delay_ms = 0\nstaged.xy_delay_ms = 0\n"
               "camd.fps = 30\ncamd.ts_offset_ms = 0\ncamd.ts_jitter_ms = 0\n");
    write_file(WORK "/jitter.conf",
               "# test_camd: the moderate timing setting's camd knobs\n"
               "run.base_seed = 1000\nrun.repeat = 1\n"
               "camd.fps = 30\ncamd.ts_offset_ms = 10\ncamd.ts_jitter_ms = 2\n");

    /* ---- refusals before anything runs ---- */
    printf("== refusals\n");
    char msg[512];
    write_file(WORK "/bad-camd.conf", "run.base_seed = 1\nrun.repeat = 0\ncamd.fsp = 30\n");
    write_file(WORK "/bad-superd.conf", "run.base_seed = 1\nrun.repeat = 0\nsuperd.bogus = 1\n");
    write_file(WORK "/bad-stacks.conf", "tile_example\nzea/9\n");
    {
        char *a[] = { "./bin/camd", "-c", WORK "/bad-camd.conf", "-s", STORE, NULL };
        int code = run_refused(a, "bad-camd", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "camd.fsp"), "camd, misspelt key: exit %d, message: %s",
              code, msg);
    }
    {
        char *a[] = { "./bin/camd", "-c", WORK "/main.conf", "-s", "/cs-test-no-store", NULL };
        int code = run_refused(a, "no-store", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "shm_open"), "camd, no store: exit %d, message: %s",
              code, msg);
    }
    {
        char *a[] = { "./bin/superd", "-c", WORK "/bad-superd.conf", "-f", WORK "/frames", "-l",
                      WORK "/stacks.conf", "-s", STORE, NULL };
        int code = run_refused(a, "bad-superd", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "superd.bogus"), "superd, unknown key: exit %d, "
              "message: %s", code, msg);
    }
    {
        char *a[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", WORK "/frames", "-l",
                      WORK "/bad-stacks.conf", "-s", STORE, NULL };
        int code = run_refused(a, "bad-stacks", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "zea/9"), "superd, unknown stack in stacks.conf: exit "
              "%d, message: %s", code, msg);
        CHECK(shm_open(STORE, O_RDONLY, 0) == -1, "no store was left behind");
    }

    /* ---- staged, then superd (which builds the store and starts camd) ---- */
    char *sa[] = { "./bin/staged", "-c", WORK "/main.conf", "-f", WORK "/frames", NULL };
    pid_t staged = start_prog(sa, "staged");
    if (wait_path(CS_PATH_FOCUS_SIM, staged) != 0) {
        read_file(WORK "/staged.err", file_buf, sizeof file_buf);
        printf("FAIL: staged did not start: %s\n", file_buf);
        return 1;
    }
    fd_focus = open(CS_PATH_FOCUS, O_RDWR);
    fd_sim = open(CS_PATH_FOCUS_SIM, O_RDWR);

    printf("== superd builds the store and starts camd\n");
    char *da[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", WORK "/frames", "-l",
                   WORK "/stacks.conf", "-s", STORE, "-x", "./bin/camd", "-o", WORK "/log",
                   "-r", RUNINFO, "-p", PING_SHM, "-n", NULL };
    pid_t superd = start_prog(da, "superd");
    if (wait_path(CS_PATH_CAM, superd) != 0) {
        read_file(WORK "/superd.err", file_buf, sizeof file_buf);
        printf("FAIL: camd did not appear: %s\n", file_buf);
        kill(staged, SIGKILL);
        return 1;
    }
    read_file(WORK "/superd.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    char *sp = strstr(file_buf, "started camd");
    pid_t camd1 = 0;
    if (sp && (sp = strstr(sp, "pid ")) != NULL) camd1 = (pid_t)atoi(sp + 4);
    CHECK(strstr(file_buf, "frame store " STORE " built: 16 frames of 8x4") != NULL && camd1 > 0,
          "superd built the store (16 frames) and started camd, pid %d", (int)camd1);

    test_store_mapping(STORE);
    if (!store) {
        kill(superd, SIGTERM);
        kill(staged, SIGKILL);
        return 1;
    }
    uint64_t sum0 = store_sum(store, store_len);

    /* camd refuses a store that is not ready, or not a store. */
    if (make_broken_copy(NOTREADY, 0) == 0 && make_broken_copy(BADMAGIC, 1) == 0) {
        char *a[] = { "./bin/camd", "-c", WORK "/main.conf", "-s", NOTREADY, NULL };
        int code = run_refused(a, "notready", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "ready flag"), "camd, a store whose ready flag is 0: "
              "exit %d, message: %s", code, msg);
        char *b[] = { "./bin/camd", "-c", WORK "/main.conf", "-s", BADMAGIC, NULL };
        code = run_refused(b, "badmagic", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "not a frame store"), "camd, a wrong magic number: "
              "exit %d, message: %s", code, msg);
    } else {
        CHECK(0, "could not make the broken copies of the store");
    }
    shm_unlink(NOTREADY);
    shm_unlink(BADMAGIC);

    int fd_a = open(CS_PATH_CAM, O_RDWR);
    CHECK(fd_a != -1, "opened %s", CS_PATH_CAM);
    int64_t t0_1 = 0;
    test_basics(fd_a, camd1, &t0_1);
    recording = 1;
    test_sweep(fd_a, t0_1);
    test_missed(fd_a, t0_1);
    test_tiles(fd_a, t0_1);
    recording = 0;

    /* ---- stop the first camd: it writes its log ---- */
    printf("== stopping camd 1 (SIGTERM): it writes its log as its last act\n");
    kill(camd1, SIGTERM);
    CHECK(wait_gone(camd1) == 0, "camd 1 stopped");
    read_file(WORK "/superd.out", file_buf, sizeof file_buf);
    char want[96];
    snprintf(want, sizeof want, "camd (pid %d) exited with code 0", (int)camd1);
    CHECK(strstr(file_buf, want) != NULL, "superd saw: %s", want);
    struct cap gone = capture(fd_a, CS_CLIENT_FOCUSD);
    CHECK(gone.rc == ESRCH || gone.rc == EBADF, "a request on the old connection: %s "
          "(expected ESRCH or EBADF, server gone)", ename(gone.rc));
    close(fd_a);
    char logpath[256];
    snprintf(logpath, sizeof logpath, WORK "/log/camd-frame-%lld.csv", (long long)t0_1);
    test_log(logpath, t0_1);

    /* ---- camd 2: with jitter, started by hand; then killed ---- */
    printf("== camd 2, started by hand on the same store, with jitter; then killed\n");
    char *c2a[] = { "./bin/camd", "-c", WORK "/jitter.conf", "-s", STORE, "-o", WORK "/log2",
                    "-r", RUNINFO, "-p", PING_SHM, NULL };
    pid_t camd2 = start_prog(c2a, "camd2");
    if (wait_path(CS_PATH_CAM, camd2) != 0) {
        CHECK(0, "camd 2 did not start");
    } else {
        int fd_c = open(CS_PATH_CAM, O_RDWR);
        struct cs_clock c;
        int rc = get_clock(fd_c, &c);
        CHECK(rc == EOK && c.t0_ns > t0_1, "GET_CLOCK: a new t0, %.1f ms after camd 1's",
              (double)(c.t0_ns - t0_1) / 1e6);
        test_jitter(fd_c, c.t0_ns, 1001);
        kill(camd2, SIGKILL);
        int sig = 0;
        int code = wait_exit(camd2, &sig);
        CHECK(code == -1 && sig == SIGKILL, "camd 2 killed with SIGKILL (signal %d)", sig);
        struct cap g = capture(fd_c, CS_CLIENT_FOCUSD);
        CHECK(g.rc == ESRCH || g.rc == EBADF, "a request on its connection: %s (expected ESRCH "
              "or EBADF)", ename(g.rc));
        close(fd_c);
        CHECK(system("test -z \"$(ls " WORK "/log2)\"") == 0, "a killed camd writes no log "
              "(%s/log2 is empty)", WORK);
    }

    /* ---- the store after the kill, and camd 3 on it ---- */
    printf("== after the kill: the store is intact, and a new camd uses it\n");
    char err[STORE_ERR_LEN] = "";
    int rc = store_check(store, store_len, err, sizeof err);
    CHECK(rc == STORE_OK && store_sum(store, store_len) == sum0, "the test's mapping: "
          "store_check %s, every byte as before (FNV-1a %016llx)", rc == STORE_OK ? "ok" : err,
          (unsigned long long)sum0);
    int sfd2 = shm_open(STORE, O_RDONLY, 0);
    void *again = sfd2 == -1 ? MAP_FAILED : mmap(NULL, store_len, PROT_READ, MAP_SHARED, sfd2, 0);
    if (sfd2 != -1) close(sfd2);
    CHECK(again != MAP_FAILED && store_check(again, store_len, NULL, 0) == STORE_OK &&
          store_sum(again, store_len) == sum0, "mapped again by name: ready, and every byte as "
          "before");
    if (again != MAP_FAILED) munmap(again, store_len);

    char *c3a[] = { "./bin/camd", "-c", WORK "/main.conf", "-s", STORE, "-o", WORK "/log3",
                    "-r", RUNINFO, "-p", PING_SHM, NULL };
    pid_t camd3 = start_prog(c3a, "camd3");
    if (wait_path(CS_PATH_CAM, camd3) != 0) {
        CHECK(0, "camd 3 did not start");
    } else {
        int fd_d = open(CS_PATH_CAM, O_RDWR);
        struct cs_clock c;
        rc = get_clock(fd_d, &c);
        CHECK(rc == EOK && c.t0_ns > t0_1, "camd 3: GET_CLOCK %s, a new t0", ename(rc));
        struct verdict v;
        memset(&v, 0, sizeof v);
        struct cap c1 = capture_mid(fd_d, CS_CLIENT_FOCUSD, c.t0_ns, next_k(c.t0_ns));
        judge(&c1, c.t0_ns, 0, 0, 0, &v);
        CHECK(c1.rc == EOK && c1.o.slot == 14 && c1.o.missed == 0 &&
              c1.o.t_frame_ns == frameclock_t_k(c.t0_ns, T_NS, c1.o.frame_no),
              "camd 3: frame %lld, slot %d (expected 14: USAF/11 at 61.2), missed %lld, "
              "timestamp exactly t_k", (long long)c1.o.frame_no, c1.o.slot,
              (long long)c1.o.missed);
        report(&v, "camd 3", 1);
        test_inheritance(fd_d);

        printf("== camd 3's log array filled, and one more\n");
        read_file(WORK "/camd3.out", file_buf, sizeof file_buf);
        char *cp = strstr(file_buf, "log capacity ");
        long capacity = cp ? atol(cp + strlen("log capacity ")) : 0;
        int64_t t = now_ns();
        int64_t got = capacity > 0 ? fill_log(fd_d, capacity) : 0;
        CHECK(capacity > 0 && got == capacity + 1, "%lld CAPTURE_LATEST answered (capacity %ld "
              "rows, plus 1) in %.1f s", (long long)got, capacity, (double)(now_ns() - t) / 1e9);
        close(fd_d);
        kill(camd3, SIGTERM);
        int code = wait_exit(camd3, NULL);
        read_file(WORK "/camd3.out", file_buf, sizeof file_buf);
        printf("%s", file_buf);
        snprintf(logpath, sizeof logpath, WORK "/log3/camd-frame-%lld.csv", (long long)c.t0_ns);
        long rows = count_rows(logpath);
        CHECK(code == 0 && rows == capacity, "camd 3 stopped (exit %d) and wrote its own new "
              "file, %s, with %ld rows (the capacity, %ld)", code, logpath, rows, capacity);
        char dropped[256];
        snprintf(dropped, sizeof dropped, WORK "/log3/fault-log-camd-%lld.csv",
                 (long long)c.t0_ns);
        long n = read_file(dropped, file_buf, sizeof file_buf);
        char *row = n > 0 ? strstr(file_buf, "t_ns,process,event,scan_pos,detail,value\n") : NULL;
        long long t_drop = 0, val = 0;
        int ok = row && sscanf(row + 41, "%lld,camd,log_rows_dropped,,,%lld", &t_drop, &val) == 2;
        /* camd 3 handed out 1 frame, then 1 under load, then capacity + 1: so 3 rows more than
         * the array holds. Its own stop line gives the count it handed out. */
        long handed = -1;
        read_file(WORK "/camd3.out", file_buf, sizeof file_buf);
        char *hp = strstr(file_buf, "camd: stopped; ");
        if (hp) handed = atol(hp + strlen("camd: stopped; "));
        CHECK(ok && handed == capacity + 3 && val == handed - capacity,
              "fault-log-camd-<t0>.csv has one log_rows_dropped row with value %lld (expected "
              "%ld: %ld handed out, %ld kept)", val, handed - capacity, handed, capacity);
    }

    /* ---- superd stops; a second superd reuses the store; a changed list rebuilds it ---- */
    printf("== superd: stop, reuse, rebuild\n");
    kill(superd, SIGTERM);
    int code = wait_exit(superd, NULL);
    read_file(WORK "/superd.out", file_buf, sizeof file_buf);
    CHECK(code == 0 && strstr(file_buf, "left in place"), "superd stopped: exit %d, store left "
          "in place", code);
    char *ra[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", WORK "/frames", "-l",
                   WORK "/stacks.conf", "-s", STORE, "-x", "./bin/camd", "-o", WORK "/log4",
                   "-r", RUNINFO, "-p", PING_SHM, "-n", NULL };
    pid_t superd2 = start_prog(ra, "superd2");
    if (wait_path(CS_PATH_CAM, superd2) == 0) {
        int fd_e = open(CS_PATH_CAM, O_RDWR);
        struct cs_clock c;
        get_clock(fd_e, &c);
        struct cap c1 = capture_mid(fd_e, CS_CLIENT_FOCUSD, c.t0_ns, next_k(c.t0_ns));
        CHECK(c1.rc == EOK && c1.o.slot == 14, "camd under the second superd: slot %d "
              "(expected 14)", c1.o.slot);
        close(fd_e);
    }
    kill(superd2, SIGTERM);
    code = wait_exit(superd2, NULL);
    read_file(WORK "/superd2.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    CHECK(code == 0 && strstr(file_buf, "reused") != NULL && store_sum(store, store_len) == sum0,
          "second superd: reused the store, stopped camd (exit %d)", code);
    write_file(WORK "/stacks-usaf.conf", "USAF/11\n");
    char *ba[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", WORK "/frames", "-l",
                   WORK "/stacks-usaf.conf", "-s", STORE, "-x", "./bin/camd", "-o", WORK "/log5",
                   "-r", RUNINFO, "-p", PING_SHM, "-n", NULL };
    pid_t superd3 = start_prog(ba, "superd3");
    wait_path(CS_PATH_CAM, superd3);
    kill(superd3, SIGTERM);
    code = wait_exit(superd3, NULL);
    read_file(WORK "/superd3.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    CHECK(code == 0 && strstr(file_buf, "was built from other files") != NULL &&
          strstr(file_buf, "built: 4 frames") != NULL,
          "third superd, stacks.conf listing only USAF/11: a new store of 4 frames (exit %d)",
          code);
    CHECK(store_sum(store, store_len) == sum0, "the test's mapping of the old store is "
          "untouched by the rebuild");

    close(fd_focus);
    close(fd_sim);
    kill(staged, SIGTERM);
    wait_exit(staged, NULL);
    shm_unlink(STORE);
    shm_unlink(PING_SHM);
    printf("test_camd: %d passed, %d failed\n", passed, failed);
    return failed == 0 && passed > 0 ? 0 : 1;
}
