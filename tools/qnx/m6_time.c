// m6_time: each C focus metric timed on 1,000 frames of superd's frame store -> m6-qnx-time CSV.

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/config/config.h"
#include "../../lib/focus/focus.h"
#include "../../lib/stamp/stamp.h"
#include "../../lib/store/store.h"

// focusd's priority and core, so each call runs as it would inside a sweep
#define M6_PRIO      50
#define M6_CPU_MASK  0x1u
// Timed frames per metric: store slots 0 .. M6_FRAMES-1
#define M6_FRAMES    1000
// Untimed calls per metric before its timed pass, on the last frames, so the timed pass's first
// frames are not left in the cache by them
#define M6_WARMUP    20
#define M6_FILE      "m6-qnx-time.csv"

// The four C metrics, in the order they are timed and written.
static const enum focus_metric metrics[] = {
    FOCUS_BRENNER, FOCUS_TENENGRAD, FOCUS_NORMVAR, FOCUS_LAPLACIAN,
};
#define M6_N_METRICS ((int)(sizeof metrics / sizeof metrics[0]))

// The config is about 90 KB: these are kept off the stack
static struct config cfg;
static struct stamp_run_info ri;
// Each call's time, ns, by metric then frame
static int64_t call_ns[M6_N_METRICS][M6_FRAMES];

static const void *store;
static size_t store_len;
static const volatile uint64_t *ping_counter;

// Returns CLOCK_MONOTONIC in ns, or -1 if the clock cannot be read.
static int64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return -1;
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

// Takes the store's shared-memory name; maps it read-only and checks it; returns 0.
// Returns -1, with a message, if it cannot be opened or mapped or store_check() refuses it.
static int map_store(const char *name)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1) {
        fprintf(stderr, "m6_time: frame store %s: shm_open: %s (has superd loaded it?)\n", name,
                strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) == -1 || st.st_size <= 0) {
        close(fd);
        fprintf(stderr, "m6_time: frame store %s: cannot read its size, or it is empty\n", name);
        return -1;
    }
    store_len = (size_t)st.st_size;
    void *p = mmap(NULL, store_len, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        fprintf(stderr, "m6_time: frame store %s: mmap: %s\n", name, strerror(errno));
        return -1;
    }
    char err[STORE_ERR_LEN];
    if (store_check(p, store_len, err, sizeof err) != STORE_OK) {
        fprintf(stderr, "m6_time: frame store %s: refused: %s\n", name, err);
        return -1;
    }
    store = p;
    return 0;
}

// Takes the ping counter's shared-memory name; maps its 8 bytes read-only; returns 0.
// Returns -1, with a message, if it cannot be opened or mapped.
static int map_ping_counter(const char *name)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1) {
        fprintf(stderr, "m6_time: ping counter %s: shm_open: %s\n", name, strerror(errno));
        return -1;
    }
    void *p = mmap(NULL, sizeof(uint64_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        fprintf(stderr, "m6_time: ping counter %s: mmap: %s\n", name, strerror(errno));
        return -1;
    }
    ping_counter = p;
    return 0;
}

// Takes the checked store's header; prints which tiles the timed slots hold; returns 0.
// Returns -1, with a message, if they are too few, not focusd-sized, or end inside a stack.
static int check_frames(const struct cs_store_header *h)
{
    if (h->frame_count < M6_FRAMES) {
        fprintf(stderr, "m6_time: the store holds %u frames, fewer than %d\n", h->frame_count,
                M6_FRAMES);
        return -1;
    }
    if (h->width != FOCUS_FRAME_W || h->height != FOCUS_FRAME_H) {
        fprintf(stderr, "m6_time: the store's frames are %u x %u, not %d x %d\n", h->width,
                h->height, FOCUS_FRAME_W, FOCUS_FRAME_H);
        return -1;
    }
    // A stack cut short would leave part of a tile out; slots are in tile order.
    if (h->frame_count > M6_FRAMES && h->frames[M6_FRAMES].tile == h->frames[M6_FRAMES - 1].tile) {
        fprintf(stderr, "m6_time: slot %d is not the last plane of tile %d\n", M6_FRAMES - 1,
                h->frames[M6_FRAMES - 1].tile);
        return -1;
    }
    int stacks = 1;
    for (int i = 1; i < M6_FRAMES; i++)
        stacks += h->frames[i].tile != h->frames[i - 1].tile;
    printf("m6_time: frames: store slots 0 to %d, %d whole stacks, tiles %d to %d\n",
           M6_FRAMES - 1, stacks, h->frames[0].tile, h->frames[M6_FRAMES - 1].tile);
    return 0;
}

