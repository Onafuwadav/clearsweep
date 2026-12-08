// Host tests for lib/motion: trapezoid moves, backlash, delay and drift, worked by hand.

#include "test.h"
#include "../lib/motion/motion.h"

#include <math.h>
#include <stdint.h>

// Default stage: v 10 µm/s, a 100 µm/s^2, step 0.05 µm, backlash 6.9 µm, no drift or delay;
// so speeding up takes 0.1 s over 0.5 µm and a 10 µm move takes 0.1 + 0.9 + 0.1 = 1.1 s.

// one second in ns
#define S  INT64_C(1000000000)
// one millisecond in ns
#define MS INT64_C(1000000)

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

// Each helper returns NAN if the call failed, so a failed call also fails the near() check.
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
    // ASSUMPTION: backlash 6.9 µm, from the OpenFlexure paper.
    CHECK(near(p.backlash_um, 6.9));
    // ASSUMPTION: step 0.05 µm.
    CHECK(near(p.step_um, 0.05));
    // ASSUMPTION: one sweep speed, 10 µm/s.
    CHECK(near(p.speed_um_s, 10.0));
    // ASSUMPTION: accel 100 µm/s^2, the rate claims are made at.
    CHECK(near(p.accel_um_s2, 100.0));
    // zero by default, for debugging
    CHECK(p.cmd_delay_ns == 0);
    // default: fixed drift rate
    CHECK(p.drift_seed == 0);
}

// Trapezoid: 0 -> 10 um, commanded at t0 = 1 s. tr = 0.1 s, cruise 0.9 s, T = 1.1 s.
static void test_trapezoid(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 1 * S, 0.0, 10.0, 10.0, 100.0) == MOTION_OK);
    CHECK(near(m.t_ramp_s, 0.1));
    CHECK(near(m.t_cruise_s, 0.9));
    CHECK(near(m.v_peak_um_s, 10.0));
    // 1.1 s
    CHECK(m.duration_ns == 1100 * MS);
    // 1 s + 1.1 s
    CHECK(m.t_end_ns == 2100 * MS);
    // t=0.05: 100*0.05^2/2 = 0.125
    CHECK(near(motion_move_z_at(&m, 1050 * MS), 0.125));
    // t=0.1: end of speed-up, 0.5
    CHECK(near(motion_move_z_at(&m, 1100 * MS), 0.5));
    // t=0.6: 0.5 + 10*0.5 = 5.5
    CHECK(near(motion_move_z_at(&m, 1600 * MS), 5.5));
    // t=1.05: 10 - 100*0.05^2/2
    CHECK(near(motion_move_z_at(&m, 2050 * MS), 9.875));
    // t=T: at the target
    CHECK(near(motion_move_z_at(&m, 2100 * MS), 10.0));
}

// Triangle: 2.0 -> 1.75 µm is shorter than the 1 µm full speed needs: each half 0.125 µm,
// so tr = 0.05 s, peak 5 µm/s, T = 0.1 s.
static void test_triangle(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 0, 2.0, 1.75, 10.0, 100.0) == MOTION_OK);
    CHECK(near(m.t_ramp_s, 0.05));
    CHECK(near(m.t_cruise_s, 0.0));
    CHECK(near(m.v_peak_um_s, 5.0));
    CHECK(m.duration_ns == 100 * MS);
    // s = 100*0.025^2/2 = 0.03125
    CHECK(near(motion_move_z_at(&m, 25 * MS), 1.96875));
    // s = 0.125, the half-way point
    CHECK(near(motion_move_z_at(&m, 50 * MS), 1.875));
    // s = 0.25 - 0.03125 = 0.21875
    CHECK(near(motion_move_z_at(&m, 75 * MS), 1.78125));
    CHECK(near(motion_move_z_at(&m, 100 * MS), 1.75));
}

// Zero-length move: 3.0 -> 3.0 at t0 = 5 s. No distance, so no time: duration 0.
static void test_zero_length(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 5 * S, 3.0, 3.0, 10.0, 100.0) == MOTION_OK);
    CHECK(m.duration_ns == 0);
    CHECK(m.t_end_ns == 5 * S);
    CHECK(near(motion_move_z_at(&m, 4 * S), 3.0));
    CHECK(near(motion_move_z_at(&m, 5 * S), 3.0));
    CHECK(near(motion_move_z_at(&m, 6 * S), 3.0));

    // On a stage, a zero-length move leaves all three positions where they were.
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 3.0) == MOTION_OK);
    CHECK(move_to(&s, 5 * S, 3.0) == MOTION_OK);
    CHECK(near(cmd_z(&s, 6 * S), 3.0));
    // 3.0 / 0.05 = 60 steps exactly
    CHECK(near(rep_z(&s, 6 * S), 3.0));
    CHECK(near(true_z(&s, 6 * S), 3.0));
}

