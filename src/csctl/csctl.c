/*
 * src/csctl/csctl.c: the ClearSweep command line (task 13): start a scan, show its status,
 * inject a fault into camd (docs/plan.md, "The processes" (tools), "Fault injection for the
 * demo").
 *
 *   csctl start -c <config> -f <frames folder> -P <progress file>
 *               [-o <log folder> -r <run-info.txt> -p <counters name>] [-x <scand program>]
 *               [-L <scand output file>]
 *       Starts scand in the background, detached from this terminal, with the same options,
 *       and returns once scand has said it has started (or prints scand's error and exits 1).
 *       The scan's tiles, method and stack are the config's scand.tiles, scand.method and
 *       scand.stack, so the stamp of every CSV records them; csctl prints them. If the
 *       progress file is for this scan and unfinished, scand resumes it. scand's output goes
 *       to -L, default <progress file>.out (appended). scand's program defaults to "scand"
 *       in csctl's own folder.
 *
 *   csctl status -P <progress file> [-p <counters name>]
 *       The scan in the progress file (which scan, the next scan position) and superd's
 *       counters: pings sent, camd restarts, the longest ping wait, camd's pid. -p defaults to
 *       CS_PINGS_NAME.
 *
 *   csctl fault crash [-t <scan position> -f <frames folder> [-S <stack>]] [-a <n>]
 *   csctl fault hang <N> before|holding [-t <scan position> -f <frames folder> [-S <stack>]]
 *               [-a <n>]
 *   csctl fault -c <config> -f <frames folder> [-a <n>]
 *       Arms a fault in the running camd with FAULT (include/clearsweep.h, "camd: fault
 *       injection"): crash = abort(); hang N before = stop receiving for N seconds; hang N
 *       holding = hold a request unanswered for N seconds. It fires during the sweep on the
 *       armed tile, on focusd's n-th capture there (-a, default 3), so it lands mid-sweep.
 *         -t  the scan position (from 1) to arm it for. csctl turns it into the tile number
 *             with the same snake order scand uses (lib/scan) over the frames' index.txt (-f),
 *             for the stack -S (default tile_example). Without -t: the next sweep, any tile.
 *         -c  read the fault from the config instead: csctl.fault (none, crash, hang_before
 *             or hang_holding), csctl.fault_scan_pos and csctl.hang_s, and scand.stack for the
 *             order; csctl.fault = none arms nothing.
 *       FAULT is sent with a 1 s TimerTimeout() deadline, as every message to camd (CLAUDE.md
 *       hard rule 5). A camd restarted after the fault has no armed fault, so one FAULT gives
 *       at most one fault.
 *
 * Config keys (src/csctl/README.md): csctl.fault (default none), csctl.fault_scan_pos (10),
 * csctl.hang_s (5).
 *
 * Exit code: 0 on success, 1 on any error, 2 on a usage error.
 *
 * QNX and POSIX calls (SDP docs: com.qnx.doc.neutrino.lib_ref/topic/<letter>/<name>.html):
 *   fork(), setsid(), execv()  start scand as a new process in its own session, so it is not
 *       tied to this terminal and lives on after csctl exits.
 *   waitpid(pid, WNOHANG)  see whether scand has already exited (a start-up error).
 *   open("/dev/cam0"), devctl(fd, CS_DCMD_FAULT, ...)  send FAULT to camd.
 *   TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
 *       t/timertimeout.html: a deadline on that devctl(): ETIMEDOUT if camd has not answered
 *       within 1 s (for example because it is hung). Its return value is checked.
 *   shm_open(O_RDONLY), mmap(PROT_READ)  superd's counters, read-only.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/scan/scan.h"
#include "../../lib/tiles/tiles.h"

#define FAULT_DEADLINE_NS (1000 * INT64_C(1000000))   /* 1 s for camd to answer FAULT */
#define AFTER_DEFAULT     3        /* fire on focusd's 3rd capture on the tile: mid-sweep */

static struct config cfg;
static struct tiles tiles;
static const char *self_path;   /* argv[0]: csctl's own path */

static int usage(void)
{
    fprintf(stderr,
            "usage: csctl start -c <config> -f <frames folder> -P <progress file>\n"
            "                   [-o <log folder> -r <run-info.txt> -p <counters name>] "
            "[-x <scand>] [-L <output file>]\n"
            "       csctl status -P <progress file> [-p <counters name>]\n"
            "       csctl fault crash [-t <scan position> -f <frames folder> [-S <stack>]] "
            "[-a <n>]\n"
            "       csctl fault hang <seconds> before|holding [-t <scan position> -f <frames "
            "folder> [-S <stack>]] [-a <n>]\n"
            "       csctl fault -c <config> -f <frames folder> [-a <n>]\n");
    return 2;
}

