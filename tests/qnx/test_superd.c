/*
 * tests/qnx/test_superd.c: superd's supervision, camd's FAULT, csctl, and scand's progress-file
 * refusals, in the QNX guest (task 13). Run by `make qnx-test`, from the guest folder
 * qnx/qnx-test.sh copies into ($GUEST_WORK_DIR/qnx). There it finds ./bin/staged,
 * ./bin/superd, ./bin/camd, ./bin/csctl, ./bin/scand and ./tests/fixtures/run-info.txt (made
 * up). It needs the real frames at ../frames (`make deploy-frames`), from which it copies ONE
 * blood tile (lib/tiles' tile 0: 9 frames) into its own frames folder, ./superd-test/frames/,
 * so it can change a frame file's time without touching the deployed frames. Everything it
 * writes is under ./superd-test/, emptied first; its store and counters have their own names.
 * Needs root and no other staged, camd, superd or focusd running.
 *
 * What it checks (agents/tasks/13-scand-superd.md, "Build"):
 *   - superd refuses -o without -r, and a log folder that already holds fault-log-superd.csv;
 *   - superd runs at priority 60, SCHED_FIFO; it creates the counters, starts camd, and pings
 *     it every 500 ms (the count grows by about 2 a second);
 *   - WAIT_CAMERA_OK is answered EOK, only after a ping sent after it arrived; a bad request
 *     gets EINVAL;
 *   - camd killed by hand (SIGKILL): superd starts a new one at once (restarts 1), and the
 *     next WAIT_CAMERA_OK is answered by the new camd;
 *   - csctl fault hang N before / crash / hang N holding, armed for any tile and fired on this
 *     test's own capture as client focusd: hang before: the next capture times out (send
 *     blocked) and superd kills and restarts camd after a missed ping; crash: the capture held
 *     fails at once (server gone) and superd restarts camd; hang holding: the capture stays
 *     blocked past its own 100 ms deadline until superd kills camd (about the ping interval
 *     plus the 2 s ping deadline), then fails. Each camd writes its fault_start row first;
 *   - a FAULT with an unknown kind gets EINVAL; csctl refuses a hang of 0 s;
 *   - csctl status shows superd's counters;
 *   - superd stops on SIGTERM (exit 0) and writes fault-log-superd.csv with every event, the
 *     totals, and a closing ping count equal to the counter;
 *   - the store: a second superd reuses it; -F rebuilds it; a frame file with a new
 *     modification time rebuilds it (m11 review);
 *   - scand refuses a progress file of another scan, and writes no progress file when it
 *     cannot reach focusd (its "already complete" message is checked by make scan-test).
 * The 20-tile scans with each fault (the task's "Done when") are `make scan-test`
 * (tests/qnx/scan_faults.c), which takes about ten minutes.
 *
 * Exit code 0 if every check passed.
 *
 * QNX calls, besides those of the programs it starts (see their sources):
 *   name_open(CS_SUPERD_NAME, 0), MsgSend()  send WAIT_CAMERA_OK as scand does.
 *   open("/dev/cam0"), TimerTimeout(), devctl()  captures with a deadline, as focusd sends.
 *   shm_open(O_RDONLY), mmap(PROT_READ)  read superd's counters.
 *   open("/proc/<pid>/ctl"), devctl(DCMD_PROC_TIDSTATUS)  read a thread's priority and policy.
 *   fork(), execv(), kill(), waitpid(), utime()  start and stop programs; change a file's time.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include "clearsweep.h"
#include "../../lib/tiles/tiles.h"

#define MS INT64_C(1000000)
#define S  INT64_C(1000000000)
#define WORK "superd-test"
#define REAL_FRAMES "../frames"
#define STORE "/cs-test-superd-frames"
#define PINGS "/cs-test-superd-pings"
#define RUNINFO "tests/fixtures/run-info.txt"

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

static int write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(text, f);
    return fclose(f);
}

static char file_buf[1 << 20];

static long read_file(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return (long)n;
}

static int count_of(const char *text, const char *needle)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, needle)) != NULL; p += strlen(needle))
        n++;
    return n;
}

/* ---- starting and stopping programs (as tests/qnx/test_focusd.c) --------------------------- */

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

