/*
 * tests/qnx/test_staged.c: starts staged in the QNX guest and sends it every command.
 * Run by `make qnx-test`, from the guest folder qnx/qnx-test.sh copies into: there it finds
 * ./bin/staged, ./tests/fixtures/tiles/index.txt (8 made-up tiles, numbered as in
 * tests/fixtures/README.md) and ./tests/fixtures/run-info.txt (made up). It writes its own
 * config files and staged's logs under ./staged-test/, emptied first.
 *
 * Needs root (staged registers /dev paths) and no other staged running.
 *
 * Main run (staged.cmd_delay_ms = 50, drift 0, backlash 6.9, speed 10, accel 100, step 0.05,
 * xy delay 300 ms). Expected values are worked out by hand in the comments, from the
 * trapezoid formulas in tests/test_motion.c: with v = 10 and a = 100, speeding up takes 0.1 s
 * and 0.5 um, and so does slowing down.
 *
 * Exit code 0 if every check passed.
 *
 * QNX calls, besides staged's own (see src/staged/staged.c):
 *   devctl(fd, cmd, &buf, size, NULL)   d/devctl.html: send one command; EOK or an error.
 *   TimerTimeout()  t/timertimeout.html: a deadline on the next blocking kernel call.
 *   open("/proc/<pid>/ctl"), devctl(DCMD_PROC_TIDSTATUS)  read a thread's priority and policy.
 *   shm_open(), ftruncate(), mmap()  make the stand-in ping counter.
 *   fork(), execv(), kill(), waitpid()  start and stop staged.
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
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/motion/motion.h"

#define MS INT64_C(1000000)
#define S  INT64_C(1000000000)
#define WORK "staged-test"
#define PING_SHM "/cs-test-staged-pings"
#define DELAY (50 * MS)       /* staged.cmd_delay_ms in the main run */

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

static int near(double a, double b) { return fabs(a - b) < 1e-9; }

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
    case EOK: return "EOK";      case EBUSY: return "EBUSY";   case EINVAL: return "EINVAL";
    case ERANGE: return "ERANGE"; case ENOTTY: return "ENOTTY"; case EINTR: return "EINTR";
    case ETIMEDOUT: return "ETIMEDOUT"; case EACCES: return "EACCES"; default: return "other";
    }
}

static int write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(text, f);
    return fclose(f);
}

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

/* ---- starting and stopping staged ------------------------------------------------------- */

/* Start ./bin/staged with the given config (and the log options if logdir); stdout and
 * stderr go to WORK/<tag>.out and WORK/<tag>.err. Returns the pid, or -1. */
static pid_t start_staged(const char *conf, const char *logdir, const char *tag)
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
        if (logdir) {
            char *args[] = { "./bin/staged", "-c", (char *)conf, "-f", "tests/fixtures/tiles",
                             "-o", (char *)logdir, "-r", "tests/fixtures/run-info.txt",
                             "-p", PING_SHM, NULL };
            execv(args[0], args);
        } else {
            char *args[] = { "./bin/staged", "-c", (char *)conf, "-f", "tests/fixtures/tiles",
                             NULL };
            execv(args[0], args);
        }
        _exit(127);
    }
    return pid;
}

/* Wait for /dev/focus to appear (staged registered it). 0 if it did, -1 if staged exited or
 * 5 s passed. */
static int wait_ready(pid_t pid)
{
    for (int i = 0; i < 500; i++) {
        struct stat st;
        if (stat(CS_PATH_FOCUS, &st) == 0 && stat(CS_PATH_FOCUS_SIM, &st) == 0)
            return 0;
        if (waitpid(pid, NULL, WNOHANG) == pid)
            return -1;
        usleep(10000);
    }
    return -1;
}

/* Wait up to 5 s for pid to exit; its exit code, or -1 (killed, or did not exit: then it is
 * killed with SIGKILL). */
