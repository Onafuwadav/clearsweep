/*
 * clearsweep.h: every devctl() command number and message layout, shared by all ClearSweep
 * processes (docs/plan.md, "Code layout"). One section per server; each task adds its own
 * section, and changing an entry another task created needs the owner's approval.
 *
 * devctl() ("device control") is how a client gives a resource manager a command that is not a
 * plain read or write: devctl(fd, command, &buffer, sizeof buffer, NULL). The QNX library sends
 * the buffer to the server as one message and copies the server's answer back into the same
 * buffer, so each command below has one union: the client fills .i, the server answers in .o.
 * devctl() returns EOK (0) or an error number (it does not set errno).
 *
 * Units everywhere: times are nanoseconds as int64_t, read from clock_gettime(CLOCK_MONOTONIC)
 * in the guest (a clock that only counts forward from boot and is never set back), so times from
 * different processes can be compared directly. z is micrometres (um) as double, absolute stage
 * height (docs/plan.md, "Every tile sits at its real stage height"). One motor step is
 * staged.step_um, default 0.05 um (docs/notes/decisions.md); a reported z is always a whole
 * number of steps.
 *
 * Every struct has a fixed size (checked below) with explicit padding fields, which senders set
 * to 0, so host and guest code agree byte for byte.
 */
#ifndef CLEARSWEEP_H
#define CLEARSWEEP_H

#include <stdint.h>

#ifdef __QNX__
#include <devctl.h>   /* __DIOF / __DIOTF: build a devctl command number (QNX only) */
#endif

/* ============================================================================================
 * staged: the simulated focus stage (task 10)
 * ============================================================================================
 *
 * Tiles. A tile is one recorded focal stack, identified by its number in this list, counting
 * from 0:
 *   1. the blood-smear tiles of tile_example, sorted by tile_y, then by tile_x (as numbers);
 *   2. zea/8 (counted as one tile);
 *   3. USAF/11 (counted as one tile).
 * With the full dataset that is 0..99 for the blood tiles, 100 for zea/8, 101 for USAF/11.
 * This is exactly the numbering of tools/analyse.py (class References) and of lib/tiles, which
 * staged uses to read the frames' index.txt; tests/test_tiles.c and
 * tools/test_tile_numbering.py check the two against the same fixture.
 *
 * Two paths, so that file permissions and secpol can keep the true position from the
 * controller (docs/plan.md, "staged has two paths"; CLAUDE.md hard rule 4):
 */
#define CS_PATH_FOCUS     "/dev/focus"
/* /dev/focus: moves, the commanded plan and reported z. Intended access: focusd (MOVE, SWEEP,
 * GET_POS) and scand (MOVE_XY, GET_POS) only. Enforcing that (secpol, file permissions) is a
 * later task; until then staged creates the path for root only (mode 0600). */

#define CS_PATH_FOCUS_SIM "/dev/focus_sim"
/* /dev/focus_sim: the true z and tile at a time t. Intended access: camd only, to pick which
 * image was exposed; nothing else may open it. Enforced by a later task, as above; until then
 * root only (mode 0600). */

/* staged's command numbers use codes 0x10 to 0x1F of the _DCMD_MISC class. */
#define CS_STAGED_DCMD_BASE 0x10

/*
 * The commanded plan of one z move, as MOVE and SWEEP return it: what an open-loop controller
 * knows. It assumes the motion starts at t0_ns, the moment staged handled the command; the true
 * motion may start later (staged.cmd_delay_ms), and the reply never says so.
 * The commanded z at any time t is lib/motion's motion_move_z_at() of the move that
 * motion_move_plan(t0_ns, z0_um, z1_um, speed_um_s, accel_um_s2) builds: speed up at accel,
 * cruise at speed, slow down at accel (a triangle when the move is too short), or, with
 * accel_um_s2 = 0 ("no ramp", the firmware default), full speed from start to end.
 */
struct cs_plan {
    int64_t t0_ns;        /* commanded start: when staged handled the command */
    int64_t t_end_ns;     /* commanded end; a new z command before it gets EBUSY */
    double  z0_um;        /* start z: the previous move's target */
    double  z1_um;        /* target z */
    double  speed_um_s;   /* top speed of this move */
    double  accel_um_s2;  /* the stage's acceleration (staged.accel_um_s2); 0 = no ramp */
};

/* MOVE: move to z_target_um. Errors: EBUSY (a z move or an XY move has not ended yet),
 * EINVAL (target not finite or beyond +-100000 um; speed below 0, not finite, or above the
 * stage's top speed staged.speed_um_s). */