/* Wait up to 10 s for path to appear; -1 if not, or if child (when > 0) exited first. */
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

/* Wait up to 15 s for our child to exit: its exit code, -1 if killed by a signal, -2 if it
 * did not exit (then it is killed). */
static int wait_exit(pid_t pid)
{
    for (int i = 0; i < 1500; i++) {
        int st;
        if (waitpid(pid, &st, WNOHANG) == pid)
            return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return -2;
}

/* Run a program to the end; its exit code, with its first output line (stdout, else stderr)
 * in msg. */
static int run_prog(char *const args[], const char *tag, char *msg, size_t len)
{
    pid_t pid = start_prog(args, tag);
    int code = wait_exit(pid);
    char path[256];
    msg[0] = '\0';
    for (int k = 0; k < 2 && !msg[0]; k++) {
        snprintf(path, sizeof path, WORK "/%s.%s", tag, k == 0 ? "err" : "out");
        if (read_file(path, file_buf, sizeof file_buf) > 0) {
            size_t m = strlen(file_buf);
            if (m >= len) m = len - 1;
            memcpy(msg, file_buf, m);
            msg[m] = '\0';
        }
    }
    return code;
}

/* Thread 1's priority and policy in process pid. 0 on success. */
static int thread_prio(pid_t pid, int *prio, int *policy)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd == -1)
        return -1;
    procfs_status ts;
    memset(&ts, 0, sizeof ts);
    ts.tid = 1;
    int rc = devctl(fd, DCMD_PROC_TIDSTATUS, &ts, sizeof ts, NULL);
    close(fd);
    if (rc != EOK || ts.tid != 1)
        return -1;
    *prio = ts.priority;
    *policy = ts.policy;
    return 0;
}

/* ---- one blood tile's frames, copied into our own frames folder ---------------------------- */

static struct tiles tiles;
static char first_frame[1024];   /* one copied frame file, to change its time later */

static int copy_file(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb"), *b = a ? fopen(to, "wb") : NULL;
    if (!a || !b) {
        if (a) fclose(a);
        return -1;
    }
    static char buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, a)) > 0)
        fwrite(buf, 1, n, b);
    fclose(a);
    return fclose(b);
}

static int make_frames(void)
{
    if (tiles_load(&tiles, REAL_FRAMES "/index.txt") != TILES_OK || tiles.n < 1) {
        printf("FAIL: cannot read %s/index.txt (run make deploy-frames): %s\n", REAL_FRAMES,
               tiles.err);
        return -1;
    }
    const struct tiles_tile *t0 = &tiles.t[0];
    FILE *in = fopen(REAL_FRAMES "/index.txt", "r");
    FILE *out = fopen(WORK "/frames/index.txt", "w");
    if (!in || !out)
        return -1;
    char line[1024], dir[512];
    snprintf(dir, sizeof dir, WORK "/frames/tile_example/%lld_%lld", (long long)t0->x_steps,
             (long long)t0->y_steps);
    mkdir(WORK "/frames/tile_example", 0755);
    mkdir(dir, 0755);
    int copied = 0;
    while (fgets(line, sizeof line, in)) {
        if (line[0] == '#') {
            fputs(line, out);
            continue;
        }
        char stack[64], file[512];
        long long x, y;
        if (sscanf(line, "%63s %lld %lld %*s %*s %*s %*s %*s %511s", stack, &x, &y, file) != 4)
            continue;
        if (strcmp(stack, TILES_STACK_BLOOD) != 0 || x != t0->x_steps || y != t0->y_steps)
            continue;
        fputs(line, out);
        char from[1024], to[1024];
        snprintf(from, sizeof from, REAL_FRAMES "/%s", file);
        snprintf(to, sizeof to, WORK "/frames/%s", file);
        if (copy_file(from, to) != 0)
            return -1;
        if (!copied)
            snprintf(first_frame, sizeof first_frame, "%s", to);
        copied++;
    }
    fclose(in);
    fclose(out);
    return copied;
}

