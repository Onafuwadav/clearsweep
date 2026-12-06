/*
 * test_frameclock.c: lib/frameclock, camd's frame clock, jitter and missed count.
 * Expected values are worked out by hand in the comments.
 */
#include "test.h"
#include "../lib/frameclock/frameclock.h"

#include <stdint.h>

int main(void)
{
    /* T: 1e9 / 30 = 33,333,333.33 ns, rounded to 33,333,333. 1e9 / 7 = 142,857,142.86 ->
     * 142,857,143. Out of range: 0. */
    CHECK(frameclock_period_ns(30) == 33333333);
    CHECK(frameclock_period_ns(7) == 142857143);
    CHECK(frameclock_period_ns(1) == 1000000000);
    CHECK(frameclock_period_ns(1000) == 1000000);
    CHECK(frameclock_period_ns(0) == 0);
    CHECK(frameclock_period_ns(-30) == 0);
    CHECK(frameclock_period_ns(1001) == 0);

    /* Frame at now, with t0 = 1,000 and T = 100: now 1,000 -> 0; 1,099 -> 0; 1,100 -> 1;
     * 1,250 -> 2; before t0 -> -1; T = 0 -> -1. */
    CHECK(frameclock_frame_at(1000, 100, 1000) == 0);
    CHECK(frameclock_frame_at(1000, 100, 1099) == 0);
    CHECK(frameclock_frame_at(1000, 100, 1100) == 1);
    CHECK(frameclock_frame_at(1000, 100, 1250) == 2);
    CHECK(frameclock_frame_at(1000, 100, 999) == -1);
    CHECK(frameclock_frame_at(1000, 0, 2000) == -1);
    /* A realistic t0 (an hour of uptime) and an hour of frames at 30 fps: 108,000 frames.
     * now = t0 + 108,000 x 33,333,333 exactly -> frame 108,000; 1 ns earlier -> 107,999. */
    int64_t t0 = INT64_C(3600000000000);
    int64_t T = 33333333;
    CHECK(frameclock_frame_at(t0, T, t0 + 108000 * T) == 108000);
    CHECK(frameclock_frame_at(t0, T, t0 + 108000 * T - 1) == 107999);
    CHECK(frameclock_t_k(t0, T, 108000) == t0 + INT64_C(3599999964000));
    CHECK(frameclock_t_k(1000, 100, 0) == 1000);
    CHECK(frameclock_t_k(1000, 100, 3) == 1300);

    /* Missed count: no previous frame -> 0; previous 10, now 11 -> 0; now 16 -> 5 (11..15);
     * the same frame again -> 0; an older frame (cannot happen) -> 0. */
    CHECK(frameclock_missed(0, 0, 50) == 0);
    CHECK(frameclock_missed(1, 10, 11) == 0);
    CHECK(frameclock_missed(1, 10, 16) == 5);
    CHECK(frameclock_missed(1, 10, 10) == 0);
    CHECK(frameclock_missed(1, 10, 9) == 0);

    /* Jitter. Zero size -> always 0. */
    CHECK(frameclock_jitter_ns(1001, 0, 0) == 0);
    CHECK(frameclock_jitter_ns(1001, 77, 0) == 0);
    CHECK(frameclock_jitter_ns(1001, 77, -5) == 0);

    /* Size 2 ms (the moderate setting): every value in [-2,000,000, +2,000,000], the same for
     * the same (seed, k), different seeds give different values, and over 30,000 frames the
     * draws cover the range evenly: the mean is near 0 (the standard error of the mean of an
     * even draw over +-J is J / sqrt(3 x 30,000) = 6,667 ns; 5 of those is 33,333 ns), and the
     * smallest and largest come within 1% of the ends. */
    const int64_t J = 2000000;
    int in_range = 1, repeatable = 1, differs = 0;
    int64_t lo = J, hi = -J;
    double sum = 0;
    const int N = 30000;
    for (int64_t k = 0; k < N; k++) {
        int64_t j = frameclock_jitter_ns(1001, k, J);
        if (j < -J || j > J) in_range = 0;
        if (frameclock_jitter_ns(1001, k, J) != j) repeatable = 0;
        if (frameclock_jitter_ns(1002, k, J) != j) differs++;
        if (j < lo) lo = j;
        if (j > hi) hi = j;
        sum += (double)j;
    }
    double mean = sum / N;
    CHECK(in_range);
    CHECK(repeatable);
    CHECK(differs > N * 99 / 100);
    CHECK(mean > -33333 && mean < 33333);
    CHECK(lo < -J + J / 100);
    CHECK(hi > J - J / 100);

    /* Size 1 ns: only -1, 0 and +1, and each appears (about a third of the time each). */
    int seen[3] = { 0, 0, 0 };
    for (int64_t k = 0; k < 3000; k++) {
        int64_t j = frameclock_jitter_ns(5, k, 1);
        if (j >= -1 && j <= 1) seen[j + 1]++;
    }
    CHECK(seen[0] + seen[1] + seen[2] == 3000);
    CHECK(seen[0] > 800 && seen[1] > 800 && seen[2] > 800);

    /* Neighbouring frames are not correlated in an obvious way: the jitter of k and k+1 have
     * different signs about half the time (expected 50%; 45% to 55% over 30,000 pairs is far
     * wider than the chance spread, about 0.3%). */
    int flips = 0;
    for (int64_t k = 0; k < N; k++)
        if ((frameclock_jitter_ns(42, k, J) < 0) != (frameclock_jitter_ns(42, k + 1, J) < 0))
            flips++;
    CHECK(flips > N * 45 / 100 && flips < N * 55 / 100);

    return TEST_DONE();
}