static int fail(const char *fmt, const char *a, const char *b)
{
    fprintf(stderr, "csctl: ");
    fprintf(stderr, fmt, a, b);
    fputc('\n', stderr);
    return 1;
}

static long read_text(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return (long)n;
}

/* ---- start ----------------------------------------------------------------------------------- */

static int cmd_start(int argc, char **argv)
{
    const char *conf = NULL, *frames = NULL, *progress = NULL, *outdir = NULL, *runinfo = NULL,
               *pings = NULL, *scand = NULL, *outfile = NULL;
    int opt;
    optind = 1;
    while ((opt = getopt(argc, argv, "c:f:P:o:r:p:x:L:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 'f': frames = optarg; break;
        case 'P': progress = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pings = optarg; break;
        case 'x': scand = optarg; break;
        case 'L': outfile = optarg; break;
        default: return usage();
        }
    }
    if (!conf || !frames || !progress || optind != argc)
        return usage();

    /* What the scan is: scand's own keys, read here only to print them. */
    char method[32], stack[TILES_STACK_LEN];
    int64_t ntiles;
    if (config_load(&cfg, conf) != CONFIG_OK ||
        config_get_str(&cfg, "scand.method", "clearsweep", method, sizeof method) != CONFIG_OK ||
        config_get_int(&cfg, "scand.tiles", 100, &ntiles) != CONFIG_OK ||
        config_get_str(&cfg, "scand.stack", TILES_STACK_BLOOD, stack, sizeof stack) != CONFIG_OK)
        return fail("config: %s%s", config_error(&cfg), "");

    static char scand_default[1024], out_default[1100];
    if (!scand) {
        /* "scand" in the same folder as csctl. */
        const char *slash = strrchr(self_path, '/');
        int dirlen = slash ? (int)(slash - self_path) : 1;
        snprintf(scand_default, sizeof scand_default, "%.*s/scand", dirlen,
                 slash ? self_path : ".");
        scand = scand_default;
    }
    if (!outfile) {
        snprintf(out_default, sizeof out_default, "%s.out", progress);
        outfile = out_default;
    }

    char *args[16];
    int n = 0;
    args[n++] = (char *)scand;
    args[n++] = "-c"; args[n++] = (char *)conf;
    args[n++] = "-f"; args[n++] = (char *)frames;
    args[n++] = "-P"; args[n++] = (char *)progress;
    if (outdir) { args[n++] = "-o"; args[n++] = (char *)outdir; }
    if (runinfo) { args[n++] = "-r"; args[n++] = (char *)runinfo; }
    if (pings) { args[n++] = "-p"; args[n++] = (char *)pings; }
    args[n] = NULL;

    struct stat st;
    off_t out_start = stat(outfile, &st) == 0 ? st.st_size : 0;
    fflush(stdout);
    pid_t pid = fork();
    if (pid == -1)
        return fail("fork: %s%s", strerror(errno), "");
    if (pid == 0) {
        /* The child: its own session (no terminal), output appended to the output file. */
        setsid();
        int fd = open(outfile, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd == -1)
            _exit(127);
        int null = open("/dev/null", O_RDONLY);
        if (null != -1)
            dup2(null, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        execv(args[0], args);
        fprintf(stderr, "csctl: cannot run %s: %s\n", args[0], strerror(errno));
        _exit(127);
    }
    printf("csctl: started scand (pid %d): %s, %lld %s tiles, method %s; output in %s\n",
           (int)pid, cfg.name, (long long)ntiles, stack, method, outfile);
    fflush(stdout);
    /* Wait up to 10 s for scand to say it has started, or to exit (an error). */
    static char buf[1 << 16];
    for (int i = 0; i < 1000; i++) {
        int status;
        if (waitpid(pid, &status, WNOHANG) == pid) {
            long len = read_text(outfile, buf, sizeof buf);
            const char *from = len > (long)out_start ? buf + out_start : "";
            fprintf(stderr, "csctl: scand exited at once (%s %d):\n%s",
                    WIFEXITED(status) ? "code" : "signal",
                    WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status), from);
            return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
        }
        long len = read_text(outfile, buf, sizeof buf);
        if (len > (long)out_start && strstr(buf + out_start, " scan of ")) {
            printf("csctl: scand is running\n");
            return 0;
        }
        usleep(10000);
    }
    fprintf(stderr, "csctl: scand (pid %d) has not said it started within 10 s; see %s\n",
            (int)pid, outfile);
    return 1;
}

/* ---- status ---------------------------------------------------------------------------------- */

static int cmd_status(int argc, char **argv)
{
    const char *progress = NULL, *pings = CS_PINGS_NAME;
    int opt;
    optind = 1;
    while ((opt = getopt(argc, argv, "P:p:")) != -1) {
        switch (opt) {
        case 'P': progress = optarg; break;
        case 'p': pings = optarg; break;
        default: return usage();
        }
    }
    if (!progress || optind != argc)
        return usage();
    int rc = 0;
    char text[1024], err[SCAN_ERR_LEN];
    struct scan_progress p;
    if (read_text(progress, text, sizeof text) < 0) {
        printf("scan: no progress file %s (no scan started)\n", progress);
    } else if (scan_progress_parse(&p, text, err, sizeof err) != SCAN_OK) {
        printf("scan: %s: %s\n", progress, err);
        rc = 1;
    } else {
        printf("scan: config %s, seed %llu, %s, method %s, %d scan positions\n", p.config_file,
               (unsigned long long)p.seed, p.stack, p.method, p.tiles);
        if (p.next_pos > p.tiles)
            printf("scan: complete (%d of %d positions finished)\n", p.tiles, p.tiles);
        else
            printf("scan: %d of %d positions finished; next is position %d\n", p.next_pos - 1,
                   p.tiles, p.next_pos);
    }
    int fd = shm_open(pings, O_RDONLY, 0);
    struct stat st;
    if (fd == -1 || fstat(fd, &st) != 0 ||
        (size_t)st.st_size < sizeof(struct cs_superd_counters)) {
        printf("superd: no counters %s (is superd running?)\n", pings);
        if (fd != -1) close(fd);
        return rc;
    }
    const volatile struct cs_superd_counters *c =
        mmap(NULL, sizeof *c, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (c == MAP_FAILED) {
        printf("superd: counters %s: mmap: %s\n", pings, strerror(errno));
        return 1;
    }
    printf("superd: %llu pings sent, %llu camd restarts, longest ping wait %.3f ms, camd pid "
           "%lld%s\n", (unsigned long long)c->pings, (unsigned long long)c->restarts,
           c->ping_wait_max_ns / 1e6, (long long)c->camd_pid,
           c->camd_pid == 0 ? " (not running)" : "");
    return rc;
}

/* ---- fault ----------------------------------------------------------------------------------- */

static int kind_from_name(const char *s)
{
    if (strcmp(s, "crash") == 0) return CS_FAULT_CRASH;
    if (strcmp(s, "hang_before") == 0) return CS_FAULT_HANG_BEFORE;
    if (strcmp(s, "hang_holding") == 0) return CS_FAULT_HANG_HOLDING;
    return 0;
}

static int cmd_fault(int argc, char **argv)
{
    const char *conf = NULL, *frames = NULL, *stack = TILES_STACK_BLOOD;
    char stack_buf[TILES_STACK_LEN];
    int64_t pos = 0, after = AFTER_DEFAULT;
    int opt;
    optind = 1;
    /* Words first (crash | hang N before|holding), options after them, or only options. */
    int kind = 0, w = 1;
    double hang_s = 0;
    if (w < argc && argv[w][0] != '-') {
        if (strcmp(argv[w], "crash") == 0) {
            kind = CS_FAULT_CRASH;
            w++;
        } else if (strcmp(argv[w], "hang") == 0 && w + 2 < argc) {
            char *end;
            hang_s = strtod(argv[w + 1], &end);
            if (*end || !isfinite(hang_s))
                return usage();
            if (strcmp(argv[w + 2], "before") == 0)
                kind = CS_FAULT_HANG_BEFORE;
            else if (strcmp(argv[w + 2], "holding") == 0)
                kind = CS_FAULT_HANG_HOLDING;
            else
                return usage();
            w += 3;
        } else {
            return usage();
        }
    }
    optind = w;
    while ((opt = getopt(argc, argv, "c:f:t:S:a:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 'f': frames = optarg; break;
        case 't': pos = atoll(optarg); if (pos < 1) return usage(); break;
        case 'S': stack = optarg; break;
        case 'a': after = atoll(optarg); if (after < 1) return usage(); break;
        default: return usage();
        }
    }
    if (optind != argc || (conf && kind) || (!conf && !kind))
        return usage();

    if (conf) {
        /* The fault of a measurement-5 config (docs/results-format.md, "Keys that set a
         * condition"). Defaults: none; scan position 10 (plan: tile 10 of 20); 5 s (plan's
         * "csctl fault hang 5"). */
        char name[32];
        int rc = config_load(&cfg, conf);
        if (rc == CONFIG_OK) rc = config_get_str(&cfg, "csctl.fault", "none", name, sizeof name);
        if (rc == CONFIG_OK) rc = config_get_int(&cfg, "csctl.fault_scan_pos", 10, &pos);
        if (rc == CONFIG_OK) rc = config_get_double(&cfg, "csctl.hang_s", 5.0, &hang_s);
        if (rc == CONFIG_OK) rc = config_get_str(&cfg, "scand.stack", TILES_STACK_BLOOD,
                                                 stack_buf, sizeof stack_buf);
        if (rc == CONFIG_OK) rc = config_finish(&cfg, "csctl");
        if (rc != CONFIG_OK)
            return fail("config: %s%s", config_error(&cfg), "");
        stack = stack_buf;
        if (strcmp(name, "none") == 0) {
            printf("csctl: %s: csctl.fault = none; nothing armed\n", cfg.name);
            return 0;
        }
        kind = kind_from_name(name);
        if (!kind)
            return fail("config: %s: csctl.fault must be none, crash, hang_before or "
                        "hang_holding, not \"%s\"", cfg.name, name);
        if (pos < 1)
            return fail("config: %s: csctl.fault_scan_pos must be 1 or more%s", cfg.name, "");
        if (kind == CS_FAULT_CRASH)
            hang_s = 0;
        if (!frames)
            return usage();
    }
    if (kind != CS_FAULT_CRASH && !(hang_s >= 0.001 && hang_s <= 3600))
        return fail("a hang lasts 0.001 to 3600 s%s%s", "", "");

    int tile = CS_FAULT_ANY_TILE;
    if (pos > 0) {
        if (!frames)
            return usage();
        char path[1024];
        snprintf(path, sizeof path, "%s/index.txt", frames);
        if (tiles_load(&tiles, path) != TILES_OK)
            return fail("%s%s", tiles.err, "");
        int order[TILES_MAX];
        int n = scan_snake_order(&tiles, stack, order, TILES_MAX);
        if (n < 1)
            return fail("%s has no %s tiles", path, stack);
        if (pos > n)
            return fail("scan position beyond the %s tiles in %s", stack, path);
        tile = order[pos - 1];
    }

    struct cs_fault_in f;
    memset(&f, 0, sizeof f);
    f.kind = kind;
    f.tile = tile;
    f.hang_ns = kind == CS_FAULT_CRASH ? 0 : llround(hang_s * 1e9);
    f.after_captures = (int32_t)after;
    int fd = open(CS_PATH_CAM, O_RDWR);
    if (fd == -1)
        return fail("%s: %s (is camd running?)", CS_PATH_CAM, strerror(errno));
    uint64_t ns = (uint64_t)FAULT_DEADLINE_NS;
    int rc;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
        == -1)
        rc = errno;   /* no deadline: do not send */
    else
        rc = devctl(fd, CS_DCMD_FAULT, &f, sizeof f, NULL);
    close(fd);
    if (rc != EOK)
        return fail("FAULT to camd: %s%s", strerror(rc), "");
    const char *names[] = { "", "crash", "hang_before", "hang_holding" };
    char where[96];
    if (tile == CS_FAULT_ANY_TILE)
        snprintf(where, sizeof where, "the next sweep on any tile");
    else
        snprintf(where, sizeof where, "scan position %lld (tile %d)", (long long)pos, tile);
    printf("csctl: armed %s", names[kind]);
    if (kind != CS_FAULT_CRASH)
        printf(" for %.3f s", hang_s);
    printf(" in camd, for %s, on focusd's capture %lld there\n", where, (long long)after);
    return 0;
}

int main(int argc, char **argv)
{
    self_path = argv[0];
    if (argc < 2)
        return usage();
    /* Each command parses the arguments after its own name. */
    if (strcmp(argv[1], "start") == 0)
        return cmd_start(argc - 1, argv + 1);
    if (strcmp(argv[1], "status") == 0)
        return cmd_status(argc - 1, argv + 1);
    if (strcmp(argv[1], "fault") == 0)
        return cmd_fault(argc - 1, argv + 1);
    return usage();
}