struct cs_move_in {
    double z_target_um;
    double speed_um_s;    /* 0 = the stage's top speed, staged.speed_um_s */
};
union cs_move_msg {
    struct cs_move_in i;
    struct cs_plan    o;
};

/* SWEEP: the scored move of a sweep, from z_start_um to z_end_um. The stage must already be at
 * z_start_um (the last move's target, to within 1e-6 um), as after focusd's backlash take-up;
 * SWEEP does not move it there. staged logs it as kind "sweep". Errors: as MOVE, and EINVAL if
 * the stage is not at z_start_um. */
struct cs_sweep_in {
    double z_start_um;
    double z_end_um;
    double speed_um_s;    /* 0 = the stage's top speed, staged.speed_um_s */
    double zero;          /* padding: set to 0 */
};
union cs_sweep_msg {
    struct cs_sweep_in i;
    struct cs_plan     o;
};

/* GET_POS: the time now and the reported z then: the commanded z rounded to the nearest whole
 * step, all an open-loop stepper controller knows. Sends nothing. Never fails. */
struct cs_pos {
    int64_t t_ns;           /* when staged read the clock for this answer */
    double  z_reported_um;  /* commanded z at t_ns, rounded to a whole number of steps */
    double  step_um;        /* the step size (staged.step_um) */
    int32_t tile;           /* the current tile (the last MOVE_XY's, once it has arrived) */
    int32_t zero;           /* padding: 0 */
};

/* MOVE_XY: move sideways to a tile. Modelled only as a fixed delay, staged.xy_delay_ms
 * (ASSUMPTION; docs/plan.md, "The current tile lives in staged"): staged answers when the delay
 * has passed, and the new tile counts from that moment (t_arrive_ns) on; before it, POS_AT
 * still reports the old tile. z does not change. A move to the tile the stage is already on
 * has no delay. Errors: EBUSY (a z move or an XY move has not ended yet), EINVAL (no such
 * tile), EINTR (the client was unblocked, for example by a signal or a TimerTimeout(), before
 * the delay ended; the stage still arrives at the new tile at t_arrive_ns). */
struct cs_move_xy_in {
    int32_t tile;
    int32_t zero;           /* padding: set to 0 */
};
struct cs_move_xy_out {
    int64_t t_cmd_ns;       /* when staged handled the command */
    int64_t t_arrive_ns;    /* t_cmd_ns + the XY delay: the new tile counts from here on */
    int32_t tile;
    int32_t zero;           /* padding: 0 */
};
union cs_move_xy_msg {
    struct cs_move_xy_in  i;
    struct cs_move_xy_out o;
};

/* POS_AT (on /dev/focus_sim only): the true z and the tile at time t_ns. True z is the
 * commanded path delayed by staged.cmd_delay_ms, with backlash and the run's drift. t_ns must
 * not be later than now (staged's clock when it handles the command), nor older than the
 * moves staged still keeps (lib/motion keeps the last 4). Errors: ERANGE for either. */
struct cs_pos_at_in {
    int64_t t_ns;
};
struct cs_pos_at_out {
    int64_t t_ns;           /* the time asked about */
    double  true_z_um;      /* true z at t_ns */
    int32_t tile;           /* the tile at t_ns */
    int32_t zero;           /* padding: 0 */
};
union cs_pos_at_msg {
    struct cs_pos_at_in  i;
    struct cs_pos_at_out o;
};

#ifdef __QNX__
/* __DIOTF: data goes to the server and comes back; __DIOF: data only comes back. */
#define CS_DCMD_MOVE    __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 0, union cs_move_msg)
#define CS_DCMD_SWEEP   __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 1, union cs_sweep_msg)
#define CS_DCMD_GET_POS __DIOF(_DCMD_MISC,  CS_STAGED_DCMD_BASE + 2, struct cs_pos)
#define CS_DCMD_MOVE_XY __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 3, union cs_move_xy_msg)
/* On /dev/focus_sim only; refused (ENOTTY) on /dev/focus, and the four above are refused on
 * /dev/focus_sim. */
#define CS_DCMD_POS_AT  __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 4, union cs_pos_at_msg)
#endif

_Static_assert(sizeof(struct cs_plan) == 48, "cs_plan layout");
_Static_assert(sizeof(union cs_move_msg) == 48, "cs_move_msg layout");
_Static_assert(sizeof(union cs_sweep_msg) == 48, "cs_sweep_msg layout");
_Static_assert(sizeof(struct cs_pos) == 32, "cs_pos layout");
_Static_assert(sizeof(union cs_move_xy_msg) == 24, "cs_move_xy_msg layout");
_Static_assert(sizeof(union cs_pos_at_msg) == 24, "cs_pos_at_msg layout");

#endif /* CLEARSWEEP_H */