static int wait_exit(pid_t pid)
{
    for (int i = 0; i < 500; i++) {
        int st;
        if (waitpid(pid, &st, WNOHANG) == pid)
            return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return -1;
}

/* ---- commands ------------------------------------------------------------------------- */

static int fd_focus = -1, fd_sim = -1;

static int cmd_move(double target, double speed, struct cs_plan *plan)
{
    union cs_move_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_target_um = target;
    m.i.speed_um_s = speed;
    int rc = devctl(fd_focus, CS_DCMD_MOVE, &m, sizeof m, NULL);
    if (rc == EOK) *plan = m.o;
    return rc;
}

static int cmd_sweep(double z0, double z1, double speed, struct cs_plan *plan)
{
    union cs_sweep_msg m;
    memset(&m, 0, sizeof m);
    m.i.z_start_um = z0;
    m.i.z_end_um = z1;
    m.i.speed_um_s = speed;
    int rc = devctl(fd_focus, CS_DCMD_SWEEP, &m, sizeof m, NULL);
    if (rc == EOK) *plan = m.o;
    return rc;
}

static int cmd_get_pos(struct cs_pos *p)
{
    memset(p, 0, sizeof *p);
    return devctl(fd_focus, CS_DCMD_GET_POS, p, sizeof *p, NULL);
}

static int cmd_move_xy(int fd, int tile, struct cs_move_xy_out *out)
{
    union cs_move_xy_msg m;
    memset(&m, 0, sizeof m);
    m.i.tile = tile;
    int rc = devctl(fd, CS_DCMD_MOVE_XY, &m, sizeof m, NULL);
    if (rc == EOK) *out = m.o;
    return rc;
}

static int cmd_pos_at(int fd, int64_t t, struct cs_pos_at_out *out)
{
    union cs_pos_at_msg m;
    memset(&m, 0, sizeof m);
    m.i.t_ns = t;
    int rc = devctl(fd, CS_DCMD_POS_AT, &m, sizeof m, NULL);
    if (rc == EOK) *out = m.o;
    return rc;
}

/* True z at t from /dev/focus_sim; NAN if refused. */
static double true_at(int64_t t)
{
    struct cs_pos_at_out o;
    return cmd_pos_at(fd_sim, t, &o) == EOK ? o.true_z_um : NAN;
}
static int tile_at(int64_t t)
{
    struct cs_pos_at_out o;
    return cmd_pos_at(fd_sim, t, &o) == EOK ? o.tile : -99;
}

/* The plan's commanded z at t, worked out the way a controller would: lib/motion from the
 * plan's fields alone. */
static double commanded(const struct cs_plan *p, int64_t t)
{
    struct motion_move m;
    if (motion_move_plan(&m, p->t0_ns, p->z0_um, p->z1_um, p->speed_um_s, p->accel_um_s2)
        != MOTION_OK)
        return NAN;
    return motion_move_z_at(&m, t);
}

static void check_plan(const struct cs_plan *p, double z0, double z1, double speed,
                       double accel, int64_t duration, const char *what)
{
    CHECK(near(p->z0_um, z0) && near(p->z1_um, z1) && near(p->speed_um_s, speed) &&
          near(p->accel_um_s2, accel) && p->t_end_ns - p->t0_ns == duration,
          "%s: plan z %.4f -> %.4f, speed %g, accel %g, %.3f ms (expected %.4f -> %.4f, %g, "
          "%g, %.3f ms)", what, p->z0_um, p->z1_um, p->speed_um_s, p->accel_um_s2,
          (double)(p->t_end_ns - p->t0_ns) / 1e6, z0, z1, speed, accel, (double)duration / 1e6);
    /* lib/motion, given only the plan's fields, finds the same end time. */
    struct motion_move m;
    CHECK(motion_move_plan(&m, p->t0_ns, p->z0_um, p->z1_um, p->speed_um_s, p->accel_um_s2)
          == MOTION_OK && m.t_end_ns == p->t_end_ns,
          "%s: the plan's fields rebuild its end time with lib/motion", what);
}

/* ---- the XY move in a second thread ---------------------------------------------------- */

struct xy_call {
    int tile, rc;
    int64_t t_send, t_back;
    struct cs_move_xy_out out;
};

static void *xy_thread(void *arg)
{
    struct xy_call *c = arg;
    c->t_send = now_ns();
    c->rc = cmd_move_xy(fd_focus, c->tile, &c->out);
    c->t_back = now_ns();
    return NULL;
}

/* ---- the tests ------------------------------------------------------------------------- */

static void test_paths_and_start(pid_t pid)
{
    printf("== start position, paths, priority\n");
    struct cs_pos p;
    int rc = cmd_get_pos(&p);
    /* Tile 0 of the fixture is (-4000, 800), planes -83.1 and -82.6: middle -82.85, which is
     * -1657 whole steps of 0.05. */
    CHECK(rc == EOK && p.tile == 0 && near(p.z_reported_um, -82.85) && near(p.step_um, 0.05),
          "GET_POS at start: %s, tile %d, reported z %.4f, step %g (expected tile 0, -82.85, "
          "0.05)", ename(rc), p.tile, p.z_reported_um, p.step_um);
    struct cs_pos_at_out o;
    union cs_move_msg mm;
    memset(&mm, 0, sizeof mm);
    rc = cmd_pos_at(fd_focus, now_ns(), &o);
    CHECK(rc == ENOTTY, "POS_AT on /dev/focus refused: %s (expected ENOTTY)", ename(rc));
    rc = devctl(fd_sim, CS_DCMD_MOVE, &mm, sizeof mm, NULL);
    CHECK(rc == ENOTTY, "MOVE on /dev/focus_sim refused: %s (expected ENOTTY)", ename(rc));
    rc = cmd_pos_at(fd_sim, now_ns() + S, &o);
    CHECK(rc == ERANGE, "POS_AT 1 s in the future refused: %s (expected ERANGE)", ename(rc));

    struct stat st;
    CHECK(stat(CS_PATH_FOCUS, &st) == 0 && (st.st_mode & 0777) == 0600 &&
          stat(CS_PATH_FOCUS_SIM, &st) == 0 && (st.st_mode & 0777) == 0600,
          "both paths are root-only (mode 0600) until secpol is set up");

    /* staged's receiving thread (thread 1) at rest: SCHED_FIFO, priority 10. */
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", (int)pid);
    int fd = open(path, O_RDONLY);
    procfs_status ts;
    memset(&ts, 0, sizeof ts);
    ts.tid = 1;
    rc = fd == -1 ? errno : devctl(fd, DCMD_PROC_TIDSTATUS, &ts, sizeof ts, NULL);
    if (fd != -1) close(fd);
    CHECK(rc == EOK && ts.tid == 1 && ts.priority == 10 && ts.real_priority == 10 &&
          ts.policy == SCHED_FIFO,
          "staged's thread 1 at rest: priority %d (base %d), policy %s (expected 10, FIFO)",
          ts.priority, ts.real_priority, ts.policy == SCHED_FIFO ? "FIFO" : "other");
}

/* Take-up down, up to the sweep's start, the sweep, then a reversal down. */
static void test_moves(void)
{
    struct cs_plan p1, p2, p3, p4, pb;
    int rc;

    printf("== MOVE 1: take-up down, -82.85 -> -97 (14.15 um)\n");
    /* 0.1 s up to speed + (14.15 - 1.0) / 10 = 1.315 s cruise + 0.1 s down = 1.515 s. */
    rc = cmd_move(-97.0, 0, &p1);
    CHECK(rc == EOK, "MOVE -97 at speed 0 (= the stage's 10): %s", ename(rc));
    check_plan(&p1, -82.85, -97.0, 10.0, 100.0, 1515 * MS, "MOVE 1");
    rc = cmd_move(-90.0, 0, &pb);
    CHECK(rc == EBUSY, "a second MOVE before the end: %s (expected EBUSY)", ename(rc));
    rc = cmd_sweep(-97.0, -90.0, 0, &pb);
    CHECK(rc == EBUSY, "SWEEP before the end: %s (expected EBUSY)", ename(rc));
    rc = cmd_move(-90.0, 10.5, &pb);
    CHECK(rc == EBUSY || rc == EINVAL, "MOVE above top speed (or busy): %s", ename(rc));
    sleep_until(p1.t_end_ns + DELAY + 20 * MS);
    rc = cmd_move(-90.0, 10.5, &pb);
    CHECK(rc == EINVAL, "MOVE at 10.5 um/s, above the top speed 10: %s (expected EINVAL)",
          ename(rc));
    rc = cmd_move(NAN, 0, &pb);
    CHECK(rc == EINVAL, "MOVE to NaN: %s (expected EINVAL)", ename(rc));
    rc = cmd_move(200000.0, 0, &pb);
    CHECK(rc == EINVAL, "MOVE to 200000 um: %s (expected EINVAL)", ename(rc));

    /* True z going down: the stage hangs backlash (6.9) above the command, starting from
     * -82.85, and the true motion runs 50 ms late. t = T1 + delay + tau, commanded at tau:
     *   tau 0.03 s before the delay (t = T1 + 30 ms): not moving, -82.85.
     *   tau 0.5: s = 0.5 + 10 * 0.4 = 4.5, c = -87.35, c + 6.9 = -80.45 > -82.85: -82.85.
     *   tau 1.0: s = 0.5 + 10 * 0.9 = 9.5, c = -92.35, c + 6.9 = -85.45.
     *   end: -97 + 6.9 = -90.1. */
    int64_t T1 = p1.t0_ns;
    double z;
    z = true_at(T1 + 30 * MS);
    CHECK(near(z, -82.85), "true z at T1 + 30 ms (inside the command delay): %.6f "
          "(expected -82.85)", z);
    z = true_at(T1 + DELAY + 500 * MS);
    CHECK(near(z, -82.85), "true z at T1 + delay + 0.5 s (command still in the backlash gap): "
          "%.6f (expected -82.85)", z);
    z = true_at(T1 + DELAY + 1000 * MS);
    CHECK(near(z, -85.45), "true z at T1 + delay + 1.0 s: %.6f (expected -85.45)", z);
    z = true_at(p1.t_end_ns + DELAY);
    CHECK(near(z, -90.1), "true z after MOVE 1: %.6f (expected -97 + 6.9 = -90.1)", z);
    struct cs_pos pos;
    rc = cmd_get_pos(&pos);
    CHECK(rc == EOK && near(pos.z_reported_um, -97.0), "reported z after MOVE 1: %.6f "
          "(expected -97.0; the controller does not see the backlash)", pos.z_reported_um);

    printf("== MOVE 2: up to the sweep start, -97 -> -88 (9 um, more than the backlash)\n");
    /* 0.1 + (9 - 1) / 10 + 0.1 = 1.0 s. Going up, true z = max(-90.1, commanded):
     *   tau 0.5: s = 0.5 + 10 * 0.4 = 4.5, c = -92.5: still -90.1 (taking up the backlash).
     *   tau 0.9: s = 0.5 + 10 * 0.8 = 8.5, c = -88.5: -88.5 (backlash taken up).
     *   end: -88.0. */
    rc = cmd_move(-88.0, 10.0, &p2);
    CHECK(rc == EOK, "MOVE -88: %s", ename(rc));
    check_plan(&p2, -97.0, -88.0, 10.0, 100.0, 1000 * MS, "MOVE 2");
    sleep_until(p2.t_end_ns + DELAY + 20 * MS);
    z = true_at(p2.t0_ns + DELAY + 500 * MS);
    CHECK(near(z, -90.1), "true z at T2 + delay + 0.5 s: %.6f (expected -90.1)", z);
    z = true_at(p2.t0_ns + DELAY + 900 * MS);
    CHECK(near(z, -88.5), "true z at T2 + delay + 0.9 s: %.6f (expected -88.5)", z);
    z = true_at(p2.t_end_ns + DELAY);
    CHECK(near(z, -88.0), "true z after MOVE 2: %.6f (expected -88.0)", z);

    printf("== SWEEP: -88 -> -78 (10 um)\n");
    rc = cmd_sweep(-87.0, -78.0, 0, &pb);
    CHECK(rc == EINVAL, "SWEEP from -87 while the stage is at -88: %s (expected EINVAL)",
          ename(rc));
    /* 0.1 + (10 - 1) / 10 + 0.1 = 1.1 s. */
    rc = cmd_sweep(-88.0, -78.0, 10.0, &p3);
    CHECK(rc == EOK, "SWEEP -88 -> -78: %s", ename(rc));
    check_plan(&p3, -88.0, -78.0, 10.0, 100.0, 1100 * MS, "SWEEP");
    /* Reported z during the sweep: the plan's commanded z at the reply's time, rounded to a
     * whole step of 0.05 (a controller can work this out; checked at 5 points). */
    int ok_rep = 1, ok_step = 1, n = 0;
    for (int64_t t = p3.t0_ns + 150 * MS; t < p3.t_end_ns; t += 200 * MS, n++) {
        sleep_until(t);
        rc = cmd_get_pos(&pos);
        double want = round(commanded(&p3, pos.t_ns) / 0.05) * 0.05;
        double steps = pos.z_reported_um / 0.05;
        printf("    GET_POS at T3 + %6.1f ms: reported %.4f, commanded %.6f\n",
               (double)(pos.t_ns - p3.t0_ns) / 1e6, pos.z_reported_um,
               commanded(&p3, pos.t_ns));
        if (rc != EOK || !near(pos.z_reported_um, want)) ok_rep = 0;
        if (fabs(steps - round(steps)) > 1e-6) ok_step = 0;
    }
    CHECK(ok_rep && n == 5, "reported z = commanded z rounded to a whole step, at %d points", n);
    CHECK(ok_step, "every reported z is a whole number of 0.05 um steps");
    sleep_until(p3.t_end_ns + DELAY + 20 * MS);
    /* True z lags the commanded path by the 50 ms command delay. At tau 0.55 s commanded
     * z = -88 + 0.5 + 10 * 0.45 = -83.0; true z at T3 + 0.55 s is the commanded z of
     * tau 0.50: -88 + 0.5 + 10 * 0.4 = -83.5, and true z at T3 + 0.60 s is -83.0. */
    double c55 = commanded(&p3, p3.t0_ns + 550 * MS);
    CHECK(near(c55, -83.0), "commanded z at T3 + 0.55 s: %.6f (expected -83.0)", c55);
    z = true_at(p3.t0_ns + 550 * MS);
    CHECK(near(z, -83.5), "true z at T3 + 0.55 s: %.6f (expected -83.5: 50 ms behind)", z);
    z = true_at(p3.t0_ns + 600 * MS);
    CHECK(near(z, -83.0), "true z at T3 + 0.60 s: %.6f (expected -83.0)", z);
    z = true_at(p3.t0_ns + 30 * MS);
    CHECK(near(z, -88.0), "true z at T3 + 30 ms: %.6f (expected -88.0: not moving yet)", z);
    z = true_at(p3.t_end_ns);
    double c_end = commanded(&p3, p3.t_end_ns - DELAY);
    CHECK(near(z, c_end) && z < -78.0, "true z at the planned end: %.6f (expected the commanded "
          "z 50 ms earlier, %.6f)", z, c_end);

    printf("== MOVE 4: reversal, -78 -> -88 (10 um down)\n");
    /* 1.1 s. Going down from true -78: true = min(-78, c + 6.9); end -88 + 6.9 = -81.1.
     * At tau 0.3: s = 0.5 + 10 * 0.2 = 2.5, c = -80.5, c + 6.9 = -73.6 > -78: still -78. */
    rc = cmd_move(-88.0, 0, &p4);
    CHECK(rc == EOK, "MOVE -88: %s", ename(rc));
    check_plan(&p4, -78.0, -88.0, 10.0, 100.0, 1100 * MS, "MOVE 4");
    sleep_until(p4.t_end_ns + DELAY + 20 * MS);
    z = true_at(p4.t0_ns + DELAY + 300 * MS);
    CHECK(near(z, -78.0), "true z at T4 + delay + 0.3 s: %.6f (expected -78.0: in the backlash "
          "gap)", z);
    z = true_at(p4.t_end_ns + DELAY);
    rc = cmd_get_pos(&pos);
    CHECK(near(z, -81.1) && near(pos.z_reported_um, -88.0), "after the reversal: true %.6f, "
          "reported %.6f (expected -81.1 and -88.0: 6.9 um of backlash)", z, pos.z_reported_um);

    /* Five moves since start (start, 1, 2, sweep, 4): lib/motion keeps 4, so a time before
     * MOVE 1 can no longer be answered. */
    struct cs_pos_at_out o;
    rc = cmd_pos_at(fd_sim, T1 - 10 * MS, &o);
    CHECK(rc == ERANGE, "POS_AT from before the 4 kept moves: %s (expected ERANGE)", ename(rc));
}

static void test_move_xy(void)
{
    printf("== MOVE_XY\n");
    struct cs_move_xy_out out;
    int rc = cmd_move_xy(fd_focus, 8, &out);
    CHECK(rc == EINVAL, "MOVE_XY to tile 8 (the fixture has 0..7): %s (expected EINVAL)",
          ename(rc));
    rc = cmd_move_xy(fd_focus, -1, &out);
    CHECK(rc == EINVAL, "MOVE_XY to tile -1: %s (expected EINVAL)", ename(rc));
    rc = cmd_move_xy(fd_focus, 0, &out);
    CHECK(rc == EOK && out.t_arrive_ns == out.t_cmd_ns && out.tile == 0,
          "MOVE_XY to the current tile 0: %s, no delay (%lld ns)", ename(rc),
          (long long)(out.t_arrive_ns - out.t_cmd_ns));

    /* To tile 3 in a second thread; meanwhile staged must keep answering others. */
    struct xy_call c = { .tile = 3 };
    pthread_t th;
    pthread_create(&th, NULL, xy_thread, &c);
    usleep(50000);
    struct cs_pos pos;
    int64_t t = now_ns();
    rc = cmd_get_pos(&pos);
    int64_t dt = now_ns() - t;
    CHECK(rc == EOK && pos.tile == 0 && dt < 20 * MS, "GET_POS during the XY move: %s in "
          "%.2f ms, tile %d (expected an answer at once, still tile 0)", ename(rc),
          (double)dt / 1e6, pos.tile);
    struct cs_plan pb;
    rc = cmd_move(-87.0, 0, &pb);
    CHECK(rc == EBUSY, "MOVE during the XY move: %s (expected EBUSY)", ename(rc));
    rc = cmd_move_xy(fd_focus, 5, &out);
    CHECK(rc == EBUSY, "MOVE_XY during the XY move: %s (expected EBUSY)", ename(rc));
    pthread_join(th, NULL);
    double waited = (double)(c.t_back - c.t_send) / 1e6;
    CHECK(c.rc == EOK && c.out.tile == 3 && c.out.t_arrive_ns - c.out.t_cmd_ns == 300 * MS &&
          waited >= 299.0 && waited < 400.0 && c.t_back >= c.out.t_arrive_ns,
          "MOVE_XY to tile 3: %s, answered after %.2f ms, arrival = command + %.3f ms "
          "(expected 300 ms)", ename(c.rc), waited,
          (double)(c.out.t_arrive_ns - c.out.t_cmd_ns) / 1e6);
    int before = tile_at(c.out.t_arrive_ns - 1), after = tile_at(c.out.t_arrive_ns);
    rc = cmd_get_pos(&pos);
    CHECK(before == 0 && after == 3 && pos.tile == 3, "POS_AT 1 ns before arrival: tile %d, at "
          "arrival: tile %d; GET_POS now: tile %d (expected 0, 3, 3)", before, after, pos.tile);
    double z = true_at(c.out.t_arrive_ns);
    CHECK(near(z, -81.1), "true z after the XY move: %.6f (expected -81.1: z does not change)", z);

    /* A client that gives up while staged holds its MOVE_XY: TimerTimeout() of 50 ms. */
    uint64_t deadline = 50 * MS;
    t = now_ns();
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline, NULL);
    rc = cmd_move_xy(fd_focus, 6, &out);
    dt = now_ns() - t;
    CHECK(rc == EINTR && dt < 100 * MS, "MOVE_XY to tile 6 with a 50 ms deadline: %s after "
          "%.2f ms (expected EINTR at about 50 ms)", ename(rc), (double)dt / 1e6);
    usleep(300000);
    rc = cmd_get_pos(&pos);
    CHECK(rc == EOK && pos.tile == 6, "after its delay the stage is on tile %d anyway "
          "(expected 6)", pos.tile);
}

