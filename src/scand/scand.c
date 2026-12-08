/*
 * src/scand/scand.c: the scan runner (task 13).
 *
 *     scand -c <config file> -f <frames folder> -P <progress file>
 *           [-o <log folder> -r <run-info.txt> -p <counters name>] [-N <tiles>]
 *
 * Usually started by `csctl start` (src/csctl/). What it does (docs/plan.md, "The processes",
 * Flow A steps 1, 2 and 10, "scand saves progress atomically", "scand scans in snake order",
 * "When things fail", "EDGE means something different on a blood tile"):
 *   - Runs at priority 30, SCHED_FIFO.
 *   - Takes the tiles of one stack (scand.stack, default the blood tiles) in snake order
 *     (lib/scan), and scans the first scand.tiles of them. Each scan position is one tile.
 *   - For each tile: MOVE_XY to it on staged's /dev/focus (staged answers once the stage has
 *     arrived), then one AUTOFOCUS to focusd (scand.method), covering the whole of THAT tile's
 *     own stack and centred on its middle plus the drift-tracking offset, both read from
 *     index.txt (docs/notes/decisions.md, "Option 1 is dropped" and "Drift tracking (m24)").
 *     scand stays blocked until focusd replies.
 *   - Drift tracking (task 24; lib/scan's scan_next_offset() holds the rule; decisions.md,
 *     "Drift tracking subtracts the scan's baseline"): for an OK tile, e = its fitted peak
 *     (focusd's reply) minus its stack middle. The first OK tile since a reset sets the
 *     baseline; the offset is the last OK tile's e minus the baseline, so the window follows
 *     how far focus has moved (the stage's slow drift), not each tile's own focus position.
 *     Resets (offset 0, baseline cleared): the start and a resume (the tracker is never
 *     saved), any tile whose last result was not OK, and an offset whose size would be more
 *     than half the next tile's stack range (2 um on blood tiles), which also writes an
 *     offset_reset row to the fault log (detail: the offset that was dropped, um). A fault
 *     repeat or an EDGE retry keeps the offset the tile started with. Every method gets the
 *     same centre. scand.drift_tracking = off (the default) keeps the offset at 0; = on turns
 *     tracking on. The default is off by the owner's decision (docs/notes/decisions.md, "Tracking
 *     stays on unless ..."): at the measurement drift, tracking on gave more sweeps with an
 *     out-of-stack frame than off in make scan-test, which reproduces it.
 *   - After each reply, by lib/scan's scan_decide():
 *       OK               the tile is done.
 *       LOW_SIGNAL       the tile is flagged.
 *       EDGE             on a blood tile: flagged at once (the sweep already covers the whole
 *                        stack, so the focus is not in the data). On zea or USAF: widen the
 *                        range by half on each side (same centre, range x 2) and call once
 *                        more (reason edge_retry); EDGE again flags it.
 *       CAMERA_FAULT     log camera_fault; send WAIT_CAMERA_OK to superd and wait for its
 *                        reply (it comes only after a fresh ping has been answered); then
 *                        repeat the tile from the start (reason fault_repeat), logging
 *                        scan_resumed just before that AUTOFOCUS is sent. More than 5 fault
 *                        repeats at one position stop the scan.
 *       BUSY             another client is using focusd: wait 100 ms and send the same call
 *                        again (no row: no sweep ran).
 *       ERROR, or the call itself failing (focusd gone)
 *                        a row with status call_failed, then the scan stops with a clear
 *                        error and exit code 1 (plan, "Other faults": focusd crashes).
 *   - Saves progress after every finished tile (lib/scan's scan_save_atomic(): temporary
 *     file, fsync(), rename(), fsync() of the folder), so a crash at any moment leaves a whole
 *     progress file. The file says which scan it is (config file name and text hash, seed,
 *     stack, method, tiles) and the first unfinished scan position.
 *   - On start, if the progress file exists and is for the same scan, it resumes at the first
 *     unfinished position; the first call after a restart has reason "resume". A progress file
 *     for another scan is refused (exit 1), never overwritten. A complete one: scand says so
 *     and exits 0.
 *   - With -o, writes <log folder>/scand-tile.csv (one row per AUTOFOCUS call) and
 *     <log folder>/fault-log-scand.csv (camera_fault, wait_ok_sent, wait_ok_returned,
 *     scan_resumed), docs/results-format.md. Both are rewritten whole after every call,
 *     through a temporary file and rename(), between sweeps, never during one. A resumed
 *     scand reads the rows the earlier scand wrote and keeps them, so one run has one file of
 *     each, and attempt numbers carry on. A fresh scan refuses to start if either file exists.
 *   - Each row's pings is superd's ping counter after the call minus before it (two memory
 *     reads, no message to superd).
 *   - Stops on SIGTERM or SIGINT, after the call in progress (its row and progress are saved).
 *   - With -N <tiles>, stops by itself once this many scan positions have been finished (done
 *     or flagged) in this run, exactly as after a signal: tools/run_matrix's dry run uses it
 *     to scan exactly N tiles per config, whatever the timing.
 *
 * Config keys (src/scand/README.md): scand.method, scand.tiles, scand.stack,
 * scand.drift_tracking.
 *
 * Exit code: 0 when the scan is complete (or was already), or after a stop by signal or by
 * -N; 1 on any error (the scan stopped, a file could not be written, a bad option or config).
 *
 * QNX calls (SDP docs: com.qnx.doc.neutrino.lib_ref/topic/<letter>/<name>.html):
 *   sched_setscheduler(0, SCHED_FIFO, 30)  make scand real-time at priority 30.
 *   open("/dev/focus"), devctl(fd, CS_DCMD_MOVE_XY, ...)  d/devctl.html: move the stage to a
 *       tile; staged answers when the stage has arrived. EBUSY (a z move has not ended, for
 *       example after an abandoned sweep) is tried again every 20 ms.
 *   name_open(CS_FOCUSD_NAME, 0), name_open(CS_SUPERD_NAME, 0)
 *       n/name_open.html: find focusd and superd by the names they registered.
 *   MsgSend(coid, &req, sizeof req, &rep, sizeof rep)  m/msgsend.html: send one request and
 *       stay blocked until the reply. Messages to focusd and superd have no deadline: neither
 *       is camd (CLAUDE.md hard rule 5 is for camd), focusd always ends a sweep (3 late frames,
 *       or camd killed by superd), and superd answers once camd is back.
 *   shm_open(O_RDONLY), mmap(PROT_READ)  superd's counters, read-only, for the pings column.
 *   pthread_sigmask(), sigwait()  a small thread waits for SIGTERM/SIGINT and sets a flag
 *       that the main loop reads between calls.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/scan/scan.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/store/store.h"
#include "../../lib/sweep/sweep.h"
#include "../../lib/tiles/tiles.h"

#define SCAND_PRIO        30    /* plan */
#define FAULT_REPEATS_MAX 5     /* fault repeats at one scan position before the scan stops */
#define ROWS_MAX          4096  /* rows kept for each CSV (a 128-tile scan with retries fits) */
#define ROW_LEN           192

