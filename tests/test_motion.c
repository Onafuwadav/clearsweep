/*
 * test_motion.c: hand-worked cases for lib/motion.
 *
 * Every expected value below is worked out by hand in the comment next to it, from the
 * formulas of a trapezoid profile, not copied from the code's output:
 *   speeding up:   s = a*t^2/2
 *   cruising:      s = a*tr^2/2 + v*(t - tr)          (tr = time spent speeding up)
 *   slowing down:  s = D - a*(T - t)^2/2              (T = whole move, D = whole distance)
 *
 * Unless a case says otherwise, the stage uses:
 *   speed v = 10 um/s, accel a = 100 um/s^2, step = 0.05 um, backlash b = 6.9 um,
 *   drift 0, command delay 0.
 * With these, speeding up takes tr = v/a = 0.1 s and covers a*tr^2/2 = 0.5 um.
 * A 10 um move: cruise = (10 - 2*0.5)/10 = 0.9 s, T = 0.1 + 0.9 + 0.1 = 1.1 s.
 */
#include "test.h"
#include "../lib/motion/motion.h"

#include <math.h>
#include <stdint.h>

#define S  INT64_C(1000000000)   /* one second in ns */
#define MS INT64_C(1000000)      /* one millisecond in ns */

static int near(double got, double want)
{
    return fabs(got - want) < 1e-9;
}

static struct motion_params test_params(void)
{
    struct motion_params p;
    motion_params_default(&p);
    p.speed_um_s = 10.0;
    p.accel_um_s2 = 100.0;
    p.step_um = 0.05;
    p.backlash_um = 6.9;
    p.drift_um_s = 0.0;
    p.drift_seed = 0;
    p.cmd_delay_ns = 0;
    return p;
}

/* Each helper returns NAN if the call failed, so a failed call also fails the near() check. */
static double cmd_z(const struct motion_stage *s, int64_t t)
{
    double z;
    return motion_stage_commanded_z(s, t, &z) == MOTION_OK ? z : NAN;
}
static double rep_z(const struct motion_stage *s, int64_t t)
{
    double z;
    return motion_stage_reported_z(s, t, &z) == MOTION_OK ? z : NAN;
}
static double true_z(const struct motion_stage *s, int64_t t)
{
    double z;
    return motion_stage_true_z(s, t, &z) == MOTION_OK ? z : NAN;
}
static int move_to(struct motion_stage *s, int64_t t, double target)
{
    return motion_stage_command(s, t, target, s->p.speed_um_s, s->p.accel_um_s2);
}

static void test_defaults(void)
{
    struct motion_params p;
    motion_params_default(&p);
    CHECK(near(p.backlash_um, 6.9));   /* the plan's value, from the OpenFlexure paper */
    CHECK(near(p.step_um, 0.05));      /* confirmed step (decisions.md) */
    CHECK(near(p.speed_um_s, 10.0));   /* decisions.md: one sweep speed, 10 um/s */
    CHECK(near(p.accel_um_s2, 100.0)); /* decisions.md: claims are made at 100 um/s^2 */
    CHECK(p.cmd_delay_ns == 0);        /* the plan: zero for debugging */
    CHECK(p.drift_seed == 0);          /* default: fixed drift rate */
}

/* Trapezoid: 0 -> 10 um, commanded at t0 = 1 s. tr = 0.1 s, cruise 0.9 s, T = 1.1 s. */
static void test_trapezoid(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 1 * S, 0.0, 10.0, 10.0, 100.0) == MOTION_OK);
    CHECK(near(m.t_ramp_s, 0.1));
    CHECK(near(m.t_cruise_s, 0.9));
    CHECK(near(m.v_peak_um_s, 10.0));
    CHECK(m.duration_ns == 1100 * MS);           /* 1.1 s */
    CHECK(m.t_end_ns == 2100 * MS);              /* 1 s + 1.1 s */
    CHECK(near(motion_move_z_at(&m, 1050 * MS), 0.125));  /* t=0.05: 100*0.05^2/2 = 0.125 */
    CHECK(near(motion_move_z_at(&m, 1100 * MS), 0.5));    /* t=0.1: end of speed-up, 0.5 */
    CHECK(near(motion_move_z_at(&m, 1600 * MS), 5.5));    /* t=0.6: 0.5 + 10*0.5 = 5.5 */
    CHECK(near(motion_move_z_at(&m, 2050 * MS), 9.875));  /* t=1.05: 10 - 100*0.05^2/2 */
    CHECK(near(motion_move_z_at(&m, 2100 * MS), 10.0));   /* t=T: at the target */
}