// t before the start and after the end. Same 0 -> 10 move at t0 = 1 s (ends 2.1 s).
static void test_before_and_after(void)
{
    struct motion_move m;
    CHECK(motion_move_plan(&m, 1 * S, 0.0, 10.0, 10.0, 100.0) == MOTION_OK);
    // before: start z
    CHECK(near(motion_move_z_at(&m, 0), 0.0));
    // 1 ms before: still start z
    CHECK(near(motion_move_z_at(&m, 999 * MS), 0.0));
    // long after: target z
    CHECK(near(motion_move_z_at(&m, 10 * S), 10.0));

    // On a stage set up at 4.0 at t = 2 s: before setup it was at rest at 4.0.
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 2 * S, 4.0) == MOTION_OK);
    // 10 um up, ends 4.1 s
    CHECK(move_to(&s, 3 * S, 14.0) == MOTION_OK);
    CHECK(near(cmd_z(&s, 1 * S), 4.0));
    CHECK(near(true_z(&s, 1 * S), 4.0));
    // after setup, before the command
    CHECK(near(cmd_z(&s, 2500 * MS), 4.0));
    CHECK(near(cmd_z(&s, 9 * S), 14.0));
    // upward move: true follows commanded
    CHECK(near(true_z(&s, 9 * S), 14.0));
}

// Backlash 6.9 µm: up 0 -> 10, then down 10 -> 0 (true = min(10, cmd + 6.9)),
// then up 0 -> 10 (true = max(6.9, cmd)), each 1.1 s long.
static void test_reversal(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);

    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    // commanded 5.5, no gap to take up
    CHECK(near(true_z(&s, 600 * MS), 5.5));
    CHECK(near(true_z(&s, 1100 * MS), 10.0));

    CHECK(move_to(&s, 2 * S, 0.0) == MOTION_OK);
    // t = 2.6 s (0.6 s in): commanded = 10 - 5.5 = 4.5; 4.5 + 6.9 = 11.4 > 10, so true = 10.
    CHECK(near(cmd_z(&s, 2600 * MS), 4.5));
    CHECK(near(true_z(&s, 2600 * MS), 10.0));
    // t = 2.74 s (0.74 s in): s = 0.5 + 10*0.64 = 6.9, commanded 3.1, 3.1 + 6.9 = 10: the gap
    // is just closed, true still 10.
    CHECK(near(true_z(&s, 2740 * MS), 10.0));
    // t = 2.84 s (0.84 s in): s = 0.5 + 10*0.74 = 7.9, commanded 2.1, true = 2.1 + 6.9 = 9.0.
    CHECK(near(cmd_z(&s, 2840 * MS), 2.1));
    CHECK(near(true_z(&s, 2840 * MS), 9.0));
    // t = 3.05 s (1.05 s in): commanded 10 - 9.875 = 0.125, true = 0.125 + 6.9 = 7.025.
    CHECK(near(true_z(&s, 3050 * MS), 7.025));
    // End, 3.1 s: commanded 0, true 6.9: the stage sits a whole backlash above the command.
    CHECK(near(cmd_z(&s, 3100 * MS), 0.0));
    CHECK(near(rep_z(&s, 3100 * MS), 0.0));
    CHECK(near(true_z(&s, 3100 * MS), 6.9));

    CHECK(move_to(&s, 4 * S, 10.0) == MOTION_OK);
    // t = 4.6 s: commanded 5.5 < 6.9, so true stays at 6.9.
    CHECK(near(cmd_z(&s, 4600 * MS), 5.5));
    CHECK(near(true_z(&s, 4600 * MS), 6.9));
    // t = 5.05 s: commanded 9.875 > 6.9, true = 9.875.
    CHECK(near(true_z(&s, 5050 * MS), 9.875));
    CHECK(near(true_z(&s, 5100 * MS), 10.0));
}