/* ---- talking to superd and camd ---------------------------------------------------------- */

static const volatile struct cs_superd_counters *ctr;

static int map_counters(void)
{
    int fd = shm_open(PINGS, O_RDONLY, 0);
    if (fd == -1)
        return -1;
    void *p = mmap(NULL, sizeof *ctr, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return -1;
    ctr = p;
    return 0;
}

/* Wait up to ms for the restart count to reach want. */
static int wait_restarts(uint64_t want, int ms)
{
    for (int i = 0; i < ms / 10; i++) {
        if (ctr->restarts >= want && ctr->camd_pid > 0)
            return 0;
        usleep(10000);
    }
    return -1;
}

static int wait_ok(int64_t *t_send, struct cs_wait_ok_reply *r, int bad)
{
    int coid = name_open(CS_SUPERD_NAME, 0);
    if (coid == -1)
        return -1;
    struct cs_wait_ok_request q;
    memset(&q, 0, sizeof q);
    q.type = CS_SUPERD_MSG_WAIT_CAMERA_OK;
    if (bad)
        q.zero16 = 1;
    memset(r, 0, sizeof *r);
    *t_send = now_ns();
    int rc = MsgSend(coid, &q, sizeof q, r, sizeof *r);
    name_close(coid);
    return rc;
}

/* One CAPTURE_LATEST as client focusd on fd, with a deadline. The connection is opened
 * beforehand: open() is itself a message to camd, with no deadline, so a hung camd would hold
 * it for good. */
static int capture(int fd, int64_t deadline_ns, int64_t *took)
{
    union cs_capture_msg m;
    memset(&m, 0, sizeof m);
    m.i.client = CS_CLIENT_FOCUSD;
    uint64_t ns = (uint64_t)deadline_ns;
    int64_t t = now_ns();
    int rc = TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns,
                          NULL) == -1 ? errno : devctl(fd, CS_DCMD_CAPTURE_LATEST, &m, sizeof m,
                                                       NULL);
    *took = now_ns() - t;
    return rc;
}

static const char *ename(int e)
{
    switch (e) {
    case EOK: return "EOK";
    case ETIMEDOUT: return "ETIMEDOUT";
    case ESRCH: return "ESRCH";
    case EBADF: return "EBADF";
    case EINVAL: return "EINVAL";
    case ENOENT: return "ENOENT";
    default: return strerror(e);
    }
}

/* 1 if one of camd's fault-log files holds a fault_start row with this detail. */
static int fault_row_written(const char *detail)
{
    char cmd[256];
    snprintf(cmd, sizeof cmd, "cat " WORK "/log/fault-log-camd-*.csv > " WORK "/camd-faults.txt"
             " 2>/dev/null");
    if (system(cmd) != 0)
        return 0;
    if (read_file(WORK "/camd-faults.txt", file_buf, sizeof file_buf) < 0)
        return 0;
    char want[64];
    snprintf(want, sizeof want, ",camd,fault_start,,%s,\n", detail);
    return strstr(file_buf, want) != NULL;
}

static pid_t staged_pid, superd_pid;

static void stop_all(void)
{
    if (superd_pid > 0) { kill(superd_pid, SIGTERM); wait_exit(superd_pid); superd_pid = 0; }
    if (staged_pid > 0) { kill(staged_pid, SIGTERM); wait_exit(staged_pid); staged_pid = 0; }
}

static pid_t start_superd(const char *tag, const char *log, int force)
{
    char *a[20];
    int n = 0;
    a[n++] = "./bin/superd"; a[n++] = "-c"; a[n++] = WORK "/main.conf";
    a[n++] = "-f"; a[n++] = WORK "/frames"; a[n++] = "-l"; a[n++] = WORK "/stacks.conf";
    a[n++] = "-s"; a[n++] = STORE; a[n++] = "-x"; a[n++] = "./bin/camd";
    a[n++] = "-p"; a[n++] = PINGS;
    if (log) { a[n++] = "-o"; a[n++] = (char *)log; a[n++] = "-r"; a[n++] = RUNINFO; }
    if (force) a[n++] = "-F";
    a[n] = NULL;
    return start_prog(a, tag);
}