/* Triangle: 2.0 -> 1.75 um (0.25 um down). Full speed needs 2*0.5 = 1 um > 0.25 um, so it is a
 * triangle: each half is 0.125 um, 0.125 = 100*t^2/2 gives tr = 0.05 s; peak speed
 * 100*0.05 = 5 um/s; T = 0.1 s. Commanded at t0 = 0. */
static void test_triangle(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 0, 2.0, 1.75, 10.0, 100.0) == MOTION_OK);
    CHECK(near(m.t_ramp_s, 0.05));
    CHECK(near(m.t_cruise_s, 0.0));
    CHECK(near(m.v_peak_um_s, 5.0));
    CHECK(m.duration_ns == 100 * MS);
    CHECK(near(motion_move_z_at(&m, 25 * MS), 1.96875)); /* s = 100*0.025^2/2 = 0.03125 */
    CHECK(near(motion_move_z_at(&m, 50 * MS), 1.875));   /* s = 0.125, the half-way point */
    CHECK(near(motion_move_z_at(&m, 75 * MS), 1.78125)); /* s = 0.25 - 0.03125 = 0.21875 */
    CHECK(near(motion_move_z_at(&m, 100 * MS), 1.75));
}

/* Zero-length move: 3.0 -> 3.0 at t0 = 5 s. No distance, so no time: duration 0. */
static void test_zero_length(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 5 * S, 3.0, 3.0, 10.0, 100.0) == MOTION_OK);
    CHECK(m.duration_ns == 0);
    CHECK(m.t_end_ns == 5 * S);
    CHECK(near(motion_move_z_at(&m, 4 * S), 3.0));
    CHECK(near(motion_move_z_at(&m, 5 * S), 3.0));
    CHECK(near(motion_move_z_at(&m, 6 * S), 3.0));

    /* On a stage, a zero-length move leaves all three positions where they were. */
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 3.0) == MOTION_OK);
    CHECK(move_to(&s, 5 * S, 3.0) == MOTION_OK);
    CHECK(near(cmd_z(&s, 6 * S), 3.0));
    CHECK(near(rep_z(&s, 6 * S), 3.0));    /* 3.0 / 0.05 = 60 steps exactly */
    CHECK(near(true_z(&s, 6 * S), 3.0));
}

/* t before the start and after the end. Same 0 -> 10 move at t0 = 1 s (ends 2.1 s). */
static void test_before_and_after(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 1 * S, 0.0, 10.0, 10.0, 100.0) == MOTION_OK);
    CHECK(near(motion_move_z_at(&m, 0), 0.0));          /* before: start z */
    CHECK(near(motion_move_z_at(&m, 999 * MS), 0.0));   /* 1 ms before: still start z */
    CHECK(near(motion_move_z_at(&m, 10 * S), 10.0));    /* long after: target z */

    /* On a stage set up at 4.0 at t = 2 s: before setup it was at rest at 4.0. */
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 2 * S, 4.0) == MOTION_OK);
    CHECK(move_to(&s, 3 * S, 14.0) == MOTION_OK);   /* 10 um up, ends 4.1 s */
    CHECK(near(cmd_z(&s, 1 * S), 4.0));
    CHECK(near(true_z(&s, 1 * S), 4.0));
    CHECK(near(cmd_z(&s, 2500 * MS), 4.0));   /* after setup, before the command */
    CHECK(near(cmd_z(&s, 9 * S), 14.0));
    CHECK(near(true_z(&s, 9 * S), 14.0));     /* upward move: true follows commanded */
}

