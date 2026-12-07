/*
 * sweep.h: the parts of focusd's four methods that are plain arithmetic and rules. No QNX
 * calls, no clock reads, no memory allocation, so it builds and is tested on the Ubuntu host
 * (tests/test_sweep.c); src/focusd/ calls it for every frame.
 *
 * What is here (docs/plan.md, "Flow A", "Flow B", "Flow C", "A slow frame is a missed frame,
 * not a camera fault", "Clients reconnect only when camd is gone"):
 *   - how each method gives a frame its z:
 *       ClearSweep (Flow A): the camera's timestamp put into the commanded plan staged returned
 *                            for the SWEEP (sweep_z_plan);
 *       Flow B:              a straight line between two (time, reported z) readings, one just
 *                            before the sweep and one just after it ends
 *                            (sweep_z_twopoint; docs/notes/flowb-method.md, steps 3 to 5);
 *       Flow B, ramps dropped: the same, but frames whose timestamp falls in the plan's
 *                            speed-up or slow-down are dropped (sweep_in_ramp);
 *       stop-and-go (Flow C): 9 stops around the centre (sweep_stopgo_z); each frame's z is
 *                            the stop's reported z, so nothing here works it out.
 *   - which frames a sweep captures: every frame exposed from the plan's start to its end
 *     (sweep_first_frame_from, sweep_last_frame_to);
 *   - the capture rules: a frame number already seen is a repeat; a frame older than the
 *     deadline is late; late frames and timeouts in a row end the sweep after K of them; a
 *     server-gone error ends it at once (struct sweep_track).
 *
 * Times are ns (int64_t, CLOCK_MONOTONIC in the guest); z is um (double).
 */
#ifndef CLEARSWEEP_SWEEP_H
#define CLEARSWEEP_SWEEP_H

#include <stdint.h>

#include "clearsweep.h"

#define SWEEP_OK      0
#define SWEEP_EINVAL (-1)   /* a bad argument: a plan lib/motion refuses, NULL, a bad count */

/* A frame's status, as the focusd-frame format's status column (docs/results-format.md). */
enum sweep_frame_status {
    SWEEP_SCORED = 0,   /* scored with the loop's metric */
    SWEEP_LATE,         /* came back older than the capture deadline: one missed frame */
    SWEEP_TIMEOUT,      /* no reply before the deadline: one missed frame */
    SWEEP_GONE,         /* server-gone error: camd has died */
    SWEEP_REPEAT,       /* a frame number already seen this sweep: not scored again */
    SWEEP_DARK,         /* rejected by the dark-frame guard */
    SWEEP_RAMP,         /* dropped by Flow B ramps-dropped */
    SWEEP_N_STATUS
};

/* "scored", "late", "timeout", "gone", "repeat", "dark", "ramp", or NULL for anything else. */
const char *sweep_frame_status_name(int status);

/* The CS_METHOD_ code's name ("clearsweep", "flowb", "flowb_ramps", "stopgo"), or NULL. */
const char *sweep_method_name(int method);

/* The CS_METHOD_ code for a name above, or 0 if there is none. */
int sweep_method_from_name(const char *name);

/* The CS_AF_ status's name: "ok", "edge", "low_signal", "camera_fault" (the focusd-sweep
 * format's values), "busy", "error"; or NULL. */
const char *sweep_af_status_name(int status);

/* ---- z for a frame ----------------------------------------------------------------------- */

/*
 * ClearSweep: the commanded z at time t of the move p (staged's reply to SWEEP), through
 * lib/motion's motion_move_plan() and motion_move_z_at(), exactly as staged works out the
 * commanded path. Before p->t0_ns it is p->z0_um; from p->t_end_ns on, p->z1_um.
 * Returns SWEEP_OK, or SWEEP_EINVAL (and leaves *z alone) if lib/motion refuses the plan.
 */
int sweep_z_plan(const struct cs_plan *p, int64_t t_ns, double *z);

