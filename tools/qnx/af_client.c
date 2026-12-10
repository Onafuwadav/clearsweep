// af_client: send focusd one AUTOFOCUS request and print the reply (time-per-tile run, by hand).

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/sweep/sweep.h"
#include "../../lib/tiles/tiles.h"

// about 10 KB: kept off the stack
static struct tiles tiles;

static int usage(void)
{
    fprintf(stderr, "usage: af_client -f <frames folder> -t <tile> | -S <stack> -m <method> "
            "[-C <centre um>] [-R <range um>] [-x] [-z]\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *frames = NULL, *method_name = NULL, *stack = NULL;
    int tile = -1, no_xy = 0, move_z = 0, have_c = 0, have_r = 0;
    double centre = 0, range = 0;
    int opt;
    while ((opt = getopt(argc, argv, "f:t:S:m:C:R:xz")) != -1) {
        switch (opt) {
        case 'f': frames = optarg; break;
        case 't': {
            char *end;
            errno = 0;
            long v = strtol(optarg, &end, 10);
            if (end == optarg || *end || errno == ERANGE || v < 0 || v > INT_MAX) {
                fprintf(stderr, "af_client: -t takes a tile number, 0 or more\n");
                return usage();
            }
            tile = (int)v;
            break;
        }
        case 'S': stack = optarg; break;
        case 'm': method_name = optarg; break;
        case 'C': centre = atof(optarg); have_c = 1; break;
        case 'R': range = atof(optarg); have_r = 1; break;
        case 'x': no_xy = 1; break;
        case 'z': move_z = 1; break;
        default: return usage();
        }
    }
    if (!method_name) {
        fprintf(stderr, "af_client: -m <method> is required\n");
        return usage();
    }
    int method = sweep_method_from_name(method_name);
    if (!frames || (tile < 0) == !stack || !method || optind != argc)
        // exactly one of -t and -S
        return usage();

    char path[1024];
    snprintf(path, sizeof path, "%s/index.txt", frames);
    if (tiles_load(&tiles, path) != TILES_OK) {
        fprintf(stderr, "af_client: %s\n", tiles.err);
        return 1;
    }
    if (stack) {
        if (strcmp(stack, TILES_STACK_BLOOD) == 0) {
            fprintf(stderr, "af_client: -S takes zea/8 or USAF/11, which hold one tile each; "
                    "use -t for a blood tile\n");
            return 1;
        }
        tile = tiles_find(&tiles, stack, 0, 0);
        if (tile < 0) {
            fprintf(stderr, "af_client: no stack %s in %s\n", stack, path);
            return 1;
        }
    }
    if (tile >= tiles.n) {
        fprintf(stderr, "af_client: no tile %d (index has %d)\n", tile, tiles.n);
        return 1;
    }
    const struct tiles_tile *t = &tiles.t[tile];
    // Defaults: every sweep centred on its own tile's stack middle, over the whole stack.
    if (!have_c)
        centre = (t->z_min_um + t->z_max_um) / 2;
    if (!have_r)
        range = t->z_max_um - t->z_min_um;

    if (!no_xy || move_z) {
        int fd = open(CS_PATH_FOCUS, O_RDWR);
        if (fd == -1) {
            fprintf(stderr, "af_client: %s: %s\n", CS_PATH_FOCUS, strerror(errno));
            return 1;
        }
        // the latest planned arrival, CLOCK_MONOTONIC ns
        int64_t arrive = 0;
        if (!no_xy) {
            union cs_move_xy_msg m;
            memset(&m, 0, sizeof m);
            m.i.tile = tile;
            // staged replies at once with the planned arrival, which is waited for below.
            int rc = devctl(fd, CS_DCMD_MOVE_XY, &m, sizeof m, NULL);
            if (rc != EOK) {
                fprintf(stderr, "af_client: MOVE_XY to tile %d: %s\n", tile, strerror(rc));
                close(fd);
                return 1;
            }
            arrive = m.o.t_arrive_ns;
        }
        // -z: start every timed request from the same height, whatever ran before it.
        if (move_z) {
            union cs_move_msg m;
            memset(&m, 0, sizeof m);
            m.i.z_target_um = centre;
            // the stage's top speed: this move is not timed
            m.i.speed_um_s = 0;
            int rc = devctl(fd, CS_DCMD_MOVE, &m, sizeof m, NULL);
            if (rc != EOK) {
                fprintf(stderr, "af_client: MOVE to z %.3f: %s\n", centre, strerror(rc));
                close(fd);
                return 1;
            }
            if (m.o.t_end_ns > arrive)
                arrive = m.o.t_end_ns;
        }
        close(fd);
        // Sleep until the moment staged gave, on the same CLOCK_MONOTONIC its times are on.
        struct timespec ts = { .tv_sec = arrive / 1000000000, .tv_nsec = arrive % 1000000000 };
        int rc;
        while ((rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL)) == EINTR)
            ;
        if (rc != 0) {
            fprintf(stderr, "af_client: clock_nanosleep: %s\n", strerror(rc));
            return 1;
        }
    }

    // focusd registered this name with name_attach(); name_open() finds it and connects.
    int coid = name_open(CS_FOCUSD_NAME, 0);
    if (coid == -1) {
        fprintf(stderr, "af_client: name_open %s: %s (is focusd running?)\n", CS_FOCUSD_NAME,
                strerror(errno));
        return 1;
    }
    struct cs_af_request q;
    memset(&q, 0, sizeof q);
    q.type = CS_FOCUSD_MSG_AUTOFOCUS;
    q.method = method;
    q.z_centre_um = centre;
    q.z_range_um = range;
    struct cs_af_reply r;
    memset(&r, 0, sizeof r);
    // No deadline: focusd always replies, and the wait is exactly what is being timed.
    if (MsgSend(coid, &q, sizeof q, &r, sizeof r) == -1) {
        fprintf(stderr, "af_client: MsgSend: %s\n", strerror(errno));
        name_close(coid);
        return 1;
    }
    name_close(coid);
    const char *st = sweep_af_status_name(r.status);
    printf("af_client: tile %d (%s) %s centre %.3f range %.3f: %s%s%s, sweep %lld, peak %.3f "
           "um, %d captured, %d used, %d late, %d timeouts, %.1f ms\n", tile, t->stack,
           method_name, centre, range, st ? st : "?", r.status == CS_AF_ERROR ? " " : "",
           r.status == CS_AF_ERROR ? strerror(r.err) : "", (long long)r.sweep_id, r.peak_z_um,
           r.frames_captured, r.frames_used, r.frames_late, r.frames_timeout,
           (double)r.t_taken_ns / 1e6);
    return r.status == CS_AF_ERROR ? 2 : 0;
}