/*
 * Reversal takes up backlash. Set up at 0 at t = 0 (last approach upward, so true = commanded).
 *  1. Up 0 -> 10 at t = 0, ends 1.1 s. True follows: 10 at the end.
 *  2. Down 10 -> 0 at t = 2 s, ends 3.1 s. True = min(10, commanded + 6.9): it stays at 10
 *     until the command has gone 6.9 down (commanded 3.1), then follows 6.9 above.
 *  3. Up 0 -> 10 at t = 4 s, ends 5.1 s. True = max(6.9, commanded): it stays at 6.9 until
 *     the command has gone 6.9 up, then follows the command.
 */
static void test_reversal(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);

    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    CHECK(near(true_z(&s, 600 * MS), 5.5));     /* commanded 5.5, no gap to take up */
    CHECK(near(true_z(&s, 1100 * MS), 10.0));

    CHECK(move_to(&s, 2 * S, 0.0) == MOTION_OK);
    /* t = 2.6 s (0.6 s in): commanded = 10 - 5.5 = 4.5; 4.5 + 6.9 = 11.4 > 10, so true = 10. */
    CHECK(near(cmd_z(&s, 2600 * MS), 4.5));
    CHECK(near(true_z(&s, 2600 * MS), 10.0));
    /* t = 2.74 s (0.74 s in): s = 0.5 + 10*0.64 = 6.9, commanded 3.1, 3.1 + 6.9 = 10: the gap
     * is just closed, true still 10. */
    CHECK(near(true_z(&s, 2740 * MS), 10.0));
    /* t = 2.84 s (0.84 s in): s = 0.5 + 10*0.74 = 7.9, commanded 2.1, true = 2.1 + 6.9 = 9.0. */
    CHECK(near(cmd_z(&s, 2840 * MS), 2.1));
    CHECK(near(true_z(&s, 2840 * MS), 9.0));
    /* t = 3.05 s (1.05 s in): commanded 10 - 9.875 = 0.125, true = 0.125 + 6.9 = 7.025. */
    CHECK(near(true_z(&s, 3050 * MS), 7.025));
    /* End, 3.1 s: commanded 0, true 6.9: the stage sits a whole backlash above the command. */
    CHECK(near(cmd_z(&s, 3100 * MS), 0.0));
    CHECK(near(rep_z(&s, 3100 * MS), 0.0));
    CHECK(near(true_z(&s, 3100 * MS), 6.9));

    CHECK(move_to(&s, 4 * S, 10.0) == MOTION_OK);
    /* t = 4.6 s: commanded 5.5 < 6.9, so true stays at 6.9. */
    CHECK(near(cmd_z(&s, 4600 * MS), 5.5));
    CHECK(near(true_z(&s, 4600 * MS), 6.9));
    /* t = 5.05 s: commanded 9.875 > 6.9, true = 9.875. */
    CHECK(near(true_z(&s, 5050 * MS), 9.875));
    CHECK(near(true_z(&s, 5100 * MS), 10.0));
}

/*
 * Take-up move, then an upward sweep (docs/plan.md, "Backlash is taken up before every sweep").
 * Set up at 20 at t = 0, then down to 10: true ends at min(20, 10 + 6.9) = 16.9.
 *
 * Without take-up, a sweep 10 -> 14 would see a still stage: true = max(16.9, commanded) and
 * commanded never passes 14.
 *
 * With take-up: down to 2.1 (7.9 below the start, more than the 6.9 backlash), then up to 10.
 *  - Down 10 -> 2.1 at 2 s: 7.9 um, cruise (7.9 - 1)/10 = 0.69 s, T = 0.89 s, ends 2.89 s.
 *    True ends at min(16.9, 2.1 + 6.9) = 9.0.
 *  - Up 2.1 -> 10 at 3 s: same T, ends 3.89 s. True = max(9.0, commanded): 10 at the end.
 *  - Sweep 10 -> 14 at 4 s: 4 um, cruise (4 - 1)/10 = 0.3 s, T = 0.5 s, ends 4.5 s.
 *    True = commanded the whole way.
 */
