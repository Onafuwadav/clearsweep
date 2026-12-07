/*
 * src/superd/superd.c: the supervisor. Task 11 builds its loader part only: load the frame
 * store, then start camd. Supervision (restarts, pings, WAIT_CAMERA_OK, priority 60) is task 13.
 *
 *     superd -c <config file> -f <frames folder> -l <stacks.conf> [-s <store name>]
 *            [-x <camd program>] [-o <log folder> -r <run-info.txt> -p <ping shm>]
 *
 * What it does (docs/plan.md, "Frames sit in shared memory, built once by superd", "superd is
 * camd's parent", Flow E step 3):
 *   1. Reads the config (it knows no superd.* key yet, so any superd.* or unknown run.* key is
 *      refused, as in every process), then plans the store with lib/store from
 *      <frames folder>/index.txt and stacks.conf (src/superd/stacks.conf lists every stack).
 *   2. If a store of that name already exists, is ready, passes store_check() and was built
 *      from the same index.txt and stacks.conf text (its source_hash), superd uses it as it
 *      is: the plan builds the store once and every run in a batch sees the same one.
 *      Otherwise it removes the name (anyone still mapping the old object keeps it until they
 *      unmap it) and builds a new one: create the object, size it, map it read-write, copy
 *      every frame in with lib/store's store_fill(), which sets the ready flag last, then
 *      unmap it. superd is the only process that ever maps the store writable, and only here.
 *   3. Starts camd with posix_spawn(), passing -c, -s and, if given, -o, -r and -p.
 *   4. Waits. When camd exits it says so (restarting it is task 13). On SIGTERM or SIGINT it
 *      sends camd SIGTERM, so camd writes its log, waits up to 10 s for it (then SIGKILL), and
 *      exits. The store is left in place for the next run; it lasts until the guest restarts
 *      or someone removes it.
 *
 * Exit code: 0 after a clean stop (camd exited 0, or had already exited); 1 on any error.
 *
 * QNX and POSIX calls (SDP docs: com.qnx.doc.neutrino.lib_ref/topic/<letter>/<name>.html):
 *   shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0444)
 *       create a new named shared-memory object; fails if the name exists. Mode 0444: once
 *       superd closes its own descriptor, no process can open the object for writing.
 *   ftruncate(fd, size)  give the object its size (all zero bytes at first).
 *   mmap(PROT_READ | PROT_WRITE, MAP_SHARED), munmap()
 *       map it into superd so it can be filled; MAP_SHARED means the bytes are the object's,
 *       not a private copy.
 *   shm_open(name, O_RDONLY), fstat()  open an existing store to check it.
 *   shm_unlink(name)  remove the name; the memory is freed once nobody maps it.
 *   posix_spawn(), posix_spawnattr_setsigmask()
 *       start camd as superd's child with an empty signal mask (superd's own mask blocks the
 *       stop signals, and a child would otherwise inherit that).
 *   sigaction(), pthread_sigmask(), sigwait()
 *       wait for SIGTERM, SIGINT or SIGCHLD (a child ended) as plain events, with nothing
 *       running in a signal handler.
 *   waitpid(), kill()  collect camd's exit; stop it.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/store/store.h"

extern char **environ;

static struct config cfg;               /* about 90 KB: kept off the stack */
static struct store_plan plan;          /* about 300 KB */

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

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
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

/* Start camd; its pid, or -1. */
static pid_t start_camd(const char *camd, const char *conf, const char *store_name,
                        const char *outdir, const char *runinfo, const char *pingshm)
{
    char *args[12];
    int n = 0;
    args[n++] = (char *)camd;
    args[n++] = "-c"; args[n++] = (char *)conf;
    args[n++] = "-s"; args[n++] = (char *)store_name;
    if (outdir) {
        args[n++] = "-o"; args[n++] = (char *)outdir;
        args[n++] = "-r"; args[n++] = (char *)runinfo;
        args[n++] = "-p"; args[n++] = (char *)pingshm;
    }
    args[n] = NULL;

    posix_spawnattr_t attr;
    sigset_t none;
    sigemptyset(&none);
    pid_t pid = -1;
    int rc = posix_spawnattr_init(&attr);
    if (rc == 0) rc = posix_spawnattr_setsigmask(&attr, &none);
    if (rc == 0) rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    if (rc == 0) rc = posix_spawn(&pid, camd, NULL, &attr, args, environ);
    posix_spawnattr_destroy(&attr);
    if (rc != 0) {
        fail_msg("posix_spawn %s: %s", camd, strerror(rc));
        return -1;
    }
    return pid;
}