// From 20 down to 10 true ends at 16.9, so a 10 -> 14 sweep would see a still stage; take-up
// down to 2.1 (true 9.0) and up to 10 makes true = commanded through the whole sweep.
static void test_takeup_then_sweep(void)
{
    struct motion_params p = test_params();

    // Without take-up.
    struct motion_stage n;
    CHECK(motion_stage_init(&n, &p, 0, 20.0) == MOTION_OK);
    CHECK(move_to(&n, 0, 10.0) == MOTION_OK);
    CHECK(near(true_z(&n, 1100 * MS), 16.9));
    CHECK(move_to(&n, 2 * S, 14.0) == MOTION_OK);
    // t = 2.25 s: s = 0.5 + 10*0.15 = 2.0, commanded 12; true = max(16.9, 12) = 16.9.
    CHECK(near(cmd_z(&n, 2250 * MS), 12.0));
    CHECK(near(true_z(&n, 2250 * MS), 16.9));
    // end: commanded 14, still 16.9
    CHECK(near(true_z(&n, 2500 * MS), 16.9));

    // With take-up.
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 20.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    CHECK(near(true_z(&s, 1100 * MS), 16.9));

    CHECK(move_to(&s, 2 * S, 2.1) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t_end_ns == 2890 * MS);
    CHECK(near(true_z(&s, 2890 * MS), 9.0));

    CHECK(move_to(&s, 3 * S, 10.0) == MOTION_OK);
    // t = 3.6 s: commanded 2.1 + 5.5 = 7.6 < 9.0, true stays 9.0.
    CHECK(near(cmd_z(&s, 3600 * MS), 7.6));
    CHECK(near(true_z(&s, 3600 * MS), 9.0));
    // end: backlash taken up, true = commanded
    CHECK(near(true_z(&s, 3890 * MS), 10.0));

    CHECK(move_to(&s, 4 * S, 14.0) == MOTION_OK);
    CHECK(motion_stage_last_move(&s)->t_end_ns == 4500 * MS);
    // t = 4.05 s: s = 100*0.05^2/2 = 0.125, so 10.125 for both.
    CHECK(near(cmd_z(&s, 4050 * MS), 10.125));
    CHECK(near(true_z(&s, 4050 * MS), 10.125));
    // t = 4.25 s: s = 0.5 + 10*0.15 = 2.0, so 12 for both.
    CHECK(near(cmd_z(&s, 4250 * MS), 12.0));
    CHECK(near(true_z(&s, 4250 * MS), 12.0));
    CHECK(near(true_z(&s, 4500 * MS), 14.0));
}

// Reported z = commanded rounded to 0.05 µm: up at 0.02, 0.03, 0.04 s commanded 0.02, 0.045,
// 0.08 -> 0.00, 0.05, 0.10; at 0.6 s 5.5 exactly; down at 0.04 s -0.08 -> -0.10.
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
    // true z is not rounded
    CHECK(near(true_z(&s, 30 * MS), 0.045));
    CHECK(near(cmd_z(&s, 40 * MS), 0.08));
    CHECK(near(rep_z(&s, 40 * MS), 0.10));
    CHECK(near(rep_z(&s, 600 * MS), 5.5));

    struct motion_stage d;
    CHECK(motion_stage_init(&d, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&d, 0, -10.0) == MOTION_OK);
    CHECK(near(cmd_z(&d, 40 * MS), -0.08));
    CHECK(near(rep_z(&d, 40 * MS), -0.10));
}

// Delay 50 ms, up 0 -> 10 at 1 s: at 1.05 s commanded 0.125, true 0; at 2.10 s 10 and 9.875.
// Down commanded at 2.1 s: at 2.12 s commanded 9.98, true 9.955 (still in the first move).
static void test_command_delay(void)
{
    struct motion_params p = test_params();
    p.cmd_delay_ns = 50 * MS;
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 1 * S, 10.0) == MOTION_OK);
    // the commanded plan has no delay
    CHECK(motion_stage_last_move(&s)->t0_ns == 1 * S);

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

// Drift 0.01 µm/s from setup at 2 s, z 5.0: true 5.1 at 12 s, 5.0 before setup;
// commanded and reported stay 5.0.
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