static void test_takeup_then_sweep(void)
{
    struct motion_params p = test_params();

    /* Without take-up. */
    struct motion_stage n;
    CHECK(motion_stage_init(&n, &p, 0, 20.0) == MOTION_OK);
    CHECK(move_to(&n, 0, 10.0) == MOTION_OK);
    CHECK(near(true_z(&n, 1100 * MS), 16.9));
    CHECK(move_to(&n, 2 * S, 14.0) == MOTION_OK);
    /* t = 2.25 s: s = 0.5 + 10*0.15 = 2.0, commanded 12; true = max(16.9, 12) = 16.9. */
    CHECK(near(cmd_z(&n, 2250 * MS), 12.0));
    CHECK(near(true_z(&n, 2250 * MS), 16.9));
    CHECK(near(true_z(&n, 2500 * MS), 16.9));   /* end: commanded 14, still 16.9 */

    /* With take-up. */
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 20.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    CHECK(near(true_z(&s, 1100 * MS), 16.9));

    CHECK(move_to(&s, 2 * S, 2.1) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t_end_ns == 2890 * MS);
    CHECK(near(true_z(&s, 2890 * MS), 9.0));

    CHECK(move_to(&s, 3 * S, 10.0) == MOTION_OK);
    /* t = 3.6 s: commanded 2.1 + 5.5 = 7.6 < 9.0, true stays 9.0. */
    CHECK(near(cmd_z(&s, 3600 * MS), 7.6));
    CHECK(near(true_z(&s, 3600 * MS), 9.0));
    CHECK(near(true_z(&s, 3890 * MS), 10.0));   /* end: backlash taken up, true = commanded */

    CHECK(move_to(&s, 4 * S, 14.0) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t_end_ns == 4500 * MS);
    /* t = 4.05 s: s = 100*0.05^2/2 = 0.125, so 10.125 for both. */
    CHECK(near(cmd_z(&s, 4050 * MS), 10.125));
    CHECK(near(true_z(&s, 4050 * MS), 10.125));
    /* t = 4.25 s: s = 0.5 + 10*0.15 = 2.0, so 12 for both. */
    CHECK(near(cmd_z(&s, 4250 * MS), 12.0));
    CHECK(near(true_z(&s, 4250 * MS), 12.0));
    CHECK(near(true_z(&s, 4500 * MS), 14.0));
}

/*
 * Step rounding: reported z = commanded z rounded to the nearest 0.05 um.
 * Up 0 -> 10 at t = 0:
 *   t = 0.02 s: commanded 100*0.02^2/2 = 0.02,  0.4 steps -> 0 -> 0.00
 *   t = 0.03 s: commanded 100*0.03^2/2 = 0.045, 0.9 steps -> 1 -> 0.05
 *   t = 0.04 s: commanded 100*0.04^2/2 = 0.08,  1.6 steps -> 2 -> 0.10
 *   t = 0.6 s:  commanded 5.5, 110 steps exactly -> 5.5
 * Down 0 -> -10 at t = 0:
 *   t = 0.04 s: commanded -0.08, -1.6 steps -> -2 -> -0.10
 */
static void test_step_rounding(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    CHECK(near(cmd_z(&s, 20 * MS), 0.02));
    CHECK(near(rep_z(&s, 20 * MS), 0.0));
    CHECK(near(cmd_z(&s, 30 * MS), 0.045));
    CHECK(near(rep_z(&s, 30 * MS), 0.05));
    CHECK(near(true_z(&s, 30 * MS), 0.045));   /* true z is not rounded */
    CHECK(near(cmd_z(&s, 40 * MS), 0.08));
    CHECK(near(rep_z(&s, 40 * MS), 0.10));
    CHECK(near(rep_z(&s, 600 * MS), 5.5));

    struct motion_stage d;
    CHECK(motion_stage_init(&d, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&d, 0, -10.0) == MOTION_OK);
    CHECK(near(cmd_z(&d, 40 * MS), -0.08));
    CHECK(near(rep_z(&d, 40 * MS), -0.10));
}

