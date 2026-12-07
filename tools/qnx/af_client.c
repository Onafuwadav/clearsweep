/*
 * tools/qnx/af_client.c: send focusd one AUTOFOCUS request, as scand will (task 13), and print
 * the reply. Used by tools/qnx/focusd-time-one.sh for the time-per-tile run, and by hand.
 *
 *     af_client -f <frames folder> -t <tile> | -S <stack> -m <method> [-C <centre um>]
 *               [-R <range um>] [-x] [-z]
 *
 *   -f  the frames folder; its index.txt gives each tile's stack (lib/tiles' numbering, the
 *       numbering staged uses).
 *   -t  the tile number. Before the request, af_client moves the stage to it (MOVE_XY on
 *       /dev/focus) unless -x is given.
 *   -S  instead of -t: zea/8 or USAF/11, which each hold exactly one tile; that tile, found in
 *       index.txt with lib/tiles' tiles_find() (task 14: tools/run_matrix's zea sweeps).
 *   -m  clearsweep, flowb, flowb_ramps or stopgo.
 *   -C  the sweep's centre; default the middle of the tile's stack (plan, "What a sweep sees
 *       on a blood tile": every sweep is centred on its own tile's stack middle).
 *   -R  the sweep's range; default the whole stack, lowest plane to highest.
 *   -z  before the request, move z to the sweep's centre (MOVE on /dev/focus) and wait until
 *       the stage has arrived, so the timed request starts from the same height whatever ran
 *       before it (docs/notes/decisions.md, "Time-per-tile runs start every method from the
 *       same place"). Without -z the stage stays where the last request left it.
 *   Before the request, af_client waits until the XY move (if any) and the z move (if any)
 *   have arrived, by the arrival times staged returns.
 *
 * Prints one line: tile, method, status, peak, frame counts, time taken. Exit code: 0 if
 * focusd replied (whatever the status, except ERROR), 2 if it replied ERROR, 1 if it could not
 * be reached or the stage could not be moved.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...):
 *   name_open(CS_FOCUSD_NAME, 0)  n/name_open.html: find the server that registered that name
 *       with name_attach() and connect to it; returns a connection id for MsgSend().
 *   MsgSend(coid, &req, sizeof req, &rep, sizeof rep)  m/msgsend.html: send the request and
 *       stay blocked until focusd replies.
 *   devctl(fd, CS_DCMD_MOVE_XY / CS_DCMD_MOVE, ...)  d/devctl.html: one command to staged;
 *       staged answers at once with the move's planned arrival time.
 *   clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL)  c/clock_nanosleep.html: sleep
 *       until that CLOCK_MONOTONIC time (the same clock staged's times are on).
 */
#include <errno.h>
#include <fcntl.h>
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

static struct tiles tiles;   /* about 10 KB: kept off the stack */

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
        case 't': tile = atoi(optarg); break;
        case 'S': stack = optarg; break;
        case 'm': method_name = optarg; break;
        case 'C': centre = atof(optarg); have_c = 1; break;
        case 'R': range = atof(optarg); have_r = 1; break;
        case 'x': no_xy = 1; break;
        case 'z': move_z = 1; break;
        default: return usage();
        }
    }
    int method = sweep_method_from_name(method_name);
    if (!frames || (tile < 0) == !stack || !method || optind != argc)
        return usage();   /* exactly one of -t and -S */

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
        int64_t arrive = 0;   /* the latest planned arrival, CLOCK_MONOTONIC ns */
        if (!no_xy) {
            union cs_move_xy_msg m;
            memset(&m, 0, sizeof m);
            m.i.tile = tile;
            int rc = devctl(fd, CS_DCMD_MOVE_XY, &m, sizeof m, NULL);
            if (rc != EOK) {
                fprintf(stderr, "af_client: MOVE_XY to tile %d: %s\n", tile, strerror(rc));
                close(fd);
                return 1;
            }
            arrive = m.o.t_arrive_ns;
        }
        if (move_z) {
            union cs_move_msg m;
            memset(&m, 0, sizeof m);
            m.i.z_target_um = centre;
            m.i.speed_um_s = 0;   /* the stage's top speed: this move is not timed */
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
        struct timespec ts = { .tv_sec = arrive / 1000000000, .tv_nsec = arrive % 1000000000 };
        int rc;
        while ((rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL)) == EINTR)
            ;
        if (rc != 0) {
            fprintf(stderr, "af_client: clock_nanosleep: %s\n", strerror(rc));
            return 1;
        }
    }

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
