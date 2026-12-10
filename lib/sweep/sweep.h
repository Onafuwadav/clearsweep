// focusd's four methods: frame number -> z (µm), which frames a sweep captures, when it ends.

#ifndef CLEARSWEEP_SWEEP_H
#define CLEARSWEEP_SWEEP_H

#include <stdint.h>

#include "clearsweep.h"

#define SWEEP_OK      0
// A bad argument: a plan lib/motion refuses, NULL, a bad count
#define SWEEP_EINVAL (-1)

// A frame's status, as the focusd-frame status column.
enum sweep_frame_status {
    // Scored with the loop's metric
    SWEEP_SCORED = 0,
    // Came back older than the capture deadline: one missed frame
    SWEEP_LATE,
    // No reply before the deadline: one missed frame
    SWEEP_TIMEOUT,
    // Server-gone error: camd has died
    SWEEP_GONE,
    // A frame number already seen this sweep: not scored again
    SWEEP_REPEAT,
    // Rejected by the dark-frame guard
    SWEEP_DARK,
    // Dropped by Flow B with ramps dropped
    SWEEP_RAMP,
    // An error reply other than server-gone (such as ENODATA): neither a timeout nor a missed frame
    SWEEP_ERROR,
    SWEEP_N_STATUS
};

// Returns the status's CSV name ("scored", "late" ...), or NULL for anything else.
const char *sweep_frame_status_name(int status);

// Returns the CS_METHOD_ code's name ("clearsweep", "flowb", "flowb_ramps", "stopgo"), or NULL.
const char *sweep_method_name(int method);

// Returns the CS_METHOD_ code for a name above, or 0 if there is none.
int sweep_method_from_name(const char *name);

// Returns the CS_AF_ status's name ("ok", "edge", "low_signal", "camera_fault", "busy",
// "error"), or NULL.
const char *sweep_af_status_name(int status);

// ClearSweep: takes staged's SWEEP plan and a time, writes the commanded z through lib/motion as
// staged computes it. Returns SWEEP_EINVAL, *z untouched, if lib/motion refuses the plan.
int sweep_z_plan(const struct cs_plan *p, int64_t t_ns, double *z);

// Flow B: returns z at t on the line through two (time, reported z) readings, clamped to the nearer
// end outside them as OpenFlexure v3 does; z_before if t_after <= t_before.
double sweep_z_twopoint(int64_t t_before, double z_before, int64_t t_after, double z_after,
                        int64_t t_ns);

// Flow B, ramps dropped: returns 1 if t lies in the plan's speed-up or slow-down, else 0 (always
// 0 with accel 0). Returns SWEEP_EINVAL if lib/motion refuses the plan.
int sweep_in_ramp(const struct cs_plan *p, int64_t t_ns);

// Stop-and-go: writes n stops step apart about centre, lowest first. Each frame's z is its stop's
// reported z. Returns SWEEP_EINVAL if n < 1, step <= 0 or a value is not finite.
int sweep_stopgo_z(double centre, double step, int n, double *out);

// Returns the first frame k >= 0 exposed at or after t (0 if t <= t0); -1 if period <= 0.
int64_t sweep_first_frame_from(int64_t t0, int64_t period, int64_t t_ns);

// Returns the last frame k exposed at or before t; -1 if t is before t0 or period <= 0.
int64_t sweep_last_frame_to(int64_t t0, int64_t period, int64_t t_ns);

// How one CAPTURE_LATEST came back.
enum sweep_capture_rc {
    // A frame came back
    SWEEP_CAP_REPLY = 0,
    // The deadline passed: ETIMEDOUT
    SWEEP_CAP_TIMEOUT,
    // camd is gone: ESRCH or EBADF, as QNX was measured to return
    SWEEP_CAP_GONE,
    // Any other error
    SWEEP_CAP_ERROR
};

// Takes an error number from devctl() to camd, returns its class: EOK REPLY, ETIMEDOUT TIMEOUT,
// ESRCH or EBADF GONE, anything else ERROR.
enum sweep_capture_rc sweep_capture_rc_from_errno(int err);

struct sweep_track {
    // A frame older than this (ns) is late
    int64_t deadline_ns;
    // This many late frames or timeouts in a row end the sweep (K)
    int     late_run_max;
    // 1 once a frame has come back this sweep
    int     have_seen;
    // The highest frame number seen this sweep
    int64_t last_frame;
    // Late frames and timeouts in a row so far
    int     late_run;
};

// Starts a sweep's tracking. Returns SWEEP_EINVAL unless deadline_ns > 0 and late_run_max >= 1.
int sweep_track_init(struct sweep_track *t, int64_t deadline_ns, int late_run_max);

// Takes one capture's class, frame number and age (ns); returns GONE, TIMEOUT, REPEAT, LATE or
// SCORED. Sets *abandon on GONE, after K late or timed-out in a row, and with -1 for rc ERROR.
int sweep_track_capture(struct sweep_track *t, enum sweep_capture_rc rc, int64_t frame_no,
                        int64_t age_ns, int *abandon);

#endif