/*
 * Command delay 50 ms. Set up at 0 at t = 0; up 0 -> 10 commanded at 1 s.
 * The commanded plan starts at 1 s; the true motion starts at 1.05 s, 50 ms behind.
 *   t = 1.05 s: commanded s(0.05) = 0.125; true s(0) = 0
 *   t = 1.10 s: commanded s(0.10) = 0.5;   true s(0.05) = 0.125
 *   t = 2.10 s: commanded 10 (end);        true s(1.05) = 9.875
 *   t = 2.15 s: true 10
 * Then down 10 -> 0 commanded at 2.1 s, exactly at the commanded end (allowed).
 *   t = 2.12 s: commanded 10 - 100*0.02^2/2 = 9.98.
 *               True is still in the first move: s(1.07) = 10 - 100*0.03^2/2 = 9.955.
 *   t = 2.15 s: true motion of the down move just starting; true = 10.
 */
static void test_command_delay(void)
{
    struct motion_params p = test_params();
    p.cmd_delay_ns = 50 * MS;
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 1 * S, 10.0) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t0_ns == 1 * S);   /* the plan shows no delay */

    CHECK(near(cmd_z(&s, 1050 * MS), 0.125));
    CHECK(near(true_z(&s, 1050 * MS), 0.0));
    CHECK(near(cmd_z(&s, 1100 * MS), 0.5));
    CHECK(near(true_z(&s, 1100 * MS), 0.125));
    CHECK(near(cmd_z(&s, 2100 * MS), 10.0));
    CHECK(near(true_z(&s, 2100 * MS), 9.875));
    CHECK(near(true_z(&s, 2150 * MS), 10.0));

    CHECK(move_to(&s, 2100 * MS, 0.0) == MOTION_OK);
    CHECK(near(cmd_z(&s, 2120 * MS), 9.98));
    CHECK(near(true_z(&s, 2120 * MS), 9.955));
    CHECK(near(true_z(&s, 2150 * MS), 10.0));
}

/* Drift 0.01 um/s from setup at t = 2 s, z = 5.0, no moves.
 *   t = 12 s: 10 s of drift, 0.01*10 = 0.1, true 5.1; commanded and reported stay 5.0.
 *   t = 1 s (before setup): no drift, true 5.0. */
static void test_drift(void)
{
    struct motion_params p = test_params();
    p.drift_um_s = 0.01;
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 2 * S, 5.0) == MOTION_OK);
    CHECK(near(true_z(&s, 12 * S), 5.1));
    CHECK(near(cmd_z(&s, 12 * S), 5.0));
    CHECK(near(rep_z(&s, 12 * S), 5.0));
    CHECK(near(true_z(&s, 1 * S), 5.0));
}

/*
 * Seeded drift: drift_um_s = 0.01, stage set up at 0 at t = 0, no moves. Then true z at time t
 * is just rate * t, so at t = 10 s it is 10 * rate.
 */