// Takes a metric's index into metrics[]; runs its warm-up, then times it on every frame into
// call_ns. Returns the number of failed calls or clock reads (0 if all passed).
static int time_metric(int k)
{
    enum focus_metric m = metrics[k];
    const char *name = focus_metric_name(m);
    // Kept so the scores are used; read nowhere else
    volatile double sink = 0;
    int failed = 0;
    for (int i = M6_FRAMES - M6_WARMUP; i < M6_FRAMES; i++) {
        double score = NAN;
        if (focus_score(m, store_pixels(store, i), FOCUS_FRAME_W, FOCUS_FRAME_H, &score)
                != FOCUS_OK || !isfinite(score))
            failed++;
        sink += score;
    }
    for (int i = 0; i < M6_FRAMES; i++) {
        const uint8_t *img = store_pixels(store, i);
        double score = NAN;
        int64_t t0 = now_ns();
        int rc = focus_score(m, img, FOCUS_FRAME_W, FOCUS_FRAME_H, &score);
        int64_t t1 = now_ns();
        call_ns[k][i] = t1 - t0;
        if (rc != FOCUS_OK || !isfinite(score) || t0 < 0 || t1 <= t0) {
            if (failed < 5)
                fprintf(stderr, "m6_time: %s on slot %d: rc %d, score %g, clock %lld to %lld\n",
                        name, i, rc, score, (long long)t0, (long long)t1);
            failed++;
        }
        sink += score;
    }
    (void)sink;
    return failed;
}

// Takes the output path; writes the stamped CSV through a .tmp file renamed into place; returns 0.
// Returns -1, with a message and no file left, if any write, close or the rename fails.
static int write_csv(const char *path)
{
    char tmp[1100], err[STAMP_ERR_LEN] = "";
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "m6_time: %s: %s\n", tmp, strerror(errno));
        return -1;
    }
    int rc = stamp_write(f, STAMP_M6_QNX_TIME, "m6_time", &cfg, &ri, err, sizeof err);
    for (int k = 0; rc == STAMP_OK && k < M6_N_METRICS; k++) {
        const char *name = focus_metric_name(metrics[k]);
        for (int i = 0; rc == STAMP_OK && i < M6_FRAMES; i++) {
            if (fprintf(f, "%s,%d,%lld\n", name, i, (long long)call_ns[k][i]) < 0) {
                snprintf(err, sizeof err, "write failed");
                rc = STAMP_EIO;
            }
        }
    }
    if (rc == STAMP_OK)
        rc = stamp_close(f, STAMP_M6_QNX_TIME, (int64_t)*ping_counter, err, sizeof err);
    if (fclose(f) != 0 && rc == STAMP_OK) {
        snprintf(err, sizeof err, "close failed");
        rc = STAMP_EIO;
    }
    if (rc != STAMP_OK || rename(tmp, path) != 0) {
        fprintf(stderr, "m6_time: cannot write %s: %s\n", path, rc != STAMP_OK ? err : "rename");
        remove(tmp);
        return -1;
    }
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: m6_time -c <config file> -s <store name> -r <run-info.txt> "
            "-p <ping counter shm name> -o <out folder>\n");
    return 2;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *store_name = NULL, *runinfo = NULL, *pingshm = NULL, *outdir = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:s:r:p:o:")) != -1) {
        switch (opt) {
        case 'c': conf = optarg; break;
        case 's': store_name = optarg; break;
        case 'r': runinfo = optarg; break;
        case 'p': pingshm = optarg; break;
        case 'o': outdir = optarg; break;
        default: return usage();
        }
    }
    if (!conf || !store_name || !runinfo || !pingshm || !outdir || optind != argc)
        return usage();

    // Everything that can fail before the timing is checked first.
    uint64_t seed;
    if (config_load(&cfg, conf) != CONFIG_OK || config_seed(&cfg, &seed) != CONFIG_OK ||
        config_finish(&cfg, "run") != CONFIG_OK) {
        fprintf(stderr, "m6_time: %s\n", config_error(&cfg));
        return 1;
    }
    if (stamp_read_run_info(&ri, runinfo) != STAMP_OK) {
        fprintf(stderr, "m6_time: run-info: %s\n", ri.err);
        return 1;
    }
    char path[1024];
    if (snprintf(path, sizeof path, "%s/%s", outdir, M6_FILE) >= (int)sizeof path)
        return usage();
    if (access(path, F_OK) == 0) {
        fprintf(stderr, "m6_time: %s exists already; an earlier run's file is never "
                "overwritten\n", path);
        return 1;
    }
    if (map_store(store_name) != 0 || map_ping_counter(pingshm) != 0)
        return 1;
    if (check_frames((const struct cs_store_header *)store) != 0)
        return 1;

    // ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET) pins this thread to core 0, where focusd runs.
    unsigned mask = M6_CPU_MASK;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1) {
        fprintf(stderr, "m6_time: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, core 0): %s\n",
                strerror(errno));
        return 1;
    }
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = M6_PRIO;
    // SCHED_FIFO at 50: a real-time priority that only higher priorities can preempt.
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) {
        fprintf(stderr, "m6_time: sched_setscheduler(SCHED_FIFO, %d): %s\n", M6_PRIO,
                strerror(errno));
        return 1;
    }
    printf("m6_time: priority %d (SCHED_FIFO), pinned to core 0; %d metrics x %d frames, "
           "%d warm-up calls each\n", M6_PRIO, M6_N_METRICS, M6_FRAMES, M6_WARMUP);
    fflush(stdout);

    // One metric over every frame before the next: 1,000 frames (about 520 MB) are far more than
    // any cache, so no timed call finds its frame left in the cache by the call before it.
    int failed = 0;
    for (int k = 0; k < M6_N_METRICS; k++)
        failed += time_metric(k);
    if (failed) {
        fprintf(stderr, "m6_time: %d call(s) or clock reads failed; no CSV written\n", failed);
        return 1;
    }
    if (write_csv(path) != 0)
        return 1;
    printf("m6_time: wrote %s\n", M6_FILE);
    return 0;
}