static void describe_exit(pid_t pid, int st)
{
    if (WIFEXITED(st))
        printf("superd: camd (pid %d) exited with code %d\n", (int)pid, WEXITSTATUS(st));
    else if (WIFSIGNALED(st))
        printf("superd: camd (pid %d) was ended by signal %d\n", (int)pid, WTERMSIG(st));
    fflush(stdout);
}

/* A no-op handler, so SIGCHLD is not "ignored" and stays pending for sigwait(). */
static void on_sigchld(int sig) { (void)sig; }

static int usage(void)
{
    fprintf(stderr, "usage: superd -c <config file> -f <frames folder> -l <stacks.conf> "
            "[-s <store name>] [-x <camd program>] "
            "[-o <log folder> -r <run-info.txt> -p <ping counter shm name>]\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *frames = NULL, *stacks = NULL, *store_name = CS_STORE_NAME,
               *camd = NULL, *outdir = NULL, *runinfo = NULL, *pingshm = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:f:l:s:x:o:r:p:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 'f': frames = optarg; break;
        case 'l': stacks = optarg; break;
        case 's': store_name = optarg; break;
        case 'x': camd = optarg; break;
        case 'o': outdir = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pingshm = optarg; break;
        default: return usage();
        }
    }
    if (!conf || !frames || !stacks || optind != argc)
        return usage();
    if ((outdir || runinfo || pingshm) && !(outdir && runinfo && pingshm)) {
        fprintf(stderr, "superd: -o, -r and -p go together\n");
        return usage();
    }
    /* Default camd program: "camd" in the same folder as superd. */
    static char camd_default[1024];
    if (!camd) {
        const char *slash = strrchr(argv[0], '/');
        int dirlen = slash ? (int)(slash - argv[0]) : 1;
        snprintf(camd_default, sizeof camd_default, "%.*s/camd", dirlen, slash ? argv[0] : ".");
        camd = camd_default;
    }

    if (config_load(&cfg, conf) != CONFIG_OK || config_finish(&cfg, "superd") != CONFIG_OK)
        return fail_msg("config: %s", config_error(&cfg)), 1;

    double t_start = now_s();
    if (store_plan_load(&plan, frames, stacks) != STORE_OK)
        return fail_msg("%s", plan.err), 1;
    const char *how;
    if (existing_store_matches(store_name)) {
        how = "reused (already loaded from the same files)";
    } else {
        if (build_store(store_name) != 0)
            return 1;
        how = "built";
    }
    printf("superd: frame store %s %s: %u frames of %ux%u from %s, %u tiles numbered, "
           "%llu bytes, in %.1f s\n", store_name, how, plan.h.frame_count, plan.h.width,
           plan.h.height, stacks, plan.h.tile_count, (unsigned long long)plan.h.total_bytes,
           now_s() - t_start);
    fflush(stdout);

    /* The stop signals and SIGCHLD become plain events for sigwait(). */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigchld;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGCHLD, &sa, NULL);
    sigset_t sigs;
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGCHLD);
    if (pthread_sigmask(SIG_BLOCK, &sigs, NULL) != 0)
        return fail_msg("pthread_sigmask failed"), 1;

    pid_t pid = start_camd(camd, conf, store_name, outdir, runinfo, pingshm);
    if (pid == -1)
        return 1;
    printf("superd: started camd (%s), pid %d\n", camd, (int)pid);
    fflush(stdout);

    int rc = 0;
    for (;;) {
        int sig;
        if (sigwait(&sigs, &sig) != 0)
            continue;
        if (sig == SIGCHLD) {
            int st;
            if (pid > 0 && waitpid(pid, &st, WNOHANG) == pid) {
                describe_exit(pid, st);
                pid = -1;   /* not restarted: supervision is task 13 */
            }
            continue;
        }
        /* SIGTERM or SIGINT: stop camd (it writes its log), then stop. */
        if (pid > 0) {
            kill(pid, SIGTERM);
            int st = 0, done = 0;
            for (int i = 0; i < 1000 && !done; i++) {
                if (waitpid(pid, &st, WNOHANG) == pid)
                    done = 1;
                else
                    usleep(10000);
            }
            if (!done) {
                printf("superd: camd did not stop within 10 s; sending SIGKILL\n");
                kill(pid, SIGKILL);
                waitpid(pid, &st, 0);
            }
            describe_exit(pid, st);
            rc = (done && WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : 1;
        }
        break;
    }
    printf("superd: stopped; frame store %s left in place\n", store_name);
    return rc;
}