static void test_seeded_drift(void)
{
    /* splitmix64 against a published reference value, not this code's output: from seed
     * 1234567 the first output is 6457827717110365317. */
    uint64_t st = 1234567;
    CHECK(motion_splitmix64(&st) == UINT64_C(6457827717110365317));

    struct motion_params p = test_params();
    p.drift_um_s = 0.01;

    /* Seed 0: no draw, the rate is exactly 0.01; at 10 s true z = 0.01 * 10 = 0.1. */
    p.drift_seed = 0;
    CHECK(motion_drift_rate(&p) == 0.01);
    struct motion_stage s0;
    CHECK(motion_stage_init(&s0, &p, 0, 0.0) == MOTION_OK);
    CHECK(near(true_z(&s0, 10 * S), 0.1));

    /* The same seed gives identical true z, bit for bit, at every time asked. */
    p.drift_seed = 42;
    struct motion_stage a, b;
    CHECK(motion_stage_init(&a, &p, 0, 0.0) == MOTION_OK);
    CHECK(motion_stage_init(&b, &p, 0, 0.0) == MOTION_OK);
    CHECK(true_z(&a, 1 * S) == true_z(&b, 1 * S));
    CHECK(true_z(&a, 10 * S) == true_z(&b, 10 * S));
    CHECK(true_z(&a, 3600 * S) == true_z(&b, 3600 * S));
    /* And it is the drawn rate times 10 s, with no moves. */
    CHECK(near(true_z(&a, 10 * S), 10.0 * motion_drift_rate(&p)));

    /*
     * Pinned rate (m04 review): seed 1234567, drift_um_s 0.01. Worked by hand from the mapping
     * in motion_drift_rate():
     *   x = first splitmix64 output = 6457827717110365317 (checked above)
     *   x >> 11 = 6457827717110365317 / 2048, rounded down = 3153236189995295
     *   u = 3153236189995295 / 2^53 = 3153236189995295 / 9007199254740992 = 0.3500795420...
     *   rate = 0.01 * (2u - 1) = 0.01 * (0.7001590840 - 1) = 0.01 * -0.2998409160
     *        = -0.0029984092 um/s (to 10 decimals; worked with exact fractions:
     *          -0.00299840915957...)
     * So with no moves, true z at 10 s = 10 * rate = -0.029984092 um.
     */
    p.drift_seed = 1234567;
    CHECK(fabs(motion_drift_rate(&p) - (-0.0029984092)) < 1e-9);
    struct motion_stage pinned;
    CHECK(motion_stage_init(&pinned, &p, 0, 0.0) == MOTION_OK);
    CHECK(fabs(true_z(&pinned, 10 * S) - (-0.029984092)) < 1e-8);

    /* Two different seeds give different rates. */
    struct motion_params q = p;
    p.drift_seed = 1;
    q.drift_seed = 2;
    CHECK(motion_drift_rate(&p) != motion_drift_rate(&q));

    /* Every drawn rate lies within +-0.01, and both signs occur over 10000 seeds. */
    int in_range = 1, neg = 0, pos = 0;
    for (uint64_t seed = 1; seed <= 10000; seed++) {
        p.drift_seed = seed;
        double r = motion_drift_rate(&p);
        if (!(r >= -0.01 && r <= 0.01))
            in_range = 0;
        if (r < 0.0)
            neg = 1;
        if (r > 0.0)
            pos = 1;
    }
    CHECK(in_range);
    CHECK(neg && pos);
}

/*
 * No ramp (accel 0, the firmware default): full speed from the first step.
 * Plan 0 -> 10 um at 10 um/s, commanded at t0 = 1 s: no speeding up, the whole move is cruise,
 * 10 / 10 = 1.0 s, so it ends at 2 s, and z rises in a straight line, 10 um per second:
 *   1.25 s: 0.25 * 10 = 2.5;  1.5 s: 5.0;  1.999 s: 9.99;  2 s: 10.0.
 * Downward 10 -> 4 at 10 um/s from 0: 6 / 10 = 0.6 s; at 0.3 s, 10 - 3 = 7.0.
 * A one-step move, 0 -> 0.05 at 10 um/s: 0.05 / 10 = 0.005 s = 5 ms. With a ramp at 100 um/s^2
 * it is a triangle instead: half the distance (0.025) speeding up, a*t^2/2 = 0.025, so
 * t = sqrt(0.05 / 100) = sqrt(0.0005) = 0.0223607 s, twice that = 0.0447214 s = 44721360 ns.
 */
