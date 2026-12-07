/*
 * test_sweep.c: lib/sweep, focusd's per-frame z for each method and its capture rules.
 * Expected values are worked out by hand in the comments.
 */
#include "test.h"
#include "../lib/sweep/sweep.h"

#include <errno.h>
#include <math.h>
#include <string.h>

#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)
#define MS INT64_C(1000000)
#define S  INT64_C(1000000000)

static struct cs_plan plan(int64_t t0, double z0, double z1, double speed, double accel)
{
    struct cs_plan p;
    memset(&p, 0, sizeof p);
    p.t0_ns = t0;
    p.z0_um = z0;
    p.z1_um = z1;
    p.speed_um_s = speed;
    p.accel_um_s2 = accel;
    return p;
}

int main(void)
{
    /* Names. */
    CHECK(strcmp(sweep_frame_status_name(SWEEP_SCORED), "scored") == 0);
    CHECK(strcmp(sweep_frame_status_name(SWEEP_LATE), "late") == 0);
    CHECK(strcmp(sweep_frame_status_name(SWEEP_TIMEOUT), "timeout") == 0);
    CHECK(strcmp(sweep_frame_status_name(SWEEP_GONE), "gone") == 0);
    CHECK(strcmp(sweep_frame_status_name(SWEEP_REPEAT), "repeat") == 0);
    CHECK(strcmp(sweep_frame_status_name(SWEEP_DARK), "dark") == 0);
    CHECK(strcmp(sweep_frame_status_name(SWEEP_RAMP), "ramp") == 0);
    CHECK(sweep_frame_status_name(-1) == NULL);
    CHECK(sweep_frame_status_name(SWEEP_N_STATUS) == NULL);
    CHECK(strcmp(sweep_method_name(CS_METHOD_CLEARSWEEP), "clearsweep") == 0);
    CHECK(strcmp(sweep_method_name(CS_METHOD_FLOWB), "flowb") == 0);
    CHECK(strcmp(sweep_method_name(CS_METHOD_FLOWB_RAMPS), "flowb_ramps") == 0);
    CHECK(strcmp(sweep_method_name(CS_METHOD_STOPGO), "stopgo") == 0);
    CHECK(sweep_method_name(0) == NULL);
    CHECK(sweep_method_name(5) == NULL);
    CHECK(sweep_method_from_name("flowb_ramps") == CS_METHOD_FLOWB_RAMPS);
    CHECK(sweep_method_from_name("stopgo") == CS_METHOD_STOPGO);
    CHECK(sweep_method_from_name("FlowB") == 0);
    CHECK(sweep_method_from_name(NULL) == 0);
    CHECK(strcmp(sweep_af_status_name(CS_AF_OK), "ok") == 0);
    CHECK(strcmp(sweep_af_status_name(CS_AF_EDGE), "edge") == 0);
    CHECK(strcmp(sweep_af_status_name(CS_AF_LOW_SIGNAL), "low_signal") == 0);
    CHECK(strcmp(sweep_af_status_name(CS_AF_CAMERA_FAULT), "camera_fault") == 0);
    CHECK(strcmp(sweep_af_status_name(CS_AF_BUSY), "busy") == 0);
    CHECK(strcmp(sweep_af_status_name(CS_AF_ERROR), "error") == 0);
    CHECK(sweep_af_status_name(6) == NULL);

    /* ClearSweep's z, no ramp: 10 -> 14 um at 10 um/s from t0 = 1 s takes 0.4 s.
     * At t0 + 0.1 s: 11; + 0.25 s: 12.5; before t0: 10; at and after the end (1.4 s): 14. */
    double z = -1;
    struct cs_plan p = plan(1 * S, 10.0, 14.0, 10.0, 0.0);
    CHECK(sweep_z_plan(&p, 1 * S + 100 * MS, &z) == SWEEP_OK && NEAR(z, 11.0));
    CHECK(sweep_z_plan(&p, 1 * S + 250 * MS, &z) == SWEEP_OK && NEAR(z, 12.5));
    CHECK(sweep_z_plan(&p, 1 * S - 1, &z) == SWEEP_OK && NEAR(z, 10.0));
    CHECK(sweep_z_plan(&p, 1 * S + 400 * MS, &z) == SWEEP_OK && NEAR(z, 14.0));
    CHECK(sweep_z_plan(&p, 2 * S, &z) == SWEEP_OK && NEAR(z, 14.0));

    /* With a ramp, accel 100 um/s^2: speeding up to 10 um/s takes 10 / 100 = 0.1 s over
     * 0.5 x 100 x 0.1^2 = 0.5 um; the same to slow down; the 3 um left at 10 um/s take 0.3 s;
     * 0.5 s in all, so t_end = 1.5 s.
     *   t0 + 0.05 s: 10 + 0.5 x 100 x 0.05^2 = 10.125
     *   t0 + 0.1 s:  10.5 (end of the speed-up)
     *   t0 + 0.25 s: 10.5 + 10 x 0.15 = 12.0
     *   t0 + 0.45 s: 0.05 s before the end: 14 - 0.5 x 100 x 0.05^2 = 13.875 */
    struct cs_plan pr = plan(1 * S, 10.0, 14.0, 10.0, 100.0);
    CHECK(sweep_z_plan(&pr, 1 * S + 50 * MS, &z) == SWEEP_OK && fabs(z - 10.125) < 1e-6);
    CHECK(sweep_z_plan(&pr, 1 * S + 100 * MS, &z) == SWEEP_OK && fabs(z - 10.5) < 1e-6);
    CHECK(sweep_z_plan(&pr, 1 * S + 250 * MS, &z) == SWEEP_OK && fabs(z - 12.0) < 1e-6);
    CHECK(sweep_z_plan(&pr, 1 * S + 450 * MS, &z) == SWEEP_OK && fabs(z - 13.875) < 1e-6);
    /* A plan lib/motion refuses (speed 0): an error, z untouched. */
    struct cs_plan bad = plan(1 * S, 10.0, 14.0, 0.0, 0.0);
    z = 99.0;
    CHECK(sweep_z_plan(&bad, 1 * S, &z) == SWEEP_EINVAL && z == 99.0);
    CHECK(sweep_z_plan(NULL, 1 * S, &z) == SWEEP_EINVAL);
    CHECK(sweep_z_plan(&p, 1 * S, NULL) == SWEEP_EINVAL);

    /* Ramps: with the ramp plan above, the speed-up is [1.0 s, 1.1 s] and the slow-down
     * [1.4 s, 1.5 s], both ends included. */
    CHECK(sweep_in_ramp(&pr, 1 * S - 1) == 0);
    CHECK(sweep_in_ramp(&pr, 1 * S) == 1);
    CHECK(sweep_in_ramp(&pr, 1 * S + 50 * MS) == 1);
    CHECK(sweep_in_ramp(&pr, 1 * S + 100 * MS) == 1);
    CHECK(sweep_in_ramp(&pr, 1 * S + 100 * MS + 1) == 0);
    CHECK(sweep_in_ramp(&pr, 1 * S + 250 * MS) == 0);
    CHECK(sweep_in_ramp(&pr, 1 * S + 400 * MS - 1) == 0);
    CHECK(sweep_in_ramp(&pr, 1 * S + 400 * MS) == 1);
    CHECK(sweep_in_ramp(&pr, 1 * S + 500 * MS) == 1);
    CHECK(sweep_in_ramp(&pr, 1 * S + 500 * MS + 1) == 0);
    /* No ramp (accel 0): never in a ramp. */
    CHECK(sweep_in_ramp(&p, 1 * S) == 0);
    CHECK(sweep_in_ramp(&p, 1 * S + 50 * MS) == 0);
    CHECK(sweep_in_ramp(&p, 1 * S + 400 * MS) == 0);
    CHECK(sweep_in_ramp(&bad, 1 * S) == SWEEP_EINVAL);

    /* Flow B's two-point line through (1000 ns, 10 um) and (2000 ns, 14 um): 1500 -> 12;
     * 1250 -> 11; the ends; outside them, clamped to the nearer end's z. */
    CHECK(NEAR(sweep_z_twopoint(1000, 10.0, 2000, 14.0, 1500), 12.0));
    CHECK(NEAR(sweep_z_twopoint(1000, 10.0, 2000, 14.0, 1250), 11.0));
    CHECK(NEAR(sweep_z_twopoint(1000, 10.0, 2000, 14.0, 1000), 10.0));
    CHECK(NEAR(sweep_z_twopoint(1000, 10.0, 2000, 14.0, 2000), 14.0));
    CHECK(NEAR(sweep_z_twopoint(1000, 10.0, 2000, 14.0, 999), 10.0));
    CHECK(NEAR(sweep_z_twopoint(1000, 10.0, 2000, 14.0, 2001), 14.0));
    CHECK(NEAR(sweep_z_twopoint(2000, 10.0, 2000, 14.0, 2000), 10.0));
    /* Realistic times (an hour of uptime): half way between readings 0.4 s apart. */
    int64_t tb = INT64_C(3600000000000);
    CHECK(NEAR(sweep_z_twopoint(tb, -78.2, tb + 400 * MS, -74.2, tb + 200 * MS), -76.2));

    /* Stop-and-go: 9 stops 0.5 um apart around 5.0: 3.0, 3.5, ..., 7.0. One stop: the centre.
     * An even count is centred too: 2 stops 1 apart around 0 -> -0.5, 0.5. */
    double s[9];
    CHECK(sweep_stopgo_z(5.0, 0.5, 9, s) == SWEEP_OK);
    CHECK(NEAR(s[0], 3.0) && NEAR(s[4], 5.0) && NEAR(s[8], 7.0) && NEAR(s[1], 3.5));
    CHECK(sweep_stopgo_z(5.0, 0.5, 1, s) == SWEEP_OK && NEAR(s[0], 5.0));
    CHECK(sweep_stopgo_z(0.0, 1.0, 2, s) == SWEEP_OK && NEAR(s[0], -0.5) && NEAR(s[1], 0.5));
    CHECK(sweep_stopgo_z(5.0, 0.0, 9, s) == SWEEP_EINVAL);
    CHECK(sweep_stopgo_z(5.0, -0.5, 9, s) == SWEEP_EINVAL);
    CHECK(sweep_stopgo_z(5.0, 0.5, 0, s) == SWEEP_EINVAL);
    CHECK(sweep_stopgo_z(NAN, 0.5, 9, s) == SWEEP_EINVAL);
    CHECK(sweep_stopgo_z(5.0, 0.5, 9, NULL) == SWEEP_EINVAL);

    /* Frames of a sweep, with t0 = 1000 and T = 100: the first at or after 1000 is 0, after
     * 1001 is 1 (t 1100), at 1100 is 1, after 1101 is 2; before t0: 0. The last at or before
     * 1000 is 0, 1099 is 0, 1100 is 1; before t0: -1. T <= 0: -1. */
    CHECK(sweep_first_frame_from(1000, 100, 1000) == 0);
    CHECK(sweep_first_frame_from(1000, 100, 1001) == 1);
    CHECK(sweep_first_frame_from(1000, 100, 1100) == 1);
    CHECK(sweep_first_frame_from(1000, 100, 1101) == 2);
    CHECK(sweep_first_frame_from(1000, 100, 900) == 0);
    CHECK(sweep_first_frame_from(1000, 0, 2000) == -1);
    CHECK(sweep_last_frame_to(1000, 100, 1000) == 0);
    CHECK(sweep_last_frame_to(1000, 100, 1099) == 0);
    CHECK(sweep_last_frame_to(1000, 100, 1100) == 1);
    CHECK(sweep_last_frame_to(1000, 100, 999) == -1);
    CHECK(sweep_last_frame_to(1000, -1, 2000) == -1);
    /* A 0.4 s sweep from t0 + 10 ms at 30 fps (T = 33,333,333): first frame 1 (t 33.3 ms),
     * last frame 12 (t 400.0 ms <= 410 ms; frame 13 at 433.3 ms is after): 12 frames. */
    int64_t T = 33333333;
    CHECK(sweep_first_frame_from(tb, T, tb + 10 * MS) == 1);
    CHECK(sweep_last_frame_to(tb, T, tb + 410 * MS) == 12);

    /* Error classes (results/bench/checks.txt, check_server_death: ESRCH while blocked, EBADF
     * on later calls). */
    CHECK(sweep_capture_rc_from_errno(0) == SWEEP_CAP_REPLY);
    CHECK(sweep_capture_rc_from_errno(ETIMEDOUT) == SWEEP_CAP_TIMEOUT);
    CHECK(sweep_capture_rc_from_errno(ESRCH) == SWEEP_CAP_GONE);
    CHECK(sweep_capture_rc_from_errno(EBADF) == SWEEP_CAP_GONE);
    CHECK(sweep_capture_rc_from_errno(ENODATA) == SWEEP_CAP_ERROR);
    CHECK(sweep_capture_rc_from_errno(EINVAL) == SWEEP_CAP_ERROR);

    /* The capture rules, deadline 66 ns, K = 3. */
    struct sweep_track t;
    int ab = -1;
    CHECK(sweep_track_init(&t, 0, 3) == SWEEP_EINVAL);
    CHECK(sweep_track_init(&t, 66, 0) == SWEEP_EINVAL);
    CHECK(sweep_track_init(NULL, 66, 3) == SWEEP_EINVAL);
    CHECK(sweep_track_init(&t, 66, 3) == SWEEP_OK);
    /* frame 5, age 10: on time. */
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 5, 10, &ab) == SWEEP_SCORED && ab == 0);
    /* frame 5 again, and 4: repeats; the late run stays 0. */
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 5, 10, &ab) == SWEEP_REPEAT && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 4, 10, &ab) == SWEEP_REPEAT && ab == 0);
    CHECK(t.late_run == 0 && t.last_frame == 5);
    /* frame 6 at exactly the deadline: on time (late means past it). */
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 6, 66, &ab) == SWEEP_SCORED && ab == 0);
    /* frame 7 age 67: late (run 1); a timeout (run 2); frame 9 age 70: late, run 3 = K. */
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 7, 67, &ab) == SWEEP_LATE && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_TIMEOUT, 0, 0, &ab) == SWEEP_TIMEOUT && ab == 0);
    CHECK(t.late_run == 2);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 9, 70, &ab) == SWEEP_LATE && ab == 1);
    /* Two late, then a repeat (run unchanged), then an on-time frame: the run goes back to 0
     * and the sweep goes on. */
    CHECK(sweep_track_init(&t, 66, 3) == SWEEP_OK);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 1, 100, &ab) == SWEEP_LATE && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_TIMEOUT, 0, 0, &ab) == SWEEP_TIMEOUT && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 1, 5, &ab) == SWEEP_REPEAT && ab == 0);
    CHECK(t.late_run == 2);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 2, 5, &ab) == SWEEP_SCORED && ab == 0);
    CHECK(t.late_run == 0);
    /* Three timeouts in a row: the third ends the sweep (plan, "Camera hang", step 2). */
    CHECK(sweep_track_capture(&t, SWEEP_CAP_TIMEOUT, 0, 0, &ab) == SWEEP_TIMEOUT && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_TIMEOUT, 0, 0, &ab) == SWEEP_TIMEOUT && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_TIMEOUT, 0, 0, &ab) == SWEEP_TIMEOUT && ab == 1);
    /* Server gone ends it at once; any other error too, with no frame status. */
    CHECK(sweep_track_init(&t, 66, 3) == SWEEP_OK);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_GONE, 0, 0, &ab) == SWEEP_GONE && ab == 1);
    CHECK(sweep_track_init(&t, 66, 3) == SWEEP_OK);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_ERROR, 0, 0, &ab) == -1 && ab == 1);
    /* The first frame of a sweep may be any number (camd's count runs from its start). */
    CHECK(sweep_track_init(&t, 66, 3) == SWEEP_OK);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 0, 1, &ab) == SWEEP_SCORED && ab == 0);
    CHECK(sweep_track_capture(&t, SWEEP_CAP_REPLY, 0, 1, &ab) == SWEEP_REPEAT);

    return TEST_DONE();
}
