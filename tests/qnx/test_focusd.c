// Guest test (root): focusd's four methods on USAF/11 and one blood tile of the real frames.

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
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/stats/stats.h"
#include "../../lib/sweep/sweep.h"
#include "../../lib/tiles/tiles.h"

#define MS INT64_C(1000000)
#define S  INT64_C(1000000000)
#define WORK "focusd-test"
#define FRAMES "../frames"
#define REFERENCE "results/reference-focus.csv"
#define STORE "/cs-test-focusd-frames"
#define PING_SHM "/cs-test-focusd-pings"
#define STATS_SHM "/cs-test-focusd-stats"
#define RUNINFO "tests/fixtures/run-info.txt"
#define FOCUSD_PATH "/dev/name/local/" CS_FOCUSD_NAME
// scand's priority
#define CLIENT_PRIO 30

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

// ---- starting and stopping programs (as tests/qnx/test_camd.c) ----------------------------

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

// Wait up to 10 s for path to appear; -1 if not, or if child (when > 0) exited first.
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

// Wait up to 10 s for our child to exit: its exit code, -1 if killed by a signal (*sig gets
// it), -2 if it did not exit (then it is killed).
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

// Wait up to 10 s until pid (not our child) no longer exists. 0 if gone.
static int wait_gone(pid_t pid)
{
    for (int i = 0; i < 1000; i++) {
        if (kill(pid, 0) == -1 && errno == ESRCH)
            return 0;
        usleep(10000);
    }
    return -1;
}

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
        // keep the start of a long line
        if (m >= len) m = len - 1;
        memcpy(msg, file_buf, m);
        msg[m] = '\0';
    }
    return code;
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

// Thread 1's priority and policy in process pid. 0 on success.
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

// ---- the stacks and their reference focus -------------------------------------------------

static struct tiles tiles;

struct stack_info {
    int    tile;
    double z_min, z_max, spacing, centre, ref;
    const char *what;
};