static void test_no_ramp_plan(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 1 * S, 0.0, 10.0, 10.0, 0.0) == MOTION_OK);
    CHECK(near(m.t_ramp_s, 0.0));
    CHECK(near(m.t_cruise_s, 1.0));
    CHECK(near(m.v_peak_um_s, 10.0));
    CHECK(m.duration_ns == 1 * S);
    CHECK(m.t_end_ns == 2 * S);
    CHECK(near(motion_move_z_at(&m, 1 * S), 0.0));
    CHECK(near(motion_move_z_at(&m, 1250 * MS), 2.5));
    CHECK(near(motion_move_z_at(&m, 1500 * MS), 5.0));
    CHECK(near(motion_move_z_at(&m, 1999 * MS), 9.99));
    CHECK(near(motion_move_z_at(&m, 2 * S), 10.0));

    CHECK(motion_move_plan(&m, 0, 10.0, 4.0, 10.0, 0.0) == MOTION_OK);
    CHECK(m.duration_ns == 600 * MS);
    CHECK(near(motion_move_z_at(&m, 300 * MS), 7.0));

    CHECK(motion_move_plan(&m, 0, 0.0, 0.05, 10.0, 0.0) == MOTION_OK);
    CHECK(m.duration_ns == 5 * MS);
    CHECK(motion_move_plan(&m, 0, 0.0, 0.05, 10.0, 100.0) == MOTION_OK);
    CHECK(m.duration_ns == 44721360);   /* 2 * sqrt(0.0005) s = 0.04472135955 s */

    /* Zero-length move with no ramp: ends at once. */
    CHECK(motion_move_plan(&m, 5 * S, 3.0, 3.0, 10.0, 0.0) == MOTION_OK);
    CHECK(m.duration_ns == 0);

    /* Negative acceleration is still refused. */
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 10.0, -1.0) == MOTION_EINVAL);
}

/*
 * No ramp on the stage, with backlash 6.9 um: take-up down, then sweep up.
 * Set up at 10 at t = 0 (last approach upward, so true = commanded = 10).
 * At 0 s, down to 2: 8 um at 10 um/s = 0.8 s, ends at 0.8 s.
 *   Going down, true z = min(10, commanded + 6.9). Commanded at t: 10 - 10t.
 *   0.5 s: commanded 5.0, 5.0 + 6.9 = 11.9 > 10, so true stays 10.0 (in the gap).
 *   0.7 s: commanded 3.0, 3.0 + 6.9 = 9.9, true 9.9.
 *   0.8 s: commanded 2.0, true 8.9.
 * At 1 s, up to 12: 10 um at 10 um/s = 1.0 s, ends at 2 s. Commanded at t: 2 + 10(t - 1).
 *   Going up, true z = max(8.9, commanded).
 *   1.5 s: commanded 7.0 < 8.9, true 8.9.   1.8 s: commanded 10.0, true 10.0.
 *   2.0 s: true 12.0. Reported z at 1.5 s: 7.0 is a whole number of 0.05 um steps, 7.0.
 * The same with a 50 ms command delay: true z at t is the value above at t - 0.05 s:
 *   1.85 s -> as at 1.8 s, 10.0;   0.75 s -> as at 0.7 s, 9.9.
 */
static void test_no_ramp_stage(void)
{
    struct motion_params p = test_params();
    p.accel_um_s2 = 0.0;
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 10.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 2.0) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t_end_ns == 800 * MS);
    CHECK(near(true_z(&s, 500 * MS), 10.0));
    CHECK(near(true_z(&s, 700 * MS), 9.9));
    CHECK(near(true_z(&s, 800 * MS), 8.9));
    CHECK(move_to(&s, 1 * S, 12.0) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t_end_ns == 2 * S);
    CHECK(near(true_z(&s, 1500 * MS), 8.9));
    CHECK(near(cmd_z(&s, 1500 * MS), 7.0));
    CHECK(near(rep_z(&s, 1500 * MS), 7.0));
    CHECK(near(true_z(&s, 1800 * MS), 10.0));
    CHECK(near(true_z(&s, 2 * S), 12.0));

    p.cmd_delay_ns = 50 * MS;
    CHECK(motion_stage_init(&s, &p, 0, 10.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 2.0) == MOTION_OK);
    CHECK(near(true_z(&s, 750 * MS), 9.9));
    CHECK(move_to(&s, 1 * S, 12.0) == MOTION_OK);
    CHECK(near(true_z(&s, 1850 * MS), 10.0));
    CHECK(near(cmd_z(&s, 1800 * MS), 10.0));   /* the plan is not delayed */
}