/* Second run: no ramp, drift from the seed, no command delay. */
static void test_no_ramp_and_drift(void)
{
    printf("== no ramp (staged.accel_um_s2 = 0) and seeded drift (0.01 um/s, seed 1002)\n");
    struct cs_plan p;
    int rc = cmd_move(-81.85, 0, &p);
    /* From -82.85 up 1 um at a constant 10 um/s: 1 / 10 = 0.1 s, accel 0 in the plan. */
    CHECK(rc == EOK, "MOVE -81.85: %s", ename(rc));
    check_plan(&p, -82.85, -81.85, 10.0, 0.0, 100 * MS, "no-ramp MOVE");
    /* Half way: 0.05 s at 10 um/s = 0.5 um, a straight line: -82.35 (with drift added). */
    usleep(300000);
    double c = commanded(&p, p.t0_ns + 50 * MS);
    CHECK(near(c, -82.35), "commanded z half way: %.6f (expected -82.35)", c);

    /* Drift at rest: true z changes by rate * time. The rate, drawn from seed 1002 by
     * lib/motion (pinned by hand in tests/test_motion.c for another seed). */
    struct motion_params mp;
    motion_params_default(&mp);
    mp.drift_um_s = 0.01;
    mp.drift_seed = 1002;
    double rate = motion_drift_rate(&mp);
    int64_t ta = p.t_end_ns + 10 * MS, tb = ta + 1 * S;
    sleep_until(tb + 10 * MS);
    double za = true_at(ta), zb = true_at(tb);
    CHECK(fabs((zb - za) - rate) < 1e-9 && rate != 0.0, "true z over 1 s at rest moved %.10f "
          "um (expected the seed's rate x 1 s = %.10f)", zb - za, rate);
    /* And at the move's end the true z is the target plus the drift so far. */
    struct cs_pos pos;
    cmd_get_pos(&pos);
    CHECK(near(pos.z_reported_um, -81.85), "reported z %.6f (expected -81.85: drift is not "
          "reported)", pos.z_reported_um);
}