// The reference focus of (stack, x, y) from results/reference-focus.csv, or NAN.
static double reference_of(const char *stack, int64_t x, int64_t y)
{
    if (read_file(REFERENCE, file_buf, sizeof file_buf) < 0)
        return NAN;
    char *save = NULL;
    for (char *line = strtok_r(file_buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        if (line[0] == '#' || strncmp(line, "stack,", 6) == 0)
            continue;
        char st[64];
        long long lx, ly;
        double z;
        if (sscanf(line, "%63[^,],%lld,%lld,%lf", st, &lx, &ly, &z) == 4 &&
            strcmp(st, stack) == 0 && lx == x && ly == y)
            return z;
    }
    return NAN;
}

static void fill_info(struct stack_info *s, int tile, const char *what)
{
    const struct tiles_tile *t = &tiles.t[tile];
    s->tile = tile;
    s->z_min = t->z_min_um;
    s->z_max = t->z_max_um;
    // evenly spaced stacks
    s->spacing = (t->z_max_um - t->z_min_um) / (t->planes - 1);
    s->centre = (t->z_min_um + t->z_max_um) / 2;
    s->ref = reference_of(t->stack, t->x_steps, t->y_steps);
    s->what = what;
}

// ---- talking to focusd and staged ----------------------------------------------------------

static int fd_focus = -1;

static int stage_xy(int tile)
{
    union cs_move_xy_msg m;
    memset(&m, 0, sizeof m);
    m.i.tile = tile;
    return devctl(fd_focus, CS_DCMD_MOVE_XY, &m, sizeof m, NULL);
}

// One AUTOFOCUS. Returns 0 and fills *r, or -1 (errno) if MsgSend failed.
static int autofocus(int method, double centre, double range, struct cs_af_reply *r,
                     int64_t *t_back)
{
    int coid = name_open(CS_FOCUSD_NAME, 0);
    if (coid == -1)
        return -1;
    struct cs_af_request q;
    memset(&q, 0, sizeof q);
    q.type = CS_FOCUSD_MSG_AUTOFOCUS;
    q.method = method;
    q.z_centre_um = centre;
    q.z_range_um = range;
    memset(r, 0, sizeof *r);
    int rc = MsgSend(coid, &q, sizeof q, r, sizeof *r);
    if (t_back) *t_back = now_ns();
    int e = errno;
    name_close(coid);
    errno = e;
    return rc == -1 ? -1 : 0;
}

// What every request sent so far should have left in focusd's CSVs.
#define MAXREQ 64
static struct { struct cs_af_reply r; int method; } sent[MAXREQ];
static int nsent;

static void remember(const struct cs_af_reply *r, int method)
{
    if (nsent < MAXREQ && r->status != CS_AF_BUSY && r->status != CS_AF_ERROR) {
        sent[nsent].r = *r;
        sent[nsent].method = method;
        nsent++;
    }
}

// One method on one stack: OK, and the peak within one plane of the reference.
static void check_method(const struct stack_info *s, int method)
{
    double range = s->z_max - s->z_min;
    struct cs_af_reply r;
    int rc = autofocus(method, s->centre, range, &r, NULL);
    if (rc != 0) {
        CHECK(0, "%s on %s: MsgSend failed: %s", sweep_method_name(method), s->what,
              strerror(errno));
        return;
    }
    remember(&r, method);
    double off = r.peak_z_um - s->ref;
    CHECK(r.status == CS_AF_OK && fabs(off) <= s->spacing + 1e-9,
          "%-11s on %s: %s, peak %.3f um, %+.3f um from the reference %.3f (one plane: %.2f "
          "um); %d captured, %d used, %d late, %d timeouts; %.0f ms",
          sweep_method_name(method), s->what, sweep_af_status_name(r.status), r.peak_z_um, off,
          s->ref, s->spacing, r.frames_captured, r.frames_used, r.frames_late, r.frames_timeout,
          (double)r.t_taken_ns / 1e6);
}

// ---- a second request during a sweep -------------------------------------------------------

struct second {
    pid_t   focusd;
    // when to send
    int64_t at;
    int     rc, status, prio, policy, prio_ok;
    int64_t t_send, t_back;
};

static void *second_fn(void *arg)
{
    struct second *x = arg;
    struct timespec ts = { (time_t)(x->at / S), (long)(x->at % S) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
    // focusd's priority while it serves the first request (from priority 30).
    x->prio_ok = thread_prio(x->focusd, &x->prio, &x->policy) == 0;
    struct cs_af_reply r;
    x->t_send = now_ns();
    x->rc = autofocus(CS_METHOD_CLEARSWEEP, 0.0, 1.0, &r, &x->t_back);
    x->status = r.status;
    return NULL;
}

// ---- killing camd mid-sweep ----------------------------------------------------------------

struct killer {
    pid_t   camd;
    // first the reported z must go below this (the take-up) ...
    double  z_below;
    // ... then rise past this (inside the sweep): kill
    double  z_trigger;
    int64_t t_kill;
    double  z_at_kill;
};

static void *killer_fn(void *arg)
{
    struct killer *k = arg;
    int fd = open(CS_PATH_FOCUS, O_RDWR);
    int64_t give_up = now_ns() + 60 * S;
    int below = 0;
    while (fd != -1 && now_ns() < give_up) {
        struct cs_pos p;
        memset(&p, 0, sizeof p);
        if (devctl(fd, CS_DCMD_GET_POS, &p, sizeof p, NULL) != EOK) {
            usleep(5000);
            continue;
        }
        if (p.z_reported_um < k->z_below)
            below = 1;
        if (below && p.z_reported_um > k->z_trigger) {
            kill(k->camd, SIGKILL);
            k->t_kill = now_ns();
            k->z_at_kill = p.z_reported_um;
            break;
        }
        usleep(5000);
    }
    if (fd != -1) close(fd);
    return NULL;
}

static pid_t camd_pid_from(const char *superd_out)
{
    if (read_file(superd_out, file_buf, sizeof file_buf) < 0)
        return 0;
    char *sp = strstr(file_buf, "started camd");
    if (sp && (sp = strstr(sp, "pid ")) != NULL)
        return (pid_t)atoi(sp + 4);
    return 0;
}

// ---- focusd's CSVs -------------------------------------------------------------------------

// Data rows of a stamped CSV (not '#' lines, not the column line), into rows[].
static int csv_rows(const char *path, char rows[][512], int max, const char *format)
{
    if (read_file(path, file_buf, sizeof file_buf) < 0)
        return -1;
    char want[64];
    snprintf(want, sizeof want, "# format: %s\n", format);
    if (strncmp(file_buf, "# stamp: 1\n", 11) != 0 || !strstr(file_buf, want) ||
        !strstr(file_buf, "# writer: focusd\n") || !strstr(file_buf, "\n# pings: "))
        return -2;
    int n = 0, header = 0;
    char *save = NULL;
    for (char *line = strtok_r(file_buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        if (line[0] == '#')
            continue;
        if (!header) { header = 1; continue; }
        if (n < max)
            snprintf(rows[n], 512, "%s", line);
        n++;
    }
    return n;
}

static char rows[4096][512];

// Field i (from 0) of a CSV row, into out.
static void field(const char *row, int i, char *out, size_t len)
{
    const char *p = row;
    for (int k = 0; k < i && p; k++) {
        p = strchr(p, ',');
        if (p) p++;
    }
    if (!p) { out[0] = '\0'; return; }
    size_t n = strcspn(p, ",");
    if (n >= len) n = len - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static void check_csvs(const char *dir)
{
    char path[256], f[64];
    snprintf(path, sizeof path, "%s/focusd-sweep.csv", dir);
    int n = csv_rows(path, rows, 4096, "focusd-sweep");
    CHECK(n == nsent, "%s: stamped focusd-sweep, %d rows (expected %d: one per sweep, none for "
          "BUSY or ERROR)", path, n, nsent);
    int match = 0;
    for (int i = 0; i < n && i < nsent; i++) {
        const struct cs_af_reply *r = &sent[i].r;
        char m[32], st[32], cap[16], used[16], peak[32];
        field(rows[i], 0, f, sizeof f);
        field(rows[i], 1, m, sizeof m);
        field(rows[i], 7, cap, sizeof cap);
        field(rows[i], 8, used, sizeof used);
        field(rows[i], 11, peak, sizeof peak);
        field(rows[i], 12, st, sizeof st);
        int ok = atoll(f) == r->sweep_id && strcmp(m, sweep_method_name(sent[i].method)) == 0 &&
                 strcmp(st, sweep_af_status_name(r->status)) == 0 &&
                 atoi(cap) == r->frames_captured && atoi(used) == r->frames_used &&
                 (r->status == CS_AF_OK ? fabs(atof(peak) - r->peak_z_um) < 1e-5 : peak[0] == 0);
        match += ok;
    }
    CHECK(n == nsent && match == nsent, "%s: %d of %d rows have the reply's sweep id, method, "
          "status, captures, frames used and peak", path, match, nsent);

    long want_frames = 0;
    for (int i = 0; i < nsent; i++)
        want_frames += sent[i].r.frames_captured;
    snprintf(path, sizeof path, "%s/focusd-frame.csv", dir);
    n = csv_rows(path, rows, 4096, "focusd-frame");
    CHECK(n == want_frames, "%s: stamped focusd-frame, %d rows (expected %ld: one per capture "
          "attempt)", path, n, want_frames);
    int scored_with_score = 0, scored = 0, bad_status = 0, gone = 0;
    for (int i = 0; i < n && i < 4096; i++) {
        char st[16], sc[40];
        field(rows[i], 8, st, sizeof st);
        field(rows[i], 11, sc, sizeof sc);
        int known = 0;
        for (int k = 0; k < SWEEP_N_STATUS; k++)
            known |= strcmp(st, sweep_frame_status_name(k)) == 0;
        bad_status += !known;
        if (strcmp(st, "scored") == 0) {
            scored++;
            scored_with_score += sc[0] != '\0';
        } else if (sc[0] != '\0') {
            bad_status++;
        }
        gone += strcmp(st, "gone") == 0;
    }
    CHECK(bad_status == 0 && scored == scored_with_score && gone == 1,
          "%s: every status is a known one, a score exactly on the %d scored rows, and one "
          "'gone' row (the kill)", path, scored);
}

// ---- main -----------------------------------------------------------------------------------

static pid_t staged_pid, superd_pid, camd_pid, focusd_pid;

static void stop_all(void)
{
    if (focusd_pid > 0) { kill(focusd_pid, SIGTERM); wait_exit(focusd_pid, NULL); }
    if (camd_pid > 0) { kill(camd_pid, SIGTERM); wait_gone(camd_pid); }
    if (superd_pid > 0) { kill(superd_pid, SIGTERM); wait_exit(superd_pid, NULL); }
    if (staged_pid > 0) { kill(staged_pid, SIGTERM); wait_exit(staged_pid, NULL); }
    shm_unlink(STORE);
    shm_unlink(PING_SHM);
    shm_unlink(STATS_SHM);
}

// ---- the stats ring ---------------------------------------------------------------------------

// Takes focusd's ring, mapped read-only, and its stop line; checks every record against the
// replies in sent[]: one sweep end each, matching, and frame records whose scores match.
static void check_ring(const struct cs_stats_header *ring, const char *focusd_out)
{
    static struct cs_stats_entry recs[CS_STATS_SLOTS];
    struct stats_reader rd = { 1 };
    uint64_t missed = 0;
    int n = 0;
    while (n < CS_STATS_SLOTS && stats_reader_next(&rd, ring, &recs[n], &missed) ==
           STATS_READ_GOT)
        n++;
    uint64_t count = stats_ring_count(ring);
    CHECK(missed == 0 && (uint64_t)n == count && n > 0, "the ring holds %d records, all read "
          "in order from record 1 (write_count %llu, %llu missed)", n, (unsigned long long)count,
          (unsigned long long)missed);
    char want[96];
    snprintf(want, sizeof want, "stats ring: %d records written; write time median", n);
    CHECK(strstr(focusd_out, want) != NULL, "focusd's stop line says '%s ...'", want);

    int ends = 0, bad_end = 0, bad_frames = 0;
    for (int i = 0; i < nsent; i++) {
        const struct cs_af_reply *r = &sent[i].r;
        int found = 0, frames = 0, scored = 0, wrong_method = 0;
        for (int j = 0; j < n; j++) {
            const struct cs_stats_entry *e = &recs[j];
            if (e->sweep_id != r->sweep_id)
                continue;
            wrong_method += e->method != sent[i].method;
            if (e->kind == CS_STATS_KIND_SWEEP_END) {
                found++;
                int peak_ok = r->status == CS_AF_OK ? e->peak_z_um == r->peak_z_um
                                                    : isnan(e->peak_z_um);
                if (!peak_ok || e->status != r->status || e->t_taken_ns != r->t_taken_ns ||
                    e->frames_used != r->frames_used || e->frames_missed != r->frames_missed)
                    bad_end++;
            } else if (e->kind == CS_STATS_KIND_FRAME) {
                frames++;
                scored += isfinite(e->score);
            }
        }
        ends += found == 1;
        if (frames > r->frames_captured || scored != r->frames_used || wrong_method)
            bad_frames++;
    }
    CHECK(ends == nsent && bad_end == 0, "one sweep-end record per reply (%d of %d), each with "
          "the reply's status, peak, time and frame counts (%d differ)", ends, nsent, bad_end);
    CHECK(bad_frames == 0, "every sweep's frame records carry its method, are no more than its "
          "captures, and as many have a score as it used (%d sweeps differ)", bad_frames);
}

static pid_t start_focusd(const char *conf, const char *logdir, const char *tag,
                          const char *stats)
{
    char *fa[] = { "./bin/focusd", "-c", (char *)conf, "-s", STORE, "-o", (char *)logdir, "-r",
                   RUNINFO, "-p", PING_SHM, "-R", (char *)stats, NULL };
    pid_t pid = start_prog(fa, tag);
    if (wait_path(FOCUSD_PATH, pid) != 0) {
        char p[256];
        snprintf(p, sizeof p, WORK "/%s.err", tag);
        read_file(p, file_buf, sizeof file_buf);
        printf("FAIL: focusd did not register %s: %s\n", FOCUSD_PATH, file_buf);
        return -1;
    }
    return pid;
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("TEST focusd: the four methods, BUSY, and camd killed mid-sweep, on the real frames\n");
    struct stat st;
    if (stat(CS_PATH_FOCUS, &st) == 0 || stat(CS_PATH_CAM, &st) == 0 ||
        stat(FOCUSD_PATH, &st) == 0) {
        printf("FAIL: %s, %s or %s already exists; is another staged, camd or focusd "
               "running?\n", CS_PATH_FOCUS, CS_PATH_CAM, FOCUSD_PATH);
        return 1;
    }
    if (tiles_load(&tiles, FRAMES "/index.txt") != TILES_OK) {
        printf("FAIL: the real frames are not in the guest (%s): %s. Run: make deploy-frames\n",
               FRAMES, tiles.err);
        return 1;
    }
    if (system("rm -rf " WORK " && mkdir -p " WORK "/log " WORK "/log2") != 0) {
        printf("FAIL: cannot write %s\n", WORK);
        return 1;
    }

    // The two stacks.
    struct stack_info blood = { .tile = -1 }, usaf = { .tile = -1 };
    for (int i = 0; i < tiles.n; i++) {
        struct stack_info s;
        if (strcmp(tiles.t[i].stack, TILES_STACK_USAF) == 0) {
            fill_info(&usaf, i, "USAF/11");
        } else if (blood.tile < 0 && strcmp(tiles.t[i].stack, TILES_STACK_BLOOD) == 0) {
            fill_info(&s, i, "blood");
            if (isfinite(s.ref) && s.ref >= s.z_min + s.spacing - 1e-9 &&
                s.ref <= s.z_max - s.spacing + 1e-9)
                blood = s;
        }
    }
    if (blood.tile < 0 || usaf.tile < 0 || !isfinite(usaf.ref)) {
        printf("FAIL: no blood tile or USAF/11 with a reference focus in %s\n", REFERENCE);
        return 1;
    }
    static char what[64];
    snprintf(what, sizeof what, "blood tile %d", blood.tile);
    blood.what = what;
    printf("  %s: tile_example (%lld, %lld), stack %.2f to %.2f um, planes %.2f um apart, "
           "reference %.2f um\n", what, (long long)tiles.t[blood.tile].x_steps,
           (long long)tiles.t[blood.tile].y_steps, blood.z_min, blood.z_max, blood.spacing,
           blood.ref);
    printf("  USAF/11: tile %d, stack %.2f to %.2f um, planes %.2f um apart, reference %.2f um\n",
           usaf.tile, usaf.z_min, usaf.z_max, usaf.spacing, usaf.ref);

    char stacks[128];
    snprintf(stacks, sizeof stacks, "tile_example %lld %lld\nUSAF/11\n",
             (long long)tiles.t[blood.tile].x_steps, (long long)tiles.t[blood.tile].y_steps);
    write_file(WORK "/stacks.conf", stacks);
    write_file(WORK "/main.conf",
               "# test_focusd: every staged, camd and focusd default\n"
               "run.base_seed = 1\nrun.repeat = 0\n");
    write_file(WORK "/usaf-stopgo.conf",
               "# test_focusd: stop-and-go on USAF/11, 9 stops spanning its 47.5 um stack\n"
               "run.base_seed = 1\nrun.repeat = 0\nfocusd.stopgo_step_um = 6\n");
    write_file(WORK "/bad.conf", "run.base_seed = 1\nrun.repeat = 0\nfocusd.sweep_sped_um_s = 10\n");

    printf("== refusals\n");
    char msg[512];
    {
        char *a[] = { "./bin/focusd", "-c", WORK "/bad.conf", NULL };
        int code = run_refused(a, "bad-focusd", msg, sizeof msg);
        CHECK(code == 1 && strstr(msg, "focusd.sweep_sped_um_s"), "focusd, misspelt key: exit "
              "%d, message: %s", code, msg);
    }

    // The stand-in ping counter, as in test_camd.
    shm_unlink(STORE);
    shm_unlink(PING_SHM);
    int sfd = shm_open(PING_SHM, O_RDWR | O_CREAT, 0600);
    uint64_t *pings = MAP_FAILED;
    if (sfd != -1 && ftruncate(sfd, sizeof *pings) == 0)
        pings = mmap(NULL, sizeof *pings, PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
    if (pings == MAP_FAILED) {
        printf("FAIL: cannot make the ping counter %s\n", PING_SHM);
        return 1;
    }
    *pings = 3;

    printf("== staged, superd (store and camd), focusd\n");
    char *sa[] = { "./bin/staged", "-c", WORK "/main.conf", "-f", FRAMES, NULL };
    staged_pid = start_prog(sa, "staged");
    if (wait_path(CS_PATH_FOCUS, staged_pid) != 0) {
        printf("FAIL: staged did not start\n");
        return 1;
    }
    fd_focus = open(CS_PATH_FOCUS, O_RDWR);
    char *da[] = { "./bin/superd", "-c", WORK "/main.conf", "-f", FRAMES, "-l",
                   WORK "/stacks.conf", "-s", STORE, "-x", "./bin/camd", "-n", NULL };
    superd_pid = start_prog(da, "superd");
    if (wait_path(CS_PATH_CAM, superd_pid) != 0) {
        read_file(WORK "/superd.err", file_buf, sizeof file_buf);
        printf("FAIL: camd did not appear: %s\n", file_buf);
        stop_all();
        return 1;
    }
    camd_pid = camd_pid_from(WORK "/superd.out");
    CHECK(camd_pid > 0, "superd built the store and started camd, pid %d", (int)camd_pid);
    focusd_pid = start_focusd(WORK "/main.conf", WORK "/log", "focusd", STATS_SHM);
    if (focusd_pid <= 0) {
        stop_all();
        return 1;
    }
    // Mapped now, so the records stay readable after focusd removes the name when it stops.
    const struct cs_stats_header *ring = NULL;
    {
        int fd = shm_open(STATS_SHM, O_RDONLY, 0);
        struct stat rst;
        void *p = MAP_FAILED;
        if (fd != -1 && fstat(fd, &rst) == 0 && rst.st_size > 0)
            p = mmap(NULL, (size_t)rst.st_size, PROT_READ, MAP_SHARED, fd, 0);
        if (fd != -1)
            close(fd);
        if (p != MAP_FAILED && stats_ring_check(p, (size_t)rst.st_size) == STATS_OK)
            ring = p;
        CHECK(ring != NULL && (rst.st_mode & 0777) == 0644, "focusd made its stats ring %s, "
              "mode %o (expected 0644), and it holds a valid ring header", STATS_SHM,
              ring ? (unsigned)(rst.st_mode & 0777) : 0u);
    }
    read_file(WORK "/focusd.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    int prio = 0, policy = 0;
    int prc = thread_prio(focusd_pid, &prio, &policy);
    CHECK(prc == 0 && prio == 50 && policy == SCHED_FIFO,
          "focusd's thread 1 at rest: priority %d, policy %s (expected 50, FIFO)", prio,
          policy == SCHED_FIFO ? "FIFO" : "other");

    // From here on this thread runs at scand's priority, 30, as a client would.
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = CLIENT_PRIO;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {
        printf("FAIL: cannot run at priority %d\n", CLIENT_PRIO);
        stop_all();
        return 1;
    }

    printf("== bad requests\n");
    struct cs_af_reply r;
    int rc = autofocus(9, blood.centre, 4.0, &r, NULL);
    CHECK(rc == 0 && r.status == CS_AF_ERROR && r.err == EINVAL && r.sweep_id == 0,
          "method 9: %s %s, sweep id %lld (expected error EINVAL, 0)",
          sweep_af_status_name(r.status), strerror(r.err), (long long)r.sweep_id);
    rc = autofocus(CS_METHOD_CLEARSWEEP, blood.centre, 0.0, &r, NULL);
    CHECK(rc == 0 && r.status == CS_AF_ERROR && r.err == EINVAL,
          "a sweep with range 0: %s %s (expected error EINVAL)", sweep_af_status_name(r.status),
          strerror(r.err));

    printf("== the four methods on %s (stack middle %.2f um, range %.2f um)\n", blood.what,
           blood.centre, blood.z_max - blood.z_min);
    CHECK(stage_xy(blood.tile) == EOK, "MOVE_XY to tile %d", blood.tile);
    for (int m = CS_METHOD_CLEARSWEEP; m <= CS_METHOD_STOPGO; m++)
        check_method(&blood, m);

    printf("== the sweep methods on USAF/11 (stack middle %.2f um, range %.2f um); a second "
           "request during the first\n", usaf.centre, usaf.z_max - usaf.z_min);
    CHECK(stage_xy(usaf.tile) == EOK, "MOVE_XY to tile %d", usaf.tile);
    {
        // The first request moves the stage about 137 um (from the blood tile's height to
        // below USAF's stack) before it sweeps; 3 s in, it is busy whatever it is doing.
        struct second x = { .focusd = focusd_pid, .at = now_ns() + 3 * S };
        pthread_t th;
        CHECK(start_fifo_thread(&th, CLIENT_PRIO, second_fn, &x) == 0, "second client started");
        check_method(&usaf, CS_METHOD_CLEARSWEEP);
        pthread_join(th, NULL);
        CHECK(x.rc == 0 && x.status == CS_AF_BUSY && x.t_back - x.t_send < 100 * MS,
              "the second request, 3 s in: %s after %.2f ms (expected busy, at once: under 100 "
              "ms)", sweep_af_status_name(x.status), (double)(x.t_back - x.t_send) / 1e6);
        CHECK(x.prio_ok && x.prio == 50 && x.policy == SCHED_FIFO,
              "focusd's priority while serving a client at %d: %d (expected 50: its channel "
              "has a fixed priority)", CLIENT_PRIO, x.prio);
    }
    check_method(&usaf, CS_METHOD_FLOWB);
    check_method(&usaf, CS_METHOD_FLOWB_RAMPS);

    printf("== camd killed (SIGKILL) during a ClearSweep sweep on USAF/11\n");
    {
        struct killer k = { .camd = camd_pid, .z_below = usaf.z_min,
                            .z_trigger = usaf.z_min + 5.0 };
        pthread_t th;
        // The killer runs above focusd (60 > 50), so it kills as soon as it sees the z.
        CHECK(start_fifo_thread(&th, 60, killer_fn, &k) == 0, "killer started: it kills camd "
              "once staged's reported z has gone below %.2f um (the take-up) and then above "
              "%.2f um (5 um into the sweep)", k.z_below, k.z_trigger);
        int64_t t_back = 0;
        rc = autofocus(CS_METHOD_CLEARSWEEP, usaf.centre, usaf.z_max - usaf.z_min, &r, &t_back);
        pthread_join(th, NULL);
        remember(&r, CS_METHOD_CLEARSWEEP);
        CHECK(k.t_kill > 0, "camd (pid %d) killed at reported z %.2f um", (int)camd_pid,
              k.z_at_kill);
        CHECK(rc == 0 && r.status == CS_AF_CAMERA_FAULT && k.t_kill > 0 &&
              t_back - k.t_kill < 500 * MS,
              "reply: %s, %.1f ms after the kill (expected camera_fault, within 500 ms); "
              "%d captured, %d used", sweep_af_status_name(r.status),
              (double)(t_back - k.t_kill) / 1e6, r.frames_captured, r.frames_used);
        CHECK(kill(focusd_pid, 0) == 0, "focusd is still running");
        CHECK(wait_gone(camd_pid) == 0, "camd is gone");
        camd_pid = 0;
    }

    printf("== camd started again by hand; the next request reconnects\n");
    {
        char *ca[] = { "./bin/camd", "-c", WORK "/main.conf", "-s", STORE, NULL };
        camd_pid = start_prog(ca, "camd2");
        CHECK(wait_path(CS_PATH_CAM, camd_pid) == 0, "camd 2 registered %s, pid %d", CS_PATH_CAM,
              (int)camd_pid);
        check_method(&usaf, CS_METHOD_CLEARSWEEP);
    }

    printf("== focusd stopped (SIGTERM); its CSVs\n");
    kill(focusd_pid, SIGTERM);
    int code = wait_exit(focusd_pid, NULL);
    focusd_pid = 0;
    CHECK(code == 0, "focusd exited %d (expected 0)", code);
    read_file(WORK "/focusd.out", file_buf, sizeof file_buf);
    printf("%s", file_buf);
    check_csvs(WORK "/log");
    if (ring) {
        printf("== focusd's stats ring\n");
        read_file(WORK "/focusd.out", file_buf, sizeof file_buf);
        check_ring(ring, file_buf);
        struct stat gone;
        CHECK(stat("/dev/shmem" STATS_SHM, &gone) == -1, "focusd removed the ring's name when it "
              "stopped");
    }

    printf("== stop-and-go on USAF/11, in a second focusd with focusd.stopgo_step_um = 6 and a "
           "stats ring name too long to create\n");
    nsent = 0;
    // Longer than any path QNX takes (shm_open() fails ENAMETOOLONG), so the ring cannot be made.
    static char long_name[2000];
    long_name[0] = '/';
    memset(long_name + 1, 'x', sizeof long_name - 2);
    focusd_pid = start_focusd(WORK "/usaf-stopgo.conf", WORK "/log2", "focusd2", long_name);
    if (focusd_pid > 0) {
        read_file(WORK "/focusd2.out", file_buf, sizeof file_buf);
        CHECK(strstr(file_buf, "carrying on without it") != NULL &&
              strstr(file_buf, "; stats ring none") != NULL, "focusd 2 said once that it has "
              "no stats ring and started anyway");
        check_method(&usaf, CS_METHOD_STOPGO);
        kill(focusd_pid, SIGTERM);
        code = wait_exit(focusd_pid, NULL);
        focusd_pid = 0;
        CHECK(code == 0, "focusd 2 exited %d (expected 0)", code);
        read_file(WORK "/focusd2.out", file_buf, sizeof file_buf);
        printf("%s", file_buf);
        CHECK(strstr(file_buf, "stats ring: none, so no records written") != NULL,
              "focusd 2's stop line says it wrote no records");
        char path[128];
        snprintf(path, sizeof path, WORK "/log2/focusd-sweep.csv");
        int n = csv_rows(path, rows, 4096, "focusd-sweep");
        CHECK(n == 1, "%s: 1 row (%d)", path, n);
        char zs[32] = "", ze[32] = "";
        if (n == 1) {
            field(rows[0], 4, zs, sizeof zs);
            field(rows[0], 5, ze, sizeof ze);
        }
        CHECK(n == 1 && fabs(atof(zs) - usaf.z_min) < 1e-6 && fabs(atof(ze) - usaf.z_max) < 1e-6,
              "%s: z_start_um %s, z_end_um %s (expected the requested range %.2f to %.2f, not "
              "the first and last stop %.2f and %.2f)", path, zs, ze, usaf.z_min, usaf.z_max,
              (usaf.z_min + usaf.z_max) / 2 - 24, (usaf.z_min + usaf.z_max) / 2 + 24);
    } else {
        CHECK(0, "focusd 2 did not start");
    }

    sp.sched_priority = 10;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    close(fd_focus);
    stop_all();
    printf("test_focusd: %d passed, %d failed\n", passed, failed);
    return failed == 0 && passed > 0 ? 0 : 1;
}