/* A new command before the last move's planned end is refused. 0 -> 10 at 0 ends at 1.1 s. */
static void test_busy(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    CHECK(move_to(&s, 1 * S, 0.0) == MOTION_EBUSY);
    CHECK(move_to(&s, 1100 * MS, 0.0) == MOTION_OK);
}

/* Overflow and bad input. */
static void test_overflow_and_invalid(void)
{
    struct motion_move m;
    /* 10 um takes 1.1 s; starting 1 us before INT64_MAX, the end does not fit. */
    CHECK(motion_move_plan(&m, INT64_MAX - 1000, 0.0, 10.0, 10.0, 100.0) == MOTION_EOVERFLOW);
    /* 10 um at 1e-12 um/s takes about 1e13 s = 1e22 ns, more than INT64_MAX (about 9.2e18). */
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 1e-12, 100.0) == MOTION_EOVERFLOW);
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 0.0, 100.0) == MOTION_EINVAL);
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 10.0, -1.0) == MOTION_EINVAL);
    CHECK(motion_move_plan(&m, 0, 0.0, NAN, 10.0, 100.0) == MOTION_EINVAL);

    /* With a 50 ms delay, t - delay for t near INT64_MIN does not fit. */
    struct motion_params p = test_params();
    p.cmd_delay_ns = 50 * MS;
    struct motion_stage s;
    double z = 123.0;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(motion_stage_true_z(&s, INT64_MIN + 10, &z) == MOTION_EOVERFLOW);
    CHECK(z == 123.0);   /* left unchanged on error */

    /* Drift since setup: setup at INT64_MIN + 1, asked at INT64_MAX, the difference does
     * not fit. */
    struct motion_params q = test_params();
    q.drift_um_s = 0.01;
    CHECK(motion_stage_init(&s, &q, INT64_MIN + 1, 0.0) == MOTION_OK);
    CHECK(motion_stage_true_z(&s, INT64_MAX, &z) == MOTION_EOVERFLOW);

    struct motion_params bad = test_params();
    bad.step_um = 0.0;
    CHECK(motion_stage_init(&s, &bad, 0, 0.0) == MOTION_EINVAL);
    bad = test_params();
    bad.cmd_delay_ns = -1;
    CHECK(motion_stage_init(&s, &bad, 0, 0.0) == MOTION_EINVAL);
}

/* History: the stage keeps the last MOTION_HISTORY (4) moves.
 * Set up at 0 at t = 0, then up 1 um at 1, 2, 3, 4 s (targets 1, 2, 3, 4).
 * A 1 um move: speeding up covers exactly 0.5 and slowing down 0.5, so no cruise, T = 0.2 s.
 * After four commands the setup entry has fallen off: t = 0.5 s is too old.
 * t = 1.5 s is in the first kept move, after its end: commanded 1.0. */
static void test_history(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 1 * S, 1.0) == MOTION_OK);
    CHECK(move_to(&s, 2 * S, 2.0) == MOTION_OK);
    CHECK(move_to(&s, 3 * S, 3.0) == MOTION_OK);
    CHECK(near(cmd_z(&s, 500 * MS), 0.0));   /* setup still kept */
    CHECK(move_to(&s, 4 * S, 4.0) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->duration_ns == 200 * MS);

    double z;
    CHECK(motion_stage_commanded_z(&s, 500 * MS, &z) == MOTION_ETOOOLD);
    CHECK(motion_stage_true_z(&s, 500 * MS, &z) == MOTION_ETOOOLD);
    CHECK(near(cmd_z(&s, 1500 * MS), 1.0));
    CHECK(near(true_z(&s, 1500 * MS), 1.0));
    CHECK(near(true_z(&s, 5 * S), 4.0));
}

int main(void)
{
    test_defaults();
    test_trapezoid();
    test_triangle();
    test_zero_length();
    test_before_and_after();
    test_reversal();
    test_takeup_then_sweep();
    test_step_rounding();
    test_command_delay();
    test_drift();
    test_seeded_drift();
    test_no_ramp_plan();
    test_no_ramp_stage();
    test_busy();
    test_overflow_and_invalid();
    test_history();
    return TEST_DONE();
}