static struct config cfg;               /* about 90 KB: kept off the stack */
static struct tiles tiles;
static struct stamp_run_info run_info;

static int fail_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("scand: ", stderr);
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

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000 };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
        ;
}

/* ---- settings ----------------------------------------------------------------------------- */

static struct {
    char    method_name[32];
    int     method;
    int64_t tiles;
    char    stack[TILES_STACK_LEN];
    int     drift_tracking;
    uint64_t seed;
} set;

static int load_settings(const char *path)
{
    int rc = config_load(&cfg, path);
    if (rc == CONFIG_OK) rc = config_seed(&cfg, &set.seed);
    /* The method of the whole scan (docs/results-format.md, "Keys that set a condition"). */
    if (rc == CONFIG_OK) rc = config_get_str(&cfg, "scand.method", "clearsweep",
                                             set.method_name, sizeof set.method_name);
    /* Scan positions: measurements 2 and 5 use 20; the default is the whole 100-tile scan
     * (plan, "Summary"). */
    if (rc == CONFIG_OK) rc = config_get_int(&cfg, "scand.tiles", 100, &set.tiles);
    /* Which stack's tiles: the blood tiles, or zea/8 or USAF/11 (one tile each). */
    if (rc == CONFIG_OK) rc = config_get_str(&cfg, "scand.stack", TILES_STACK_BLOOD, set.stack,
                                             sizeof set.stack);
    /* Drift tracking (docs/notes/decisions.md, "Drift tracking (m24)" and "Tracking stays on
     * unless ..."): off unless the config turns it on. Off by default by the owner's decision
     * ("Tracking stays on unless ..."): at the measurement drift, tracking on gave more sweeps
     * with an out-of-stack frame than off in make scan-test, which reproduces it. */
    if (rc == CONFIG_OK) rc = config_get_bool(&cfg, "scand.drift_tracking", 0,
                                              &set.drift_tracking);
    if (rc == CONFIG_OK) rc = config_finish(&cfg, "scand");
    if (rc != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg));
    set.method = sweep_method_from_name(set.method_name);
    if (!set.method)
        return fail_msg("config: %s: scand.method must be clearsweep, flowb, flowb_ramps or "
                        "stopgo, not \"%s\"", cfg.name, set.method_name);
    if (strcmp(set.stack, TILES_STACK_BLOOD) != 0 && strcmp(set.stack, TILES_STACK_ZEA) != 0 &&
        strcmp(set.stack, TILES_STACK_USAF) != 0)
        return fail_msg("config: %s: scand.stack must be tile_example, zea/8 or USAF/11, not "
                        "\"%s\"", cfg.name, set.stack);
    if (set.tiles < 1 || set.tiles > TILES_MAX)
        return fail_msg("config: %s: scand.tiles must be 1 to %d", cfg.name, TILES_MAX);
    return 0;
}