/*
 * Flow B: z at time t on the straight line through (t_before, z_before) and (t_after,
 * z_after). A time outside [t_before, t_after] is clamped to the nearer end's z, as the v3 code
 * does (docs/notes/flowb-method.md, step 5). If t_after <= t_before, z_before.
 */
double sweep_z_twopoint(int64_t t_before, double z_before, int64_t t_after, double z_after,
                        int64_t t_ns);

/*
 * Flow B, ramps dropped: 1 if t lies in the plan's speed-up, [t0, t0 + ramp], or in its
 * slow-down, [t_end - ramp, t_end], where ramp is the time lib/motion's plan spends speeding up
 * (the same acceleration value as ClearSweep's plan: docs/plan.md, "Flow B"). 0 otherwise, and
 * always 0 with no ramp (accel 0). SWEEP_EINVAL if lib/motion refuses the plan.
 */
int sweep_in_ramp(const struct cs_plan *p, int64_t t_ns);

/* Stop-and-go: n stops, step apart, centred on centre, lowest first:
 * out[i] = centre + (i - (n - 1) / 2) * step. SWEEP_EINVAL if n < 1, step <= 0 or a value is
 * not finite. */
int sweep_stopgo_z(double centre, double step, int n, double *out);

/* ---- which frames ------------------------------------------------------------------------ */

/* The first frame number k >= 0 whose exposure time t0 + k x period is at or after t; 0 if t
 * is at or before t0. -1 if period <= 0. */
int64_t sweep_first_frame_from(int64_t t0, int64_t period, int64_t t_ns);

/* The last frame number k whose exposure time is at or before t; -1 if t is before t0 or
 * period <= 0. */
int64_t sweep_last_frame_to(int64_t t0, int64_t period, int64_t t_ns);

/* ---- the capture rules ------------------------------------------------------------------- */

/* How one CAPTURE_LATEST came back. */
enum sweep_capture_rc {
    SWEEP_CAP_REPLY = 0,   /* a frame came back */
    SWEEP_CAP_TIMEOUT,     /* the deadline passed: ETIMEDOUT */
    SWEEP_CAP_GONE,        /* camd is gone: ESRCH or EBADF (results/bench/checks.txt,
                              check_server_death) */
    SWEEP_CAP_ERROR        /* any other error */
};

/* The class of an error number from devctl() to camd: EOK -> REPLY, ETIMEDOUT -> TIMEOUT,
 * ESRCH or EBADF -> GONE, anything else -> ERROR. */
enum sweep_capture_rc sweep_capture_rc_from_errno(int err);

struct sweep_track {
    int64_t deadline_ns;   /* a frame older than this is late */
    int     late_run_max;  /* this many late frames or timeouts in a row end the sweep (K) */
    int     have_seen;     /* 1 once a frame has come back this sweep */
    int64_t last_frame;    /* the highest frame number seen this sweep */
    int     late_run;      /* late frames and timeouts in a row so far */
};

/* Start a sweep's tracking. deadline_ns > 0 and late_run_max >= 1, else SWEEP_EINVAL. */
int sweep_track_init(struct sweep_track *t, int64_t deadline_ns, int late_run_max);

/*
 * Judge one capture. Returns the frame's status:
 *   GONE     rc GONE; *abandon = 1 (the sweep ends: CAMERA_FAULT).
 *   TIMEOUT  rc TIMEOUT; the late run grows by 1.
 *   REPEAT   a frame number at or below one already seen; the late run is unchanged.
 *   LATE     age_ns > deadline_ns; the late run grows by 1.
 *   SCORED   otherwise: the frame is to be scored (the caller may still find it DARK, or
 *            RAMP); the late run goes back to 0.
 * When the late run reaches late_run_max, *abandon = 1 (CAMERA_FAULT). For rc ERROR it returns
 * -1 with *abandon = 1. frame_no and age_ns are read only for rc REPLY.
 */
int sweep_track_capture(struct sweep_track *t, enum sweep_capture_rc rc, int64_t frame_no,
                        int64_t age_ns, int *abandon);

#endif /* CLEARSWEEP_SWEEP_H */