/* ---- the log ----------------------------------------------------------------------------- */

static char file_buf[65536];

static void test_log(void)
{
    printf("== staged-move.csv, written when staged was stopped\n");
    long n = read_file(WORK "/log/staged-move.csv", file_buf, sizeof file_buf);
    CHECK(n > 0, "the file exists (%ld bytes)", n);
    if (n <= 0)
        return;
    printf("%s", file_buf);
    CHECK(strncmp(file_buf, "# stamp: 1\n# format: staged-move\n# writer: staged\n", 50) == 0,
          "starts with the stamp");
    CHECK(strstr(file_buf, "\n# seed: 1\n") != NULL, "seed 1 (run.base_seed 1 + run.repeat 0)");
    CHECK(strstr(file_buf, "\nt0_ns,kind,tile,z_target_um,true_z_end_um\n") != NULL,
          "column line");
    const char *closing = "\n# pings: 7\n";
    size_t len = strlen(file_buf), clen = strlen(closing);
    CHECK(len > clen && strcmp(file_buf + len - clen, closing) == 0,
          "ends with the ping counter's value: # pings: 7");

    /* The rows, in order: every accepted move command, refused ones not logged. */
    const char *want[] = {
        ",move,0,-97.000000,-90.100000\n",
        ",move,0,-88.000000,-88.000000\n",
        ",sweep,0,-78.000000,-78.000000\n",
        ",move,0,-88.000000,-81.100000\n",
        ",move_xy,0,,\n",
        ",move_xy,3,,\n",
        ",move_xy,6,,\n",
    };
    const char *p = strstr(file_buf, "true_z_end_um\n");
    int rows_ok = p != NULL, rows = 0;
    if (p) p += strlen("true_z_end_um\n");
    for (size_t i = 0; rows_ok && i < sizeof want / sizeof want[0]; i++) {
        const char *nl = strchr(p, '\n');
        const char *comma = strchr(p, ',');
        if (!nl || !comma || comma > nl || strncmp(comma, want[i], strlen(want[i])) != 0) {
            rows_ok = 0;
            break;
        }
        rows++;
        p = nl + 1;
    }
    CHECK(rows_ok && strncmp(p, "# pings:", 8) == 0, "7 rows, in order, with the expected "
          "kind, tile, target and true end z (%d matched)", rows);
}