/* ---- the CSVs, kept as text rows and rewritten whole after every call ---------------------- */

static const char *outdir;
static char tile_rows[ROWS_MAX][ROW_LEN], fault_rows[ROWS_MAX][ROW_LEN];
static int tile_n, fault_n;
static const volatile uint64_t *ping_counter;

static int64_t pings_now(void)
{
    if (!ping_counter)
        return 0;
    uint64_t p = *ping_counter;
    return p <= INT64_MAX ? (int64_t)p : INT64_MAX;
}

/* One fault-log row: event name at scan position pos; detail may be NULL (empty). */
static void fault_event_detail(const char *name, int pos, const char *detail)
{
    int64_t t = now_ns();
    printf("scand: %s at scan position %d (t %lld)%s%s\n", name, pos, (long long)t,
           detail ? ": " : "", detail ? detail : "");
    fflush(stdout);
    if (fault_n < ROWS_MAX)
        snprintf(fault_rows[fault_n++], ROW_LEN, "%lld,scand,%s,%d,%s,", (long long)t, name, pos,
                 detail ? detail : "");
}

static void fault_event(const char *name, int pos)
{
    fault_event_detail(name, pos, NULL);
}

static char (*rows_now)[ROW_LEN];
static int rows_now_n;
static void write_rows(FILE *f)
{
    for (int i = 0; i < rows_now_n; i++)
        fprintf(f, "%s\n", rows_now[i]);
}