/* Start a superd without -o, wait for camd, stop it; its output in file_buf. */
static int superd_once(const char *tag, int force)
{
    pid_t p = start_superd(tag, NULL, force);
    if (wait_path(CS_PATH_CAM, p) != 0)
        return -1;
    usleep(200000);
    kill(p, SIGTERM);
    int code = wait_exit(p);
    char path[256];
    snprintf(path, sizeof path, WORK "/%s.out", tag);
    read_file(path, file_buf, sizeof file_buf);
    return code;
}

int main(void)
{
    printf("TEST superd: supervision, camd's FAULT, csctl, scand's progress refusals\n");
    if (system("rm -rf " WORK " && mkdir -p " WORK "/frames " WORK "/log " WORK "/log-x") != 0) {
        printf("FAIL: cannot make %s\n", WORK);
        return 1;
    }
    shm_unlink(STORE);
    shm_unlink(PINGS);
    int nframes = make_frames();
    if (nframes < 1) {
        printf("FAIL: could not copy a blood tile's frames from %s\n", REAL_FRAMES);
        return 1;
    }
    printf("== %d frames of blood tile 0 copied into %s/frames\n", nframes, WORK);
    write_file(WORK "/main.conf", "run.base_seed = 1\nrun.repeat = 0\n");
    write_file(WORK "/stacks.conf", "tile_example\n");
    char msg[512];

    printf("== refusals\n");
    {
        char *a[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", WORK "/frames", "-l",
                      WORK "/stacks.conf", "-o", WORK "/log", NULL };
        int code = run_prog(a, "superd-no-r", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "-o and -r go together"), "superd -o without -r: exit "
              "%d, %.60s", code, msg);
        write_file(WORK "/log-x/fault-log-superd.csv", "old\n");
        char *b[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", WORK "/frames", "-l",
                      WORK "/stacks.conf", "-o", WORK "/log-x", "-r", RUNINFO, "-p", PINGS,
                      NULL };
        code = run_prog(b, "superd-exists", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "exists already"), "superd, fault-log-superd.csv already "
              "there: exit %d, %.80s", code, msg);
    }

    printf("== superd (store, counters, camd), then staged\n");
    superd_pid = start_superd("superd", WORK "/log", 0);
    usleep(300000);
    char *sa[] = { "./bin/staged", "-c", WORK "/main.conf", "-f", WORK "/frames", "-o",
                   WORK "/log", "-r", RUNINFO, "-p", PINGS, NULL };
    staged_pid = start_prog(sa, "staged");
    if (wait_path(CS_PATH_CAM, superd_pid) != 0 || map_counters() != 0) {
        read_file(WORK "/superd.err", file_buf, sizeof file_buf);
        printf("FAIL: superd did not start camd, or no counters: %s\n", file_buf);
        stop_all();
        return 1;
    }
    usleep(100000);
    read_file(WORK "/superd.out", file_buf, sizeof file_buf);
    CHECK(strstr(file_buf, "frame store " STORE " built") != NULL, "superd built the store %s",
          STORE);
    int prio = 0, policy = 0;
    int prc = thread_prio(superd_pid, &prio, &policy);
    CHECK(prc == 0 && prio == 60 && policy == SCHED_FIFO,
          "superd runs at priority %d, policy %s", prio,
          policy == SCHED_FIFO ? "SCHED_FIFO" : "other");
    pid_t camd1 = (pid_t)ctr->camd_pid;
    CHECK(camd1 > 0 && ctr->restarts == 0, "counters: camd pid %d, restarts %llu", (int)camd1,
          (unsigned long long)ctr->restarts);
    uint64_t p0 = ctr->pings;
    usleep(2000000);
    uint64_t p1 = ctr->pings;
    CHECK(p1 - p0 >= 3 && p1 - p0 <= 5, "pings in 2 s: %llu (one every 500 ms: about 4)",
          (unsigned long long)(p1 - p0));
    CHECK(ctr->ping_wait_max_ns > 0 && ctr->ping_wait_max_ns < 100 * MS,
          "longest ping wait so far: %.3f ms", ctr->ping_wait_max_ns / 1e6);

    printf("== WAIT_CAMERA_OK\n");
    int64_t t_send;
    struct cs_wait_ok_reply r;
    uint64_t pb = ctr->pings;
    int rc = wait_ok(&t_send, &r, 0);
    int64_t t_back = now_ns();
    CHECK(rc == 0 && r.status == EOK && r.t_ok_ns > t_send && ctr->pings > pb,
          "answered EOK %.3f ms after the request, by a ping sent after it (pings %llu -> %llu)",
          (t_back - t_send) / 1e6, (unsigned long long)pb, (unsigned long long)ctr->pings);
    rc = wait_ok(&t_send, &r, 1);
    CHECK(rc == 0 && r.status == EINVAL, "a request with non-zero padding: %s",
          ename(r.status));

    printf("== camd killed by hand (SIGKILL)\n");
    kill(camd1, SIGKILL);
    int64_t t_kill = now_ns();
    int wr = wait_restarts(1, 3000);
    double after_ms = (now_ns() - t_kill) / 1e6;
    CHECK(wr == 0 && ctr->camd_pid != camd1,
          "superd started a new camd (pid %lld) within %.1f ms, restarts %llu",
          (long long)ctr->camd_pid, after_ms, (unsigned long long)ctr->restarts);
    rc = wait_ok(&t_send, &r, 0);
    CHECK(rc == 0 && r.status == EOK && r.restarts == 1, "WAIT_CAMERA_OK after the restart: "
          "%s, restarts %llu", ename(r.status), (unsigned long long)r.restarts);
    wait_path(CS_PATH_CAM, 0);

    printf("== csctl fault hang 3 before (any tile, first focusd capture)\n");
    {
        char *a[] = { "./bin/csctl", "fault", "hang", "3", "before", "-a", "1", NULL };
        int code = run_prog(a, "csctl-hb", msg, sizeof msg);
        CHECK(code == 0 && strstr(msg, "armed hang_before for 3.000 s"), "csctl: exit %d, "
              "%.90s", code, msg);
        int fd = open(CS_PATH_CAM, O_RDWR);
        int64_t took;
        rc = capture(fd, 100 * MS, &took);
        CHECK(rc == EOK, "the capture that fires it is answered: %s", ename(rc));
        rc = capture(fd, 100 * MS, &took);
        CHECK(rc == ETIMEDOUT && took < 300 * MS, "the next capture: %s after %.1f ms (send "
              "blocked: its own deadline frees it)", ename(rc), took / 1e6);
        int64_t t = now_ns() - took;
        wr = wait_restarts(2, 5000);
        after_ms = (now_ns() - t) / 1e6;
        CHECK(wr == 0, "superd killed and restarted camd within %.0f ms of the hang (a ping "
              "missed its 2 s deadline); restarts %llu", after_ms,
              (unsigned long long)ctr->restarts);
        CHECK(fault_row_written("hang_before"), "camd wrote its fault_start hang_before row");
        CHECK(ctr->ping_wait_max_ns >= 2000 * MS && ctr->ping_wait_max_ns < 2100 * MS,
              "longest ping wait %.1f ms (the missed ping's 2 s deadline)",
              ctr->ping_wait_max_ns / 1e6);
        close(fd);
        wait_path(CS_PATH_CAM, 0);
    }

    printf("== csctl fault crash\n");
    {
        usleep(100000);
        char *a[] = { "./bin/csctl", "fault", "crash", "-a", "1", NULL };
        int code = run_prog(a, "csctl-crash", msg, sizeof msg);
        CHECK(code == 0 && strstr(msg, "armed crash"), "csctl: exit %d, %.90s", code, msg);
        int fd = open(CS_PATH_CAM, O_RDWR);
        int64_t took;
        rc = capture(fd, 100 * MS, &took);
        close(fd);
        CHECK((rc == ESRCH || rc == EBADF) && took < 1000 * MS, "the capture held during "
              "abort(): %s after %.1f ms (server gone)", ename(rc), took / 1e6);
        int64_t t = now_ns();
        wr = wait_restarts(3, 3000);
        after_ms = (now_ns() - t) / 1e6;
        CHECK(wr == 0, "superd restarted camd within %.1f ms more; restarts %llu", after_ms,
              (unsigned long long)ctr->restarts);
        CHECK(fault_row_written("crash"), "camd wrote its fault_start crash row before abort()");
        wait_path(CS_PATH_CAM, 0);
    }

    printf("== csctl fault hang 4 holding\n");
    {
        usleep(100000);
        char *a[] = { "./bin/csctl", "fault", "hang", "4", "holding", "-a", "1", NULL };
        int code = run_prog(a, "csctl-hh", msg, sizeof msg);
        CHECK(code == 0 && strstr(msg, "armed hang_holding for 4.000 s"), "csctl: exit %d, "
              "%.90s", code, msg);
        int fd = open(CS_PATH_CAM, O_RDWR);
        int64_t took;
        rc = capture(fd, 100 * MS, &took);
        close(fd);
        CHECK((rc == ESRCH || rc == EBADF) && took > 1500 * MS && took < 3000 * MS,
              "the capture held unanswered: %s after %.0f ms, past its 100 ms deadline, freed "
              "only when superd killed camd (at most 500 ms + 2 s + the kill)", ename(rc),
              took / 1e6);
        wr = wait_restarts(4, 3000);
        CHECK(wr == 0, "restarts %llu", (unsigned long long)ctr->restarts);
        CHECK(fault_row_written("hang_holding"), "camd wrote its fault_start hang_holding row");
        wait_path(CS_PATH_CAM, 0);
    }

    printf("== bad faults, csctl status\n");
    {
        usleep(100000);
        int fd = open(CS_PATH_CAM, O_RDWR);
        struct cs_fault_in f;
        memset(&f, 0, sizeof f);
        f.kind = 9;
        f.tile = CS_FAULT_ANY_TILE;
        f.after_captures = 1;
        uint64_t ns = (uint64_t)(1 * S);
        rc = TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns,
                          NULL) == -1 ? errno : devctl(fd, CS_DCMD_FAULT, &f, sizeof f, NULL);
        CHECK(rc == EINVAL, "FAULT kind 9: %s", ename(rc));
        f.kind = CS_FAULT_CRASH;
        f.hang_ns = 5 * S;
        ns = (uint64_t)(1 * S);
        rc = TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns,
                          NULL) == -1 ? errno : devctl(fd, CS_DCMD_FAULT, &f, sizeof f, NULL);
        CHECK(rc == EINVAL, "FAULT crash with a hang length: %s", ename(rc));
        close(fd);
        char *a[] = { "./bin/csctl", "fault", "hang", "0", "before", NULL };
        int code = run_prog(a, "csctl-bad", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "0.001 to 3600"), "csctl fault hang 0: exit %d, %.60s",
              code, msg);
        char *b[] = { "./bin/csctl", "status", "-P", WORK "/no-progress.txt", "-p", PINGS, NULL };
        code = run_prog(b, "csctl-status", msg, sizeof msg);
        read_file(WORK "/csctl-status.out", file_buf, sizeof file_buf);
        CHECK(code == 0 && strstr(file_buf, "no progress file") &&
              strstr(file_buf, " 4 camd restarts"), "csctl status: %s", file_buf);
    }

    printf("== superd stopped (SIGTERM): fault-log-superd.csv\n");
    uint64_t pings_end = 0;
    {
        kill(superd_pid, SIGTERM);
        int code = wait_exit(superd_pid);
        superd_pid = 0;
        pings_end = ctr->pings;
        CHECK(code == 0, "superd exit %d", code);
        long n = read_file(WORK "/log/fault-log-superd.csv", file_buf, sizeof file_buf);
        CHECK(n > 0 && strstr(file_buf, "# writer: superd\n"), "the file exists, written by "
              "superd");
        int started = count_of(file_buf, ",superd,camd_started,,,\n");
        int exits = count_of(file_buf, ",superd,camd_exit,,,\n");
        int killed = count_of(file_buf, ",superd,camd_killed,,,\n");
        int missed = count_of(file_buf, ",superd,ping_missed,,,");
        int oks = count_of(file_buf, ",superd,camd_ok,,,\n");
        int replies = count_of(file_buf, ",superd,wait_ok_reply,,,\n");
        CHECK(started == 5 && exits == 4 && killed == 2 && missed == 2 && oks == 5 &&
              replies == 2, "events: camd_started %d (5), camd_exit %d (4), camd_killed %d (2), "
              "ping_missed %d (2), camd_ok %d (5), wait_ok_reply %d (2)", started, exits, killed,
              missed, oks, replies);
        char want[96];
        snprintf(want, sizeof want, ",superd,pings_total,,,%llu\n",
                 (unsigned long long)pings_end);
        int t_ok = strstr(file_buf, want) != NULL;
        snprintf(want, sizeof want, "\n# pings: %llu\n", (unsigned long long)pings_end);
        CHECK(t_ok && strstr(file_buf, want) && strstr(file_buf, ",superd,restarts_total,,,4\n")
              && strstr(file_buf, ",superd,ping_wait_max,,,"), "pings_total and the closing "
              "line %llu (the counter), restarts_total 4, ping_wait_max",
              (unsigned long long)pings_end);
        read_file(WORK "/superd.out", file_buf, sizeof file_buf);
        CHECK(strstr(file_buf, "exited with code 0") != NULL, "the last camd stopped cleanly "
              "(exit 0) and wrote its log");
    }

    printf("== the store: reused, -F, a frame file's new time\n");
    {
        int code = superd_once("superd2", 0);
        CHECK(code == 0 && strstr(file_buf, "reused"), "second superd: reused the store (exit "
              "%d)", code);
        code = superd_once("superd3", 1);
        CHECK(code == 0 && strstr(file_buf, "built (-F: rebuild forced)"), "-F: rebuilt (exit "
              "%d)", code);
        code = superd_once("superd4", 0);
        CHECK(code == 0 && strstr(file_buf, "reused"), "then reused again (exit %d)", code);
        struct stat st;
        stat(first_frame, &st);
        struct utimbuf ut = { st.st_atime, st.st_mtime + 60 };
        utime(first_frame, &ut);
        code = superd_once("superd5", 0);
        CHECK(code == 0 && strstr(file_buf, "built from other files"), "after %s's time "
              "changed: \"built from other files\", a new store (exit %d)", first_frame, code);
    }

    printf("== scand: a progress file of another scan; no focusd\n");
    {
        write_file(WORK "/scan.conf", "run.base_seed = 1\nrun.repeat = 0\nscand.tiles = 1\n");
        write_file(WORK "/other.txt",
                   "# scand progress: written by scand (temporary file, fsync, rename)\n"
                   "config_file other.conf\nconfig_hash 0123456789abcdef\nseed 1\n"
                   "stack tile_example\nmethod clearsweep\ntiles 1\nnext_pos 1\n");
        char *a[] = { "./bin/scand", "-c", WORK "/scan.conf", "-f", WORK "/frames", "-P",
                      WORK "/other.txt", NULL };
        int code = run_prog(a, "scand-other", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "belongs to another scan"), "scand: exit %d, %.80s",
              code, msg);
        read_file(WORK "/other.txt", file_buf, sizeof file_buf);
        CHECK(strstr(file_buf, "config_file other.conf") != NULL, "the other scan's file is "
              "unchanged");
        /* "already complete" is checked by make scan-test, on a finished scan. */
        char *b[] = { "./bin/scand", "-c", WORK "/scan.conf", "-f", WORK "/frames", "-P",
                      WORK "/mine.txt", NULL };
        code = run_prog(b, "scand-nofocusd", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "is focusd running?"), "scand with no focusd: exit %d, "
              "%.80s", code, msg);
        CHECK(read_file(WORK "/mine.txt", file_buf, sizeof file_buf) < 0, "no progress file "
              "written before scand could reach staged and focusd");
    }

    stop_all();
    shm_unlink(STORE);
    shm_unlink(PINGS);
    printf("test_superd: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