// Seeded drift: drift_um_s = 0.01, stage set up at 0 at t = 0, no moves. Then true z at time t
// is just rate * t, so at t = 10 s it is 10 * rate.
static void test_seeded_drift(void)
{
    // splitmix64 against a published reference value, not this code's output: from seed
    // 1234567 the first output is 6457827717110365317.
    uint64_t st = 1234567;
    CHECK(motion_splitmix64(&st) == UINT64_C(6457827717110365317));

    struct motion_params p = test_params();
    p.drift_um_s = 0.01;

    // Seed 0: no draw, the rate is exactly 0.01; at 10 s true z = 0.01 * 10 = 0.1.
    p.drift_seed = 0;
    CHECK(motion_drift_rate(&p) == 0.01);
    struct motion_stage s0;
    CHECK(motion_stage_init(&s0, &p, 0, 0.0) == MOTION_OK);
    CHECK(near(true_z(&s0, 10 * S), 0.1));

    // The same seed gives identical true z, bit for bit, at every time asked.
    p.drift_seed = 42;
    struct motion_stage a, b;
    CHECK(motion_stage_init(&a, &p, 0, 0.0) == MOTION_OK);
    CHECK(motion_stage_init(&b, &p, 0, 0.0) == MOTION_OK);
    CHECK(true_z(&a, 1 * S) == true_z(&b, 1 * S));
    CHECK(true_z(&a, 10 * S) == true_z(&b, 10 * S));
    CHECK(true_z(&a, 3600 * S) == true_z(&b, 3600 * S));
    // And it is the drawn rate times 10 s, with no moves.
    CHECK(near(true_z(&a, 10 * S), 10.0 * motion_drift_rate(&p)));

    // Seed 1234567, drift 0.01 µm/s: splitmix64 6457827717110365317 >> 11 / 2^53 = u 0.35007954...;
    // rate = 0.01 (2u - 1) = -0.00299840916 µm/s, so true z at 10 s = -0.029984092 µm.
    p.drift_seed = 1234567;
    CHECK(fabs(motion_drift_rate(&p) - (-0.0029984092)) < 1e-9);
    struct motion_stage pinned;
    CHECK(motion_stage_init(&pinned, &p, 0, 0.0) == MOTION_OK);
    CHECK(fabs(true_z(&pinned, 10 * S) - (-0.029984092)) < 1e-8);

    // Two different seeds give different rates.
    struct motion_params q = p;
    p.drift_seed = 1;
    q.drift_seed = 2;
    CHECK(motion_drift_rate(&p) != motion_drift_rate(&q));

    // Every drawn rate lies within +-0.01, and both signs occur over 10000 seeds.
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

// No ramp (accel 0): 0 -> 10 at 10 µm/s from 1 s is a straight line ending at 2 s (5.0 at 1.5 s);
// one 0.05 µm step takes 5 ms, but with a 100 µm/s^2 ramp a triangle of 44721360 ns.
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
    // 2 * sqrt(0.0005) s = 0.04472135955 s
    CHECK(m.duration_ns == 44721360);

    // Zero-length move with no ramp: ends at once.
    CHECK(motion_move_plan(&m, 5 * S, 3.0, 3.0, 10.0, 0.0) == MOTION_OK);
    CHECK(m.duration_ns == 0);

    // Negative acceleration is still refused.
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 10.0, -1.0) == MOTION_EINVAL);
}

// No ramp, backlash 6.9: 10 down to 2 (true min(10, cmd + 6.9): 10.0, 9.9, 8.9 at 0.5, 0.7, 0.8 s),
// then up to 12 (true max(8.9, cmd)); with a 50 ms delay true z is the value 0.05 s earlier.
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
    // the commanded plan is not delayed
    CHECK(near(cmd_z(&s, 1800 * MS), 10.0));
}

// A new command before the last move's planned end is refused. 0 -> 10 at 0 ends at 1.1 s.
static void test_busy(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 0, 10.0) == MOTION_OK);
    CHECK(move_to(&s, 1 * S, 0.0) == MOTION_EBUSY);
    CHECK(move_to(&s, 1100 * MS, 0.0) == MOTION_OK);
}

// Overflow and bad input.
static void test_overflow_and_invalid(void)
{
    struct motion_move m;
    // 10 um takes 1.1 s; starting 1 us before INT64_MAX, the end does not fit.
    CHECK(motion_move_plan(&m, INT64_MAX - 1000, 0.0, 10.0, 10.0, 100.0) == MOTION_EOVERFLOW);
    // 10 um at 1e-12 um/s takes about 1e13 s = 1e22 ns, more than INT64_MAX (about 9.2e18).
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 1e-12, 100.0) == MOTION_EOVERFLOW);
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 0.0, 100.0) == MOTION_EINVAL);
    CHECK(motion_move_plan(&m, 0, 0.0, 10.0, 10.0, -1.0) == MOTION_EINVAL);
    CHECK(motion_move_plan(&m, 0, 0.0, NAN, 10.0, 100.0) == MOTION_EINVAL);

    // With a 50 ms delay, t - delay for t near INT64_MIN does not fit.
    struct motion_params p = test_params();
    p.cmd_delay_ns = 50 * MS;
    struct motion_stage s;
    double z = 123.0;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(motion_stage_true_z(&s, INT64_MIN + 10, &z) == MOTION_EOVERFLOW);
    // left unchanged on error
    CHECK(z == 123.0);

    // Drift since setup: setup at INT64_MIN + 1, asked at INT64_MAX, the difference does
    // not fit.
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

// The stage keeps the last 4 moves: setup at 0, then 1 µm up at 1, 2, 3, 4 s (T = 0.2 s each);
// t = 0.5 s has fallen off, t = 1.5 s is after the first kept move: commanded 1.0.
static void test_history(void)
{
    struct motion_params p = test_params();
    struct motion_stage s;
    CHECK(motion_stage_init(&s, &p, 0, 0.0) == MOTION_OK);
    CHECK(move_to(&s, 1 * S, 1.0) == MOTION_OK);
    CHECK(move_to(&s, 2 * S, 2.0) == MOTION_OK);
    CHECK(move_to(&s, 3 * S, 3.0) == MOTION_OK);
    // setup still kept
    CHECK(near(cmd_z(&s, 500 * MS), 0.0));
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
