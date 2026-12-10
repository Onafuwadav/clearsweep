// csctl: start a scan (scand), show its progress and superd's counters, arm a fault in camd.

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

// ASSUMPTION: camd answers FAULT within 1000 ms, even under load.
#define FAULT_DEADLINE_NS (1000 * INT64_C(1000000))
// Third capture on the armed tile, so the fault lands mid-sweep, not at its first frame.
#define AFTER_DEFAULT     3

static struct config cfg;
static struct tiles tiles;
// argv[0]: scand is looked up next to it.
static const char *self_path;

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

// Takes an option's letter and text, writes the whole number 1 to INT32_MAX into *out. Returns 0.
// Returns -1 after naming the option for anything else (junk, out of range, overflow).
static int parse_count(int letter, const char *text, int64_t *out)
{
    char *end;
    errno = 0;
    long long v = strtoll(text, &end, 10);
    if (end == text || *end || errno == ERANGE || v < 1 || v > INT32_MAX) {
        fprintf(stderr, "csctl: -%c takes a whole number, 1 to %d\n", letter, INT32_MAX);
        return -1;
    }
    *out = v;
    return 0;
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

// args after "start" -> scand running detached in its own session; 0 once it reports it started.
// 1 if scand exits first or says nothing within 10 s; 2 on bad options.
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

    // Read only to print them, so the operator sees which scan starts.
    char method[32], stack[TILES_STACK_LEN];
    int64_t ntiles;
    if (config_load(&cfg, conf) != CONFIG_OK ||
        config_get_str(&cfg, "scand.method", "clearsweep", method, sizeof method) != CONFIG_OK ||
        config_get_int(&cfg, "scand.tiles", 100, &ntiles) != CONFIG_OK ||
        config_get_str(&cfg, "scand.stack", TILES_STACK_BLOOD, stack, sizeof stack) != CONFIG_OK)
        return fail("config: %s%s", config_error(&cfg), "");

    static char scand_default[1024], out_default[1100];
    if (!scand) {
        // Default: the scand that was installed alongside this csctl.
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
        // New session: scand must outlive this terminal and csctl; output goes to the -L file.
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
    // Poll for up to 10 s (1000 x 10 ms) for scand's start line or its early exit.
    // waitpid(WNOHANG) sees an exit without blocking, so a start-up error is reported at once.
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

// args after "status" -> prints the scan's progress and superd's counters; 0.
// 1 if the progress file cannot be parsed or the counters cannot be mapped.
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
    // superd's counters live in shared memory; read-only, so csctl cannot disturb them.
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

// config value of csctl.fault -> CS_FAULT_* kind; 0 for "none" or an unknown name.
static int kind_from_name(const char *s)
{
    if (strcmp(s, "crash") == 0) return CS_FAULT_CRASH;
    if (strcmp(s, "hang_before") == 0) return CS_FAULT_HANG_BEFORE;
    if (strcmp(s, "hang_holding") == 0) return CS_FAULT_HANG_HOLDING;
    return 0;
}
// args after "fault" -> FAULT armed in camd for one tile (or any); 0 once camd accepts it.
// 1 on a bad config, frames index or scan position, or if camd refuses or misses its deadline.
static int cmd_fault(int argc, char **argv)
{
    const char *conf = NULL, *frames = NULL, *stack = TILES_STACK_BLOOD;
    char stack_buf[TILES_STACK_LEN];
    int64_t pos = 0, after = AFTER_DEFAULT;
    int opt;
    optind = 1;
    // Accepted: "crash", "hang N before|holding", then options; or options only (-c).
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
        case 't': if (parse_count('t', optarg, &pos) != 0) return usage(); break;
        case 'S': stack = optarg; break;
        case 'a': if (parse_count('a', optarg, &after) != 0) return usage(); break;
        default: return usage();
        }
    }
    if (optind != argc || (conf && kind) || (!conf && !kind))
        return usage();

    if (conf) {
        // ASSUMPTION: defaults csctl.fault = none, csctl.fault_scan_pos = 10, csctl.hang_s = 5 s.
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
    // camd's resource manager: FAULT goes as a devctl() on this connection.
    int fd = open(CS_PATH_CAM, O_RDWR);
    if (fd == -1)
        return fail("%s: %s (is camd running?)", CS_PATH_CAM, strerror(errno));
    uint64_t ns = (uint64_t)FAULT_DEADLINE_NS;
    int rc;
    // TimerTimeout() bounds the next kernel call, the devctl(); the open() above has no deadline,
    // and a camd hung there is bounded by superd's ping and kill.
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
        == -1)
        // TimerTimeout() failed, so the devctl() would have no deadline: do not send it.
        rc = errno;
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
    // Each command parses only the arguments after its own name.
    if (strcmp(argv[1], "start") == 0)
        return cmd_start(argc - 1, argv + 1);
    if (strcmp(argv[1], "status") == 0)
        return cmd_status(argc - 1, argv + 1);
    if (strcmp(argv[1], "fault") == 0)
        return cmd_fault(argc - 1, argv + 1);
    return usage();
}