/* The log array holds 13,000 rows. The no-ramp run has logged 1 (its MOVE); 13,000 instant
 * MOVE_XY commands to the current tile make 13,001: 1 must be dropped and reported. */
static void test_log_full(void)
{
    printf("== log full: 13000 more commands\n");
    struct cs_move_xy_out out;
    int ok = 1;
    for (int i = 0; i < 13000; i++)
        if (cmd_move_xy(fd_focus, 0, &out) != EOK)
            ok = 0;
    CHECK(ok, "13000 MOVE_XY to the current tile accepted");
}

static void test_log_full_files(void)
{
    FILE *f = fopen(WORK "/log2/staged-move.csv", "r");
    long rows = 0;
    char line[256];
    while (f && fgets(line, sizeof line, f))
        if (line[0] != '#' && strncmp(line, "t0_ns,", 6) != 0)
            rows++;
    if (f) fclose(f);
    CHECK(rows == 13000, "staged-move.csv holds %ld rows (expected 13000, the array's size)",
          rows);
    long n = read_file(WORK "/log2/fault-log-staged.csv", file_buf, sizeof file_buf);
    CHECK(n > 0 && strstr(file_buf, "\nt_ns,process,event,scan_pos,detail,value\n") &&
          strstr(file_buf, ",staged,log_rows_dropped,,,1\n# pings: 7\n"),
          "fault-log-staged.csv has one log_rows_dropped row with value 1");
    if (n > 0) {
        const char *p = strstr(file_buf, "t_ns,process");
        printf("    %s", p ? p : file_buf);
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("TEST staged: every command on /dev/focus and /dev/focus_sim\n");
    struct stat st;
    if (stat(CS_PATH_FOCUS, &st) == 0) {
        printf("FAIL: %s already exists; is another staged running?\n", CS_PATH_FOCUS);
        return 1;
    }
    if (system("rm -rf " WORK " && mkdir -p " WORK "/log " WORK "/log2") != 0) {
        printf("FAIL: cannot make %s\n", WORK);
        return 1;
    }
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

    /* ---- config refusals ---- */
    printf("== config: unknown keys are refused\n");
    const char *bad[][2] = {
        { "bad-key", "run.base_seed = 1\nrun.repeat = 0\nstaged.sped_um_s = 10\n" },
        { "bad-run", "run.base_seed = 1\nrun.repeat = 0\nrun.extra = 1\n" },
        { "bad-value", "run.base_seed = 1\nrun.repeat = 0\nstaged.accel_um_s2 = -1\n" },
    };
    for (size_t i = 0; i < 3; i++) {
        char conf[128], errf[128];
        snprintf(conf, sizeof conf, WORK "/%s.conf", bad[i][0]);
        snprintf(errf, sizeof errf, WORK "/%s.err", bad[i][0]);
        write_file(conf, bad[i][1]);
        pid_t pid = start_staged(conf, NULL, bad[i][0]);
        int code = wait_exit(pid);
        read_file(errf, file_buf, sizeof file_buf);
        const char *key = i == 0 ? "staged.sped_um_s" : i == 1 ? "run.extra" : "staged.*";
        CHECK(code == 1 && strstr(file_buf, key) != NULL && stat(CS_PATH_FOCUS, &st) != 0,
              "%s: exit %d, message: %s", bad[i][0], code, strtok(file_buf, "\n"));
    }

    /* ---- main run ---- */
    write_file(WORK "/main.conf",
               "# test_staged main run\n"
               "run.base_seed = 1\nrun.repeat = 0\n"
               "staged.speed_um_s = 10\nstaged.accel_um_s2 = 100\nstaged.step_um = 0.05\n"
               "staged.backlash_um = 6.9\nstaged.drift_um_s = 0\nstaged.cmd_delay_ms = 50\n"
               "staged.xy_delay_ms = 300\n");
    pid_t pid = start_staged(WORK "/main.conf", WORK "/log", "main");
    if (wait_ready(pid) != 0) {
        read_file(WORK "/main.err", file_buf, sizeof file_buf);
        printf("FAIL: staged did not start: %s\n", file_buf);
        return 1;
    }
    fd_focus = open(CS_PATH_FOCUS, O_RDWR);
    fd_sim = open(CS_PATH_FOCUS_SIM, O_RDWR);
    CHECK(fd_focus != -1 && fd_sim != -1, "opened %s and %s", CS_PATH_FOCUS, CS_PATH_FOCUS_SIM);
    if (fd_focus == -1 || fd_sim == -1) {
        kill(pid, SIGKILL);
        return 1;
    }
    test_paths_and_start(pid);
    test_moves();
    test_move_xy();
    close(fd_focus);
    close(fd_sim);
    kill(pid, SIGTERM);
    int code = wait_exit(pid);
    read_file(WORK "/main.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    CHECK(code == 0 && stat(CS_PATH_FOCUS, &st) != 0, "staged stopped on SIGTERM: exit %d, "
          "paths gone", code);
    test_log();

    /* ---- second run: no ramp, seeded drift ---- */
    write_file(WORK "/noramp.conf",
               "run.base_seed = 1000\nrun.repeat = 2\n"
               "staged.accel_um_s2 = 0\nstaged.drift_um_s = 0.01\n");
    pid = start_staged(WORK "/noramp.conf", WORK "/log2", "noramp");
    if (wait_ready(pid) != 0) {
        printf("FAIL: staged (no ramp) did not start\n");
        return 1;
    }
    fd_focus = open(CS_PATH_FOCUS, O_RDWR);
    fd_sim = open(CS_PATH_FOCUS_SIM, O_RDWR);
    test_no_ramp_and_drift();
    test_log_full();
    close(fd_focus);
    close(fd_sim);
    kill(pid, SIGTERM);
    code = wait_exit(pid);
    read_file(WORK "/noramp.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    CHECK(code == 0, "staged (no ramp) stopped on SIGTERM: exit %d", code);
    test_log_full_files();

    shm_unlink(PING_SHM);
    printf("test_staged: %d passed, %d failed\n", passed, failed);
    return failed == 0 && passed > 0 ? 0 : 1;
}