/* Write dir/file whole: dir/file.tmp first, then rename() over dir/file. */
static int write_csv(const char *file, const char *format, char (*rows)[ROW_LEN], int n)
{
    char path[1024], tmp[1040];
    if (snprintf(path, sizeof path, "%s/%s", outdir, file) >= (int)sizeof path)
        return fail_msg("log folder name too long: %s", outdir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return fail_msg("cannot create %s: %s", tmp, strerror(errno));
    char err[STAMP_ERR_LEN] = "a write to the file failed";
    int ok = stamp_write(f, format, "scand", &cfg, &run_info, err, sizeof err) == STAMP_OK;
    if (ok) {
        rows_now = rows;
        rows_now_n = n;
        write_rows(f);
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

static int write_csvs(void)
{
    if (!outdir)
        return 0;
    if (write_csv("scand-tile.csv", STAMP_SCAND_TILE, tile_rows, tile_n) != 0 ||
        write_csv("fault-log-scand.csv", STAMP_FAULT_LOG, fault_rows, fault_n) != 0)
        return -1;
    return 0;
}

/* Read the data rows of an earlier scand's CSV (a resumed scan), into rows[]. 0 if the file
 * does not exist (nothing kept), the number of rows, or -1 on a problem. The column line must
 * be cols exactly, so a file from an older scand (task 24 added a column) is refused rather
 * than mixed with new rows. */
static int read_old_rows(const char *file, const char *format, const char *cols,
                         char (*rows)[ROW_LEN])
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", outdir, file);
    FILE *f = fopen(path, "r");
    if (!f)
        return errno == ENOENT ? 0 : fail_msg("cannot read %s: %s", path, strerror(errno));
    char line[1024], want[64];
    snprintf(want, sizeof want, "# format: %s\n", format);
    int n = 0, header = 0, format_ok = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        if (strcmp(line, want) == 0)
            format_ok = 1;
        if (line[0] == '#')
            continue;
        size_t len = strlen(line);
        if (len && line[len - 1] == '\n')
            line[--len] = '\0';
        if (!header) {          /* the column line */
            header = 1;
            if (strcmp(line, cols) != 0) {
                bad = 1;
                break;
            }
            continue;
        }
        if (len == 0 || len >= ROW_LEN || n == ROWS_MAX) {
            bad = 1;
            break;
        }
        memcpy(rows[n++], line, len + 1);
    }
    fclose(f);
    if (!format_ok || bad)
        return fail_msg("%s is not a %s file scand can carry on", path, format);
    return n;
}

/* ---- staged, focusd, superd --------------------------------------------------------------- */

static int fd_focus = -1, coid_focusd = -1, coid_superd = -1;

/* MOVE_XY to tile, waiting until the stage has arrived. EOK or an error number. */
static int move_xy(int tile)
{
    int64_t give_up = now_ns() + 60 * INT64_C(1000000000);
    for (;;) {
        union cs_move_xy_msg m;
        memset(&m, 0, sizeof m);
        m.i.tile = tile;
        int rc = devctl(fd_focus, CS_DCMD_MOVE_XY, &m, sizeof m, NULL);
        if (rc == EOK)
            return EOK;
        /* EBUSY: a z move (for example an abandoned sweep's) has not ended; EINTR: we were
         * unblocked before the delay ended, and the stage still arrives. Try again. */
        if ((rc != EBUSY && rc != EINTR) || now_ns() > give_up)
            return rc;
        sleep_ms(20);
    }
}

/* ---- the stop flag ------------------------------------------------------------------------ */

static atomic_int stop_requested;

static void *stop_thread(void *arg)
{
    sigset_t *sigs = arg;
    int sig;
    if (sigwait(sigs, &sig) == 0)
        atomic_store(&stop_requested, sig);
    return NULL;
}

/* ---- the scan ------------------------------------------------------------------------------ */

static int order[TILES_MAX];

static int usage(void)
{
    fprintf(stderr, "usage: scand -c <config file> -f <frames folder> -P <progress file> "
            "[-o <log folder> -r <run-info.txt> -p <counters name>] [-N <tiles>]\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *frames = NULL, *progress_path = NULL, *runinfo = NULL,
               *pingshm = NULL;
    long stop_after = 0;   /* -N: finished positions after which this run stops; 0 = no limit */
    char *end;
    int opt;
    while ((opt = getopt(argc, argv, "c:f:P:o:r:p:N:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 'f': frames = optarg; break;
        case 'P': progress_path = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pingshm = optarg; break;
        case 'N':
            errno = 0;
            stop_after = strtol(optarg, &end, 10);
            if (errno || end == optarg || *end || stop_after < 1 || stop_after > TILES_MAX) {
                fprintf(stderr, "scand: -N takes a whole number of tiles, 1 to %d\n", TILES_MAX);
                return usage();
            }
            break;
        default: return usage();
        }
    }
    if (!conf || !frames || !progress_path || optind != argc)
        return usage();
    if ((outdir || runinfo || pingshm) && !(outdir && runinfo && pingshm)) {
        fprintf(stderr, "scand: -o, -r and -p go together\n");
        return usage();
    }

    if (load_settings(conf) != 0)
        return 1;
    char path[1024];
    snprintf(path, sizeof path, "%s/index.txt", frames);
    if (tiles_load(&tiles, path) != TILES_OK)
        return fail_msg("%s", tiles.err), 1;
    int n_order = scan_snake_order(&tiles, set.stack, order, TILES_MAX);
    if (n_order < 1)
        return fail_msg("%s has no %s tiles", path, set.stack), 1;
    if (set.tiles > n_order)
        return fail_msg("config: scand.tiles is %lld, but %s has only %d %s tiles",
                        (long long)set.tiles, path, n_order, set.stack), 1;
    const int is_blood = strcmp(set.stack, TILES_STACK_BLOOD) == 0;

    /* Which scan this is, and where it stands. */
    struct scan_progress prog;
    memset(&prog, 0, sizeof prog);
    snprintf(prog.config_file, sizeof prog.config_file, "%s", cfg.name);
    prog.config_hash = store_fnv1a(STORE_FNV_START, cfg.text, cfg.text_len);
    prog.seed = set.seed;
    snprintf(prog.stack, sizeof prog.stack, "%s", set.stack);
    snprintf(prog.method, sizeof prog.method, "%s", set.method_name);
    prog.tiles = (int)set.tiles;
    prog.next_pos = 1;
    int resumed = 0;
    char text[1024], err[SCAN_ERR_LEN];
    FILE *pf = fopen(progress_path, "r");
    if (pf) {
        size_t n = fread(text, 1, sizeof text - 1, pf);
        text[n] = '\0';
        fclose(pf);
        struct scan_progress old;
        if (scan_progress_parse(&old, text, err, sizeof err) != SCAN_OK)
            return fail_msg("%s: %s", progress_path, err), 1;
        if (!scan_progress_same_scan(&old, &prog))
            return fail_msg("%s belongs to another scan (config %s, seed %llu, %s, %s, %d "
                            "tiles); remove it to start a new scan", progress_path,
                            old.config_file, (unsigned long long)old.seed, old.stack,
                            old.method, old.tiles), 1;
        if (old.next_pos > old.tiles) {
            printf("scand: the scan in %s is already complete (%d tiles); nothing to do\n",
                   progress_path, old.tiles);
            return 0;
        }
        prog.next_pos = old.next_pos;
        resumed = 1;
    } else if (errno != ENOENT) {
        return fail_msg("cannot read %s: %s", progress_path, strerror(errno)), 1;
    }

    if (outdir) {
        if (stamp_read_run_info(&run_info, runinfo) != STAMP_OK)
            return fail_msg("run-info: %s", run_info.err), 1;
        int fd = shm_open(pingshm, O_RDONLY, 0);
        if (fd == -1)
            return fail_msg("counters %s: shm_open: %s", pingshm, strerror(errno)), 1;
        void *p = mmap(NULL, sizeof(uint64_t), PROT_READ, MAP_SHARED, fd, 0);
        close(fd);
        if (p == MAP_FAILED)
            return fail_msg("counters %s: mmap: %s", pingshm, strerror(errno)), 1;
        ping_counter = p;
        if (access(outdir, W_OK) != 0)
            return fail_msg("log folder %s: %s", outdir, strerror(errno)), 1;
        if (resumed) {
            tile_n = read_old_rows("scand-tile.csv", STAMP_SCAND_TILE, STAMP_COLS_SCAND_TILE,
                                   tile_rows);
            fault_n = read_old_rows("fault-log-scand.csv", STAMP_FAULT_LOG, STAMP_COLS_FAULT_LOG,
                                    fault_rows);
            if (tile_n < 0 || fault_n < 0)
                return 1;
        } else {
            const char *names[] = { "scand-tile.csv", "fault-log-scand.csv" };
            for (int i = 0; i < 2; i++) {
                snprintf(path, sizeof path, "%s/%s", outdir, names[i]);
                if (access(path, F_OK) == 0)
                    return fail_msg("%s exists already, and %s does not say this scan has "
                                    "started; scand never overwrites an earlier run's file",
                                    path, progress_path), 1;
            }
        }
    }

    fd_focus = open(CS_PATH_FOCUS, O_RDWR);
    if (fd_focus == -1)
        return fail_msg("%s: %s (is staged running?)", CS_PATH_FOCUS, strerror(errno)), 1;
    coid_focusd = name_open(CS_FOCUSD_NAME, 0);
    if (coid_focusd == -1)
        return fail_msg("name_open %s: %s (is focusd running?)", CS_FOCUSD_NAME,
                        strerror(errno)), 1;

    sigset_t stop_sigs;
    sigemptyset(&stop_sigs);
    sigaddset(&stop_sigs, SIGTERM);
    sigaddset(&stop_sigs, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &stop_sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;
    pthread_t stopper;
    if (pthread_create(&stopper, NULL, stop_thread, &stop_sigs) != 0)
        return fail_msg("pthread_create failed"), 1;
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = SCAND_PRIO;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1)
        return fail_msg("sched_setscheduler(SCHED_FIFO, %d): %s", SCAND_PRIO,
                        strerror(errno)), 1;

    /* The progress file exists from the start, so a scand killed during its first tile still
     * finds its own scan when it is started again. */
    if (!resumed) {
        if (scan_progress_format(&prog, text, sizeof text) != SCAN_OK ||
            scan_save_atomic(progress_path, text, strlen(text), err, sizeof err) != SCAN_OK)
            return fail_msg("saving progress: %s", err), 1;
    }
    printf("scand: %s: pid %d, priority %d; %s scan of %lld %s tiles in snake order, method "
           "%s, drift tracking %s; %s at scan position %d; progress %s; CSVs %s\n", cfg.name,
           (int)getpid(), SCAND_PRIO, resumed ? "resuming the" : "starting a",
           (long long)set.tiles, set.stack, set.method_name, set.drift_tracking ? "on" : "off",
           resumed ? "resuming" : "starting", prog.next_pos, progress_path,
           outdir ? outdir : "not written (no -o)");
    fflush(stdout);

    int first_call = 1, rc = 0, n_done = 0, n_flagged = 0, n_fault = 0, n_edge = 0;
    int stopped_by_n = 0;
    /* Drift tracking: what the previous tile ended with. A new scand (a fresh start or a
     * resume) has nothing before it, so its first offset is 0. */
    int prev_status = SCAN_PREV_NONE;
    double prev_peak = 0, prev_mid = 0;
    struct scan_track track;
    memset(&track, 0, sizeof track);
    for (int pos = prog.next_pos; pos <= set.tiles && !rc; pos++) {
        if (atomic_load(&stop_requested))
            break;
        if (stop_after > 0 && n_done + n_flagged >= stop_after) {
            stopped_by_n = 1;
            break;
        }
        int tile = order[pos - 1];
        const struct tiles_tile *t = &tiles.t[tile];
        const double mid = (t->z_min_um + t->z_max_um) / 2;      /* the stack's middle */
        double range = t->z_max_um - t->z_min_um;                /* the whole stack */
        if (range <= 0)
            range = 1.0;   /* a one-plane stack (not in the dataset): any positive range */
        /* This tile's offset, from the previous tile's last result (lib/scan). It stays the
         * same for every attempt at this position: fault repeats and EDGE retries keep the
         * offset the tile started with. */
        enum scan_offset_why why = scan_next_offset(&track,
                                                    set.drift_tracking ? prev_status
                                                                       : SCAN_PREV_NONE,
                                                    prev_peak, prev_mid, range / 2);
        const double offset = track.offset_um;
        if (why == SCAN_OFFSET_RESET_SIZE) {
            char d[32];
            snprintf(d, sizeof d, "%.6f", track.dropped_um);   /* the offset dropped */
            fault_event_detail("offset_reset", pos, d);
        }
        const double centre = mid + offset;
        int edge_retried = 0, fault_repeats = 0;
        /* Attempts carry on from an earlier scand's rows at this position. */
        int attempt = 0;
        for (int i = 0; i < tile_n; i++) {
            int p, tl, a;
            if (sscanf(tile_rows[i], "%d,%d,%d,", &p, &tl, &a) == 3 && p == pos && a > attempt)
                attempt = a;
        }
        const char *reason = (first_call && resumed) ? "resume" : "first";

        for (;;) {
            attempt++;
            int mrc = move_xy(tile);
            if (mrc != EOK) {
                fail_msg("MOVE_XY to tile %d: %s; stopping the scan at position %d", tile,
                         strerror(mrc), pos);
                rc = 1;
                break;
            }
            struct cs_af_request q;
            memset(&q, 0, sizeof q);
            q.type = CS_FOCUSD_MSG_AUTOFOCUS;
            q.method = set.method;
            q.z_centre_um = centre;
            q.z_range_um = range;
            struct cs_af_reply r;
            int64_t t_start, t_end, p0, p1;
            int busy = 0, sent;
            do {
                if (busy)
                    sleep_ms(100);   /* focusd is serving another client: try again */
                if (strcmp(reason, "fault_repeat") == 0 && !busy)
                    fault_event("scan_resumed", pos);
                memset(&r, 0, sizeof r);
                p0 = pings_now();
                t_start = now_ns();
                sent = MsgSend(coid_focusd, &q, sizeof q, &r, sizeof r);
                t_end = now_ns();
                p1 = pings_now();
                busy = sent != -1 && r.status == CS_AF_BUSY;
            } while (busy);
            first_call = 0;

            enum scan_action act = sent == -1 ? SCAN_STOP : scan_decide(r.status, is_blood,
                                                                         edge_retried);
            const char *status = (sent == -1 || r.status == CS_AF_ERROR)
                                     ? "call_failed" : sweep_af_status_name(r.status);
            const char *result = scan_tile_result_name(act);
            char sweep_id[24] = "", peak[32] = "";
            if (sent != -1 && r.sweep_id > 0)
                snprintf(sweep_id, sizeof sweep_id, "%lld", (long long)r.sweep_id);
            if (sent != -1 && r.status == CS_AF_OK)
                snprintf(peak, sizeof peak, "%.6f", r.peak_z_um);
            if (tile_n < ROWS_MAX)
                snprintf(tile_rows[tile_n++], ROW_LEN,
                         "%d,%d,%d,%s,%s,%lld,%lld,%s,%s,%s,%lld,%.6f",
                         pos, tile, attempt, reason, sweep_id, (long long)t_start,
                         (long long)t_end, status ? status : "call_failed", peak,
                         result ? result : "", (long long)(p1 - p0), offset);
            printf("scand: position %d, tile %d, attempt %d (%s): %s%s%s in %.3f s, offset "
                   "%+.3f um -> %s\n", pos, tile, attempt, reason, status ? status : "?",
                   peak[0] ? ", peak " : "", peak, (t_end - t_start) / 1e9, offset,
                   result ? result : "scan stops");
            fflush(stdout);

            if (act == SCAN_FAULT_REPEAT) {
                fault_event("camera_fault", pos);
                n_fault++;
                if (++fault_repeats > FAULT_REPEATS_MAX) {
                    fail_msg("CAMERA_FAULT %d times at scan position %d; stopping the scan",
                             fault_repeats, pos);
                    write_csvs();
                    rc = 1;
                    break;
                }
                write_csvs();   /* between sweeps: focusd has replied */
                if (coid_superd == -1)
                    coid_superd = name_open(CS_SUPERD_NAME, 0);
                struct cs_wait_ok_request w;
                struct cs_wait_ok_reply wr;
                memset(&w, 0, sizeof w);
                memset(&wr, 0, sizeof wr);
                w.type = CS_SUPERD_MSG_WAIT_CAMERA_OK;
                fault_event("wait_ok_sent", pos);
                if (coid_superd == -1 || MsgSend(coid_superd, &w, sizeof w, &wr, sizeof wr) == -1
                    || wr.status != EOK) {
                    fail_msg("WAIT_CAMERA_OK to superd failed (%s); stopping the scan at "
                             "position %d", coid_superd == -1 ? "superd not found"
                             : wr.status ? strerror(wr.status) : strerror(errno), pos);
                    write_csvs();
                    rc = 1;
                    break;
                }
                fault_event("wait_ok_returned", pos);
                /* Repeat the tile from the start (plan, "Camera crash" step 5). */
                reason = "fault_repeat";
                range = t->z_max_um - t->z_min_um > 0 ? t->z_max_um - t->z_min_um : 1.0;
                edge_retried = 0;
                continue;
            }
            if (act == SCAN_EDGE_RETRY) {
                n_edge++;
                write_csvs();
                reason = "edge_retry";
                range *= 2;     /* half the range more on each side, same centre */
                edge_retried = 1;
                continue;
            }
            if (act == SCAN_STOP) {
                fail_msg("focusd %s at scan position %d (%s); stopping the scan",
                         sent == -1 ? "could not be reached" : "replied ERROR", pos,
                         sent == -1 ? strerror(errno) : strerror(r.err));
                write_csvs();
                rc = 1;
                break;
            }
            /* Done or flagged: the CSVs, then the progress, so a crash between the two at most
             * repeats this tile (with a "resume" row), never skips it. The tile's last result
             * sets the next tile's offset. */
            if (act == SCAN_DONE) n_done++; else n_flagged++;
            prev_status = r.status;
            prev_peak = r.peak_z_um;
            prev_mid = mid;
            if (write_csvs() != 0) {
                rc = 1;
                break;
            }
            prog.next_pos = pos + 1;
            if (scan_progress_format(&prog, text, sizeof text) != SCAN_OK ||
                scan_save_atomic(progress_path, text, strlen(text), err, sizeof err) !=
                    SCAN_OK) {
                fail_msg("saving progress: %s", err);
                rc = 1;
            }
            break;
        }
    }

    if (rc == 0 && stopped_by_n)
        printf("scand: stopped after %ld finished position(s) (-N); the next start resumes at "
               "scan position %d\n", stop_after, prog.next_pos);
    else if (rc == 0 && atomic_load(&stop_requested) && prog.next_pos <= set.tiles)
        printf("scand: stopped by signal %d; the next start resumes at scan position %d\n",
               atomic_load(&stop_requested), prog.next_pos);
    else if (rc == 0)
        printf("scand: scan complete: %lld positions; this run: %d done, %d flagged, %d fault "
               "repeats, %d EDGE retries\n", (long long)set.tiles, n_done, n_flagged, n_fault,
               n_edge);
    fflush(stdout);
    return rc;
}
