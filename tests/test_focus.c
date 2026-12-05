/*
 * test_focus.c: tests for lib/focus, and measurement 1.
 *
 * Part 1, hand-worked cases: each metric on tiny images, the dark-frame guard, and every status
 * rule of the peak fit. Every expected value is worked out by hand in the comment next to it,
 * from the formulas in lib/focus/focus.c, not copied from the code's output.
 *
 * Part 2, measurement 1 (plan, "Measurements", row 1): 20 SYNTHETIC sweeps with a known best
 * plane. They are not microscope images. One synthetic sharp pattern (dark round "cells" with a
 * darker rim on a bright, finely speckled background) is made here, and each plane of a sweep
 * is that pattern blurred by an amount that grows with the plane's distance from the best
 * plane. Each of the four metrics in lib/focus (Brenner, Tenengrad, the Laplacian and
 * normalised variance) scores every frame, and the peak fit gives a peak z. JPEG size, the fifth
 * metric in measurement 6, is computed on the host and is not tested here. The check is that
 * every metric's peak is within 1 frame of the best on every sweep. Sweeps 1, 3, 5, ...
 * (half of them) show each plane in 1 or 2 frames, as a sweep across a blood tile does, so the
 * fit is tested on frames that score exactly the same; none of them may be called EDGE.
 * This is done twice: the "tuning" group (the 20 sweeps fit_fraction was chosen on) and the
 * "held_out" group (20 sweeps from other seeds, never used to choose a parameter), with the
 * same checks on both. See m1_groups below.
 *
 * Usage:
 *   test_focus                                  run every check (what `make test` does)
 *   test_focus --csv <path> --commit <sha>      also write measurement 1's rows to <path>
 *                                               (what `make m1` does, for results/m1-metrics.csv)
 * <sha> is 40 lower-case hex characters, with "-dirty" after it if the worktree had changes.
 */
#include "test.h"
#include "../lib/focus/focus.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int near(double got, double want)
{
    return fabs(got - want) <= 1e-9 * (fabs(want) > 1.0 ? fabs(want) : 1.0);
}

/* =========================================================== part 1: hand-worked metrics */

/*
 * Image A, 4 wide and 3 high:
 *          c=0  c=1  c=2  c=3
 *   r=0:   10   20   30   40
 *   r=1:   10   50   30   40
 *   r=2:   10   20   30   40
 */
static const uint8_t img_a[12] = {
    10, 20, 30, 40,
    10, 50, 30, 40,
    10, 20, 30, 40,
};

static void test_metrics_image_a(void)
{
    double v;

    /* Brenner: (I(r,c+2) - I(r,c))^2 for c = 0, 1 in each row.
     *   r=0: (30-10)^2 + (40-20)^2 = 400 + 400 = 800
     *   r=1: (30-10)^2 + (40-50)^2 = 400 + 100 = 500
     *   r=2: same as r=0           = 800
     *   B = 800 + 500 + 800 = 2100 */
    CHECK(focus_brenner(img_a, 4, 3, &v) == FOCUS_OK && near(v, 2100.0));

    /* Tenengrad: pixels with all 8 neighbours are (1,1) and (1,2).
     *   (1,1): Gx = (30 + 2*30 + 30) - (10 + 2*10 + 10) = 120 - 40 = 80
     *          Gy = (10 + 2*20 + 30) - (10 + 2*20 + 30) = 0
     *          Gx^2 + Gy^2 = 6400
     *   (1,2): Gx = (40 + 2*40 + 40) - (20 + 2*50 + 20) = 160 - 140 = 20
     *          Gy = (20 + 2*30 + 40) - (20 + 2*30 + 40) = 0
     *          Gx^2 + Gy^2 = 400
     *   T = 6400 + 400 = 6800 */
    CHECK(focus_tenengrad(img_a, 4, 3, &v) == FOCUS_OK && near(v, 6800.0));

    /* OpenFlexure's Laplacian, at the pixels with all 4 neighbours, (1,1) and (1,2):
     *   L(1,1) = up + down + left + right - 4*centre = 20 + 20 + 10 + 30 - 4*50 =  80 - 200 = -120
     *   L(1,2) =                                       30 + 30 + 50 + 40 - 4*30 = 150 - 120 =   30
     *   squared: 14400 and 900; averaged over the 2 pixels: (14400 + 900)/2 = 7650.
     * No mean is subtracted. (The variance would be 5625: the mean is -45, and
     * ((-75)^2 + 75^2)/2 = 5625. So this image tells the two forms apart.) */
    CHECK(focus_laplacian(img_a, 4, 3, &v) == FOCUS_OK && near(v, 7650.0));

    /* Image B, 3 x 3, one bright pixel in the middle on black:
     *   0   0   0
     *   0  10   0
     *   0   0   0
     * Only (1,1) has all 4 neighbours: L = 0 + 0 + 0 + 0 - 4*10 = -40, squared 1600, averaged
     * over 1 pixel: 1600. The edge pixels are not scored (the ASSUMPTION in focus.c). */
    const uint8_t img_b[9] = {0, 0, 0, 0, 10, 0, 0, 0, 0};
    CHECK(focus_laplacian(img_b, 3, 3, &v) == FOCUS_OK && near(v, 1600.0));

    /* Image C, 3 x 4 (3 wide, 4 high), a ramp down the rows:
     *   r=0:  0  0  0
     *   r=1: 10 10 10
     *   r=2: 30 30 30
     *   r=3: 60 60 60
     * Inner pixels (1,1) and (2,1):
     *   L(1,1) = 0 + 30 + 10 + 10 - 4*10 = 50 - 40 = 10
     *   L(2,1) = 10 + 60 + 30 + 30 - 4*30 = 130 - 120 = 10
     *   squared 100 and 100, averaged: 100. Both L are 10, so the variance would be 0: a
     *   form that subtracted the mean would score this 0. */
    const uint8_t img_c[12] = {0, 0, 0, 10, 10, 10, 30, 30, 30, 60, 60, 60};
    CHECK(focus_laplacian(img_c, 3, 4, &v) == FOCUS_OK && near(v, 100.0));

    /* Normalised variance, N = 12:
     *   sum I  = 100 + 130 + 100 = 330, so mu = 330/12 = 27.5
     *   sum I^2: rows 0 and 2: 100 + 400 + 900 + 1600 = 3000 each;
     *            row 1: 100 + 2500 + 900 + 1600 = 5100;  total 11100
     *   sum (I - mu)^2 = 11100 - 330^2/12 = 11100 - 9075 = 2025
     *   NV = 2025 / (12 * 27.5) = 2025 / 330 */
    CHECK(focus_normvar(img_a, 4, 3, &v) == FOCUS_OK && near(v, 2025.0 / 330.0));

    /* focus_score picks the same functions. */
    CHECK(focus_score(FOCUS_BRENNER, img_a, 4, 3, &v) == FOCUS_OK && near(v, 2100.0));
    CHECK(focus_score(FOCUS_TENENGRAD, img_a, 4, 3, &v) == FOCUS_OK && near(v, 6800.0));
    CHECK(focus_score(FOCUS_LAPLACIAN, img_a, 4, 3, &v) == FOCUS_OK && near(v, 7650.0));
    CHECK(focus_score(FOCUS_NORMVAR, img_a, 4, 3, &v) == FOCUS_OK && near(v, 2025.0 / 330.0));
}

static void test_metrics_flat_and_stripes(void)
{
    double v;
    uint8_t flat[12], black[12];
    memset(flat, 100, sizeof flat);
    memset(black, 0, sizeof black);

    /* A flat 4 x 3 image at 100: every difference, gradient and Laplacian is 0, and the
     * variance is 0, so Brenner, Tenengrad, the Laplacian and normalised variance are all 0. */
    CHECK(focus_brenner(flat, 4, 3, &v) == FOCUS_OK && v == 0.0);
    CHECK(focus_tenengrad(flat, 4, 3, &v) == FOCUS_OK && v == 0.0);
    CHECK(focus_laplacian(flat, 4, 3, &v) == FOCUS_OK && v == 0.0);
    CHECK(focus_normvar(flat, 4, 3, &v) == FOCUS_OK && v == 0.0);

    /* All black: no mean to divide by, so normalised variance is defined as 0. */
    CHECK(focus_normvar(black, 4, 3, &v) == FOCUS_OK && v == 0.0);

    /* One row 255, 0, 255 (3 wide, 1 high).
     *   Brenner: c = 0 only: (255 - 255)^2 = 0. (Brenner cannot see a 2-pixel period.) */
    const uint8_t stripe[3] = {255, 0, 255};
    CHECK(focus_brenner(stripe, 3, 1, &v) == FOCUS_OK && v == 0.0);

    /* Normalised variance of one row 0, 255, 0 (N = 3):
     *   sum I = 255, mu = 85; sum (I - mu)^2 = 85^2 + 170^2 + 85^2 = 7225 + 28900 + 7225 = 43350
     *   NV = 43350 / (3 * 85) = 43350 / 255 = 170 */
    const uint8_t spike[3] = {0, 255, 0};
    CHECK(focus_normvar(spike, 3, 1, &v) == FOCUS_OK && near(v, 170.0));
}

static void test_metrics_errors(void)
{
    double v = 123.0;
    uint8_t tiny[9] = {0};
    /* Too small for the metric: Brenner needs 3 columns; Tenengrad and the Laplacian need
     * 3 x 3; normalised variance needs 1 pixel. *out is left alone. */
    CHECK(focus_brenner(tiny, 2, 4, &v) == FOCUS_EINVAL && v == 123.0);
    CHECK(focus_tenengrad(tiny, 3, 2, &v) == FOCUS_EINVAL);
    CHECK(focus_laplacian(tiny, 2, 3, &v) == FOCUS_EINVAL);
    CHECK(focus_laplacian(tiny, 3, 2, &v) == FOCUS_EINVAL && v == 123.0);
    CHECK(focus_normvar(tiny, 0, 1, &v) == FOCUS_EINVAL);
    CHECK(focus_brenner(NULL, 3, 3, &v) == FOCUS_EINVAL);
    CHECK(focus_brenner(tiny, 3, 3, NULL) == FOCUS_EINVAL);
    CHECK(focus_score(FOCUS_N_METRICS, tiny, 3, 3, &v) == FOCUS_EINVAL);
    CHECK(focus_score((enum focus_metric)-1, tiny, 3, 3, &v) == FOCUS_EINVAL);
    /* The smallest size Tenengrad and the Laplacian accept, 3 x 3, all black: both score 0. */
    CHECK(focus_tenengrad(tiny, 3, 3, &v) == FOCUS_OK && v == 0.0);
    CHECK(focus_laplacian(tiny, 3, 3, &v) == FOCUS_OK && v == 0.0);

    /* The four metrics, in order, and their CSV names. */
    CHECK(FOCUS_N_METRICS == 4);
    CHECK(strcmp(focus_metric_name(FOCUS_BRENNER), "brenner") == 0);
    CHECK(strcmp(focus_metric_name(FOCUS_TENENGRAD), "tenengrad") == 0);
    CHECK(strcmp(focus_metric_name(FOCUS_LAPLACIAN), "laplacian") == 0);
    CHECK(strcmp(focus_metric_name(FOCUS_NORMVAR), "normvar") == 0);
    CHECK(focus_metric_name(FOCUS_N_METRICS) == NULL);
    CHECK(strcmp(focus_status_name(FOCUS_STATUS_LOW_SIGNAL), "low_signal") == 0);
    CHECK(strcmp(focus_reason_name(FOCUS_REASON_PEAK_OUTSIDE), "peak_outside") == 0);
}

/*
 * The size limit, FOCUS_MAX_PIXELS = 2^21 = 2048 x 1024 pixels (focus.h).
 * At the limit: a 2048 x 1024 checkerboard, I(r, c) = 255 where r + c is odd, else 0.
 *   Brenner: I(r, c+2) has the same colour as I(r, c), so every difference is 0: B = 0.
 *   Tenengrad: in Gx, I(r-1,c+1) and I(r-1,c-1) have the same colour, and so do I(r,c+1) and
 *     I(r,c-1), and I(r+1,c+1) and I(r+1,c-1); each pair cancels, so Gx = 0. Gy the same: T = 0.
 *   Laplacian: all 4 neighbours have the other colour, so L = 4*255 - 0 = 1020 at a 0 pixel and
 *     0 - 4*255 = -1020 at a 255 pixel. Every L squared is 1020^2, so the average over the
 *     M = 2046 * 1022 = 2,091,012 inner pixels is 1020^2 = 1,040,400. Here sum L^2 =
 *     2,091,012 * 1,040,400, about 2.2e12: close to the bound in its comment.
 *   Normalised variance: N = 2^21, half the pixels 255: S1 = 255 * 2^20, S2 = 255^2 * 2^20,
 *     N * S2 - S1^2 = 255^2 * 2^41 - 255^2 * 2^40 = 255^2 * 2^40; divided by
 *     N * S1 = 255 * 2^41 gives 255/2 = 127.5. Here N * S2 = 255^2 * 2^41, about 1.4e17: half the
 *     bound that is the tightest one in focus.h (all pixels 255 would reach it).
 *   Guard: mean 127.5; the brightest 1 % (k = ceil(0.01 * 2^21) = 20,972 pixels) are all 255,
 *     so the bright level is 255; accepted.
 * One row more (2048 x 1025) is over the limit: every metric and the guard return FOCUS_EINVAL
 * before reading a pixel, so the same buffer can be passed.
 */
static void test_size_limit(void)
{
    const int w = 2048, h = 1024;
    CHECK((uint64_t)w * (uint64_t)h == FOCUS_MAX_PIXELS);
    uint8_t *img = malloc((size_t)w * (size_t)h);
    CHECK(img != NULL);
    if (img == NULL)
        return;
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++)
            img[(size_t)r * w + c] = (uint8_t)(((r + c) % 2) ? 255 : 0);

    double v;
    struct focus_params p;
    struct focus_guard_info g;
    focus_params_default(&p);
    CHECK(focus_brenner(img, w, h, &v) == FOCUS_OK && v == 0.0);
    CHECK(focus_tenengrad(img, w, h, &v) == FOCUS_OK && v == 0.0);
    CHECK(focus_laplacian(img, w, h, &v) == FOCUS_OK && near(v, 1040400.0));
    CHECK(focus_normvar(img, w, h, &v) == FOCUS_OK && near(v, 127.5));
    CHECK(focus_guard(&p, img, w, h, &g) == FOCUS_OK);
    CHECK(near(g.mean, 127.5) && g.bright_level == 255 && g.accepted == 1);

    /* Over the limit by one row, by one column, and with w and h so large that w * h would not
     * fit in an int. *out is left alone. */
    const int sizes[3][2] = {{2048, 1025}, {2049, 1024}, {2147483647, 2147483647}};
    for (int i = 0; i < 3; i++) {
        int sw = sizes[i][0], sh = sizes[i][1];
        v = 123.0;
        CHECK(focus_brenner(img, sw, sh, &v) == FOCUS_EINVAL);
        CHECK(focus_tenengrad(img, sw, sh, &v) == FOCUS_EINVAL);
        CHECK(focus_laplacian(img, sw, sh, &v) == FOCUS_EINVAL);
        CHECK(focus_normvar(img, sw, sh, &v) == FOCUS_EINVAL);
        CHECK(v == 123.0);
        for (int m = 0; m < FOCUS_N_METRICS; m++)
            CHECK(focus_score((enum focus_metric)m, img, sw, sh, &v) == FOCUS_EINVAL);
        CHECK(focus_guard(&p, img, sw, sh, &g) == FOCUS_EINVAL);
    }
    /* A long thin image at the limit is accepted too: the same buffer read as one row of 2^21. */
    CHECK(focus_brenner(img, 1 << 21, 1, &v) == FOCUS_OK);
    free(img);
}

static void test_params(void)
{
    struct focus_params p;
    focus_params_default(&p);
    CHECK(p.metric == FOCUS_BRENNER);
    CHECK(p.dark_mean_min == 20.0 && p.bright_level_min == 50 && p.bright_fraction == 0.01);
    CHECK(p.max_rejected_fraction == 0.25 && p.fit_fraction == 0.75 && p.min_rel_range == 0.05);
    CHECK(focus_params_check(&p) == FOCUS_OK);

    struct focus_params q = p;
    q.metric = FOCUS_N_METRICS;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.dark_mean_min = -1.0;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.dark_mean_min = NAN;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.bright_level_min = 256;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.bright_fraction = 0.0;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.max_rejected_fraction = 1.5;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.fit_fraction = 1.0;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    q = p; q.min_rel_range = 1.0;
    CHECK(focus_params_check(&q) == FOCUS_EINVAL);
    CHECK(focus_params_check(NULL) == FOCUS_EINVAL);
}

/* =========================================================== part 1: the dark-frame guard */

static void test_guard(void)
{
    struct focus_params p;
    struct focus_guard_info g;
    uint8_t img[100];   /* 10 x 10, N = 100; with bright_fraction 0.01, k = ceil(1) = 1 pixel */
    focus_params_default(&p);

    /* Near-black frame with one stuck bright pixel: 99 pixels at 5, one at 255.
     *   mean = (99*5 + 255)/100 = (495 + 255)/100 = 7.5  -> below 20, rejected.
     *   bright level, k = 1: the single 255 pixel is counted first, so 255. */
    memset(img, 5, sizeof img);
    img[37] = 255;
    CHECK(focus_guard(&p, img, 10, 10, &g) == FOCUS_OK);
    CHECK(near(g.mean, 7.5) && g.bright_level == 255 && g.accepted == 0);

    /* Same frame with bright_fraction 0.05, k = 5: 1 pixel at 255, then none from 254 to 6,
     * then 99 at 5, so the count first reaches 5 at level 5. */
    p.bright_fraction = 0.05;
    CHECK(focus_guard(&p, img, 10, 10, &g) == FOCUS_OK && g.bright_level == 5 && g.accepted == 0);
    p.bright_fraction = 0.01;

    /* Dim but not black: 90 pixels at 30, 10 at 40.
     *   mean = (2700 + 400)/100 = 31  -> passes the mean test (>= 20)
     *   bright level = 40             -> below 50, rejected by the brightest-pixels test. */
    memset(img, 30, sizeof img);
    memset(img, 40, 10);
    CHECK(focus_guard(&p, img, 10, 10, &g) == FOCUS_OK);
    CHECK(near(g.mean, 31.0) && g.bright_level == 40 && g.accepted == 0);

    /* Exactly at both thresholds: 60 pixels at 0, 40 at 50.
     *   mean = 2000/100 = 20 (>= 20), bright level = 50 (>= 50): accepted. */
    memset(img, 0, sizeof img);
    memset(img, 50, 40);
    CHECK(focus_guard(&p, img, 10, 10, &g) == FOCUS_OK);
    CHECK(near(g.mean, 20.0) && g.bright_level == 50 && g.accepted == 1);

    /* One of the 50s made 49: mean = 1999/100 = 19.99 < 20: rejected. The bright level is
     * still 50 (39 pixels at 50 are counted first). */
    img[0] = 49;
    CHECK(focus_guard(&p, img, 10, 10, &g) == FOCUS_OK);
    CHECK(near(g.mean, 19.99) && g.bright_level == 50 && g.accepted == 0);

    /* A normal lit frame: 50 pixels at 0, 50 at 200: mean 100, bright level 200, accepted. */
    memset(img, 0, sizeof img);
    memset(img, 200, 50);
    CHECK(focus_guard(&p, img, 10, 10, &g) == FOCUS_OK);
    CHECK(near(g.mean, 100.0) && g.bright_level == 200 && g.accepted == 1);

    CHECK(focus_guard(&p, NULL, 10, 10, &g) == FOCUS_EINVAL);
    CHECK(focus_guard(&p, img, 0, 10, &g) == FOCUS_EINVAL);
    CHECK(focus_guard(NULL, img, 10, 10, &g) == FOCUS_EINVAL);
}

/* =============================================================== part 1: the peak fit */

static const uint8_t all_ok[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

static void test_fit_exact_parabola(void)
{
    struct focus_params p;
    struct focus_result r;
    uint8_t in_fit[5];
    focus_params_default(&p);
    p.fit_fraction = 0.5;   /* not the default (0.75): keeps the hand arithmetic simple */

    /* score = 1000 - 100 (z - 0.3)^2 at z = -2..2:
     *   z=-2: 1000 - 100*5.29 = 471     z=-1: 1000 - 100*1.69 = 831
     *   z= 0: 1000 - 100*0.09 = 991     z= 1: 1000 - 100*0.49 = 951
     *   z= 2: 1000 - 100*2.89 = 711
     * lowest 471, highest 991 (z=0, not at an end); range 520 > 0.05*991 = 49.55, not flat.
     * threshold = 471 + 0.5*520 = 731, so the fit set is z = -1, 0, 1 (711 < 731 is left out).
     * Three points lying on the parabola: the fit is that parabola, top at z = 0.3, a = -100.
     * In u = z - z_ref with z_ref = 0 (mean of -1, 0, 1): b = 2*100*0.3 = 60, c = 991. */
    const double z[5] = {-2, -1, 0, 1, 2};
    const double s[5] = {471, 831, 991, 951, 711};
    CHECK(focus_fit(&p, z, s, all_ok, 5, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && r.reason == FOCUS_REASON_NONE);
    CHECK(fabs(r.peak_z - 0.3) < 1e-9);
    CHECK(fabs(r.a + 100.0) < 1e-6 && fabs(r.b - 60.0) < 1e-6 && fabs(r.c - 991.0) < 1e-6);
    CHECK(near(r.threshold, 731.0) && r.n_fit == 3 && r.best == 2 && r.n_rejected == 0);
    CHECK(in_fit[0] == 0 && in_fit[1] == 1 && in_fit[2] == 1 && in_fit[3] == 1 && in_fit[4] == 0);

    /* The same frames passed in reverse order (a downward sweep) give the same answer. */
    const double zr[5] = {2, 1, 0, -1, -2};
    const double sr[5] = {711, 951, 991, 831, 471};
    CHECK(focus_fit(&p, zr, sr, all_ok, 5, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && fabs(r.peak_z - 0.3) < 1e-9 && r.best == 2);
    CHECK(in_fit[0] == 0 && in_fit[1] == 1 && in_fit[2] == 1 && in_fit[3] == 1 && in_fit[4] == 0);

    /* A score exactly at the threshold is in the fit:
     *   z:     0  1  2  3   4  5
     *   score: 0  5  8  10  5  0
     * lowest 0, highest 10 at z = 3; threshold = 0 + 0.5*10 = 5, so z = 1 (5) and z = 4 (5)
     * are in, with z = 2 and 3: fit set z = 1..4, 4 frames. Both sides already hold a frame
     * below 10 (z = 2 and z = 4), so nothing is added. */
    uint8_t in6[6];
    const double z6[6] = {0, 1, 2, 3, 4, 5};
    const double s6[6] = {0, 5, 8, 10, 5, 0};
    CHECK(focus_fit(&p, z6, s6, all_ok, 6, in6, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && near(r.threshold, 5.0) && r.n_fit == 4);
    CHECK(in6[0] == 0 && in6[1] == 1 && in6[2] == 1 && in6[3] == 1 && in6[4] == 1 && in6[5] == 0);
}

static void test_fit_tied_copies(void)
{
    struct focus_params p;
    struct focus_result r;
    uint8_t in_fit[10];
    focus_params_default(&p);
    p.fit_fraction = 0.5;   /* not the default (0.75): keeps the hand arithmetic simple */

    /* A blood-tile-like sweep: each plane shows in 2 frames, so scores come in tied pairs.
     *   z:     0  1  2  3  4   5   6  7  8  9
     *   score: 1  1  6  6  10  10  6  6  1  1
     * lowest 1, highest 10; threshold = 1 + 0.5*9 = 5.5, so the fit set is z = 2..7 (6 frames,
     * not just the 2 tied top copies). The set is symmetric about z = 4.5, so the parabola's
     * top is at 4.5, halfway between the two best copies. Best = z 4 (ties go to the lower z).
     * Not EDGE: the end frames score 1, not 10. */
    const double z[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    const double s[10] = {1, 1, 6, 6, 10, 10, 6, 6, 1, 1};
    CHECK(focus_fit(&p, z, s, all_ok, 10, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && fabs(r.peak_z - 4.5) < 1e-9);
    CHECK(r.n_fit == 6 && r.best == 4);
    CHECK(in_fit[1] == 0 && in_fit[2] == 1 && in_fit[7] == 1 && in_fit[8] == 0);

    /* A sharp peak where only the 2 tied copies pass the threshold:
     *   z:     0  1  2  3   4   5  6
     *   score: 1  1  5  10  10  1  1
     * threshold 5.5: only z = 3, 4 pass. Best = z 3 (lower z of the tie).
     *   Below the best: no fit frame scores below 10, so going down from z = 3, z = 2 (5) is
     *   added, and it scores below 10, so that side stops.
     *   Above the best: z = 4 is in the fit but scores 10, not below; going up, z = 4 is
     *   already in, then z = 5 (1) is added and scores below 10, so that side stops.
     * Fit set z = 2, 3, 4, 5. z_ref = 3.5, u = -1.5, -0.5, 0.5, 1.5, y = 5, 10, 10, 1:
     *   n = 4, sum u = 0, sum u^2 = 2.25+0.25+0.25+2.25 = 5, sum u^3 = 0,
     *   sum u^4 = 5.0625+0.0625+0.0625+5.0625 = 10.25
     *   sum y = 26, sum y u = -7.5 - 5 + 5 + 1.5 = -6,
     *   sum y u^2 = 11.25 + 2.5 + 2.5 + 2.25 = 18.5
     *   b = -6/5 = -1.2
     *   [10.25 5; 5 4] [a; c] = [18.5; 26]: det = 41 - 25 = 16
     *   a = (18.5*4 - 5*26)/16 = (74 - 130)/16 = -3.5
     *   c = (10.25*26 - 5*18.5)/16 = (266.5 - 92.5)/16 = 10.875
     *   top at u = -b/(2a) = 1.2/(-7) = -6/35, so peak z = 3.5 - 6/35 (about 3.329). */
    const double z2[7] = {0, 1, 2, 3, 4, 5, 6};
    const double s2[7] = {1, 1, 5, 10, 10, 1, 1};
    CHECK(focus_fit(&p, z2, s2, all_ok, 7, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && fabs(r.peak_z - (3.5 - 6.0 / 35.0)) < 1e-9);
    CHECK(r.n_fit == 4 && r.best == 3 && fabs(r.z_ref - 3.5) < 1e-12);
    CHECK(fabs(r.a + 3.5) < 1e-9 && fabs(r.b + 1.2) < 1e-9 && fabs(r.c - 10.875) < 1e-9);
    CHECK(in_fit[1] == 0 && in_fit[2] == 1 && in_fit[3] == 1 && in_fit[4] == 1);
    CHECK(in_fit[5] == 1 && in_fit[6] == 0);

    /* Copies on one side only, the case rule 5's side check is for:
     *   z:     0  1  2   3   4  5  6
     *   score: 1  3  10  10  7  7  1
     * threshold 5.5: z = 2, 3, 4, 5 (scores 10, 10, 7, 7). Through those four alone, with
     * u = -1.5, -0.5, 0.5, 1.5: sum u^2 = 5, sum u^4 = 10.25, sum y = 34,
     * sum y u^2 = 10*2.5 + 7*2.5 = 42.5, so a = (42.5*4 - 5*34)/16 = (170 - 170)/16 = 0: the
     * curve would look flat and the sweep would be EDGE.
     * Below the best (z = 2) no fit frame scores below 10, so z = 1 (3) is added. Above it,
     * z = 4 (7) is already in. Fit set z = 1..5, z_ref = 3, u = -2..2, y = 3, 10, 10, 7, 7:
     *   n = 5, sum u = 0, sum u^2 = 10, sum u^3 = 0, sum u^4 = 34
     *   sum y = 37, sum y u = -6 - 10 + 0 + 7 + 14 = 5, sum y u^2 = 12 + 10 + 0 + 7 + 28 = 57
     *   b = 5/10 = 0.5
     *   [34 10; 10 5] [a; c] = [57; 37]: det = 170 - 100 = 70
     *   a = (57*5 - 10*37)/70 = (285 - 370)/70 = -17/14
     *   top at u = -b/(2a) = -0.5/(-17/7) = 7/34, so peak z = 3 + 7/34 (about 3.206). */
    const double s3[7] = {1, 3, 10, 10, 7, 7, 1};
    CHECK(focus_fit(&p, z2, s3, all_ok, 7, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && fabs(r.peak_z - (3.0 + 7.0 / 34.0)) < 1e-9);
    CHECK(r.n_fit == 5 && fabs(r.a + 17.0 / 14.0) < 1e-9 && fabs(r.b - 0.5) < 1e-9);
    CHECK(in_fit[0] == 0 && in_fit[1] == 1 && in_fit[5] == 1 && in_fit[6] == 0);
}

static void test_fit_edge(void)
{
    struct focus_params p;
    struct focus_result r;
    uint8_t in_fit[8];
    focus_params_default(&p);
    p.fit_fraction = 0.5;   /* not the default (0.75): keeps the hand arithmetic simple */

    /* Best at the last frame: scores rise all the way, highest 5 at z = 4. EDGE, no fit. */
    const double z[5] = {0, 1, 2, 3, 4};
    const double up[5] = {1, 2, 3, 4, 5};
    CHECK(focus_fit(&p, z, up, all_ok, 5, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_EDGE && r.reason == FOCUS_REASON_BEST_AT_END);
    CHECK(r.best == 4 && r.n_fit == 0 && in_fit[4] == 0);

    /* Best at the first frame. */
    const double down[5] = {5, 4, 3, 2, 1};
    CHECK(focus_fit(&p, z, down, all_ok, 5, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_EDGE && r.reason == FOCUS_REASON_BEST_AT_END && r.best == 0);

    /* The last frame ties with the best (two copies of the best plane at the end): EDGE. */
    const double tie_end[5] = {1, 2, 3, 5, 5};
    CHECK(focus_fit(&p, z, tie_end, all_ok, 5, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_EDGE && r.reason == FOCUS_REASON_BEST_AT_END && r.best == 3);

    /* Too flat: scores 100, 101, 102, 101, 100. range 2 <= 0.05 * 102 = 5.1: EDGE (flat),
     * even though the best is in the middle. */
    const double flat[5] = {100, 101, 102, 101, 100};
    CHECK(focus_fit(&p, z, flat, all_ok, 5, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_EDGE && r.reason == FOCUS_REASON_FLAT);
    /* With min_rel_range 0.01 (limit 1.02 < 2) the same sweep is OK, top at z = 2 (symmetric). */
    p.min_rel_range = 0.01;
    CHECK(focus_fit(&p, z, flat, all_ok, 5, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && fabs(r.peak_z - 2.0) < 1e-9);
    p.min_rel_range = 0.05;

    /* Exactly the same score everywhere: range 0 <= 0, flat. Also all zero. */
    const double same[5] = {7, 7, 7, 7, 7};
    const double zero[5] = {0, 0, 0, 0, 0};
    CHECK(focus_fit(&p, z, same, all_ok, 5, NULL, &r) == FOCUS_OK && r.reason == FOCUS_REASON_FLAT);
    CHECK(focus_fit(&p, z, zero, all_ok, 5, NULL, &r) == FOCUS_OK && r.reason == FOCUS_REASON_FLAT);

    /* Parabola opening upwards, though the best is inside:
     *   z:     -3   -2   -1  0  1  2  3
     *   score: 9.9  10   5   5  5  9  9.9
     * lowest 5, highest 10 (z = -2); ends score 9.9, not 10. threshold 7.5: fit set
     * z = -3, -2, 2, 3. z_ref = 0; with u = z (the library scales u by 3 but the sign of a is
     * the same), the sums are
     *   n = 4, sum u = 0, sum u^2 = 9+4+4+9 = 26, sum u^3 = 0, sum u^4 = 81+16+16+81 = 194
     *   sum y = 9.9+10+9+9.9 = 38.8,  sum y u^2 = 89.1+40+36+89.1 = 254.2
     * With sum u = sum u^3 = 0, a and c solve [194 26; 26 4] [a; c] = [254.2; 38.8]:
     *   det = 194*4 - 26*26 = 776 - 676 = 100
     *   a = (254.2*4 - 26*38.8)/100 = (1016.8 - 1008.8)/100 = 0.08 > 0: opens upwards. EDGE. */
    const double z7[7] = {-3, -2, -1, 0, 1, 2, 3};
    const double cup[7] = {9.9, 10, 5, 5, 5, 9, 9.9};
    CHECK(focus_fit(&p, z7, cup, all_ok, 7, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_EDGE && r.reason == FOCUS_REASON_NOT_DOWN);
    CHECK(fabs(r.a - 0.08) < 1e-9 && r.n_fit == 4);
    CHECK(in_fit[0] == 1 && in_fit[1] == 1 && in_fit[2] == 0 && in_fit[5] == 1 && in_fit[6] == 1);

    /* Top outside the sweep:
     *   z:     0    1   2    3  4    5
     *   score: 9.9  10  9.5  9  8.5  0
     * lowest 0, highest 10 at z = 1 (not an end); threshold 5: fit set z = 0..4. z_ref = 2,
     * u = -2..2:  n = 5, sum u = 0, sum u^2 = 10, sum u^3 = 0, sum u^4 = 34
     *   sum y = 46.9; sum y u = -19.8 - 10 + 0 + 9 + 17 = -3.8;
     *   sum y u^2 = 39.6 + 10 + 0 + 9 + 34 = 92.6
     *   b = -3.8/10 = -0.38
     *   [34 10; 10 5] [a; c] = [92.6; 46.9]: det = 170 - 100 = 70,
     *   a = (92.6*5 - 10*46.9)/70 = (463 - 469)/70 = -6/70
     *   top at u = -b/(2a) = 0.38 / (-12/70) = -2.2167, z = 2 - 2.2167 = -0.2167 < 0: EDGE. */
    const double z6[6] = {0, 1, 2, 3, 4, 5};
    const double lean[6] = {9.9, 10, 9.5, 9, 8.5, 0};
    CHECK(focus_fit(&p, z6, lean, all_ok, 6, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_EDGE && r.reason == FOCUS_REASON_PEAK_OUTSIDE);
    CHECK(fabs(r.peak_z - (2.0 - 0.38 / (12.0 / 70.0))) < 1e-9 && r.n_fit == 5);
}

static void test_fit_low_signal(void)
{
    struct focus_params p;
    struct focus_result r;
    uint8_t in_fit[8];
    focus_params_default(&p);
    p.fit_fraction = 0.5;   /* not the default (0.75): keeps the hand arithmetic simple */
    const double z[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    const double s[8] = {1, 3, 6, 9, 10, 8, 4, 2};

    /* 8 frames, 3 rejected: 3 > 0.25 * 8 = 2, so LOW_SIGNAL (too dark). */
    const uint8_t three_dark[8] = {0, 1, 1, 0, 1, 1, 0, 1};
    CHECK(focus_fit(&p, z, s, three_dark, 8, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_LOW_SIGNAL && r.reason == FOCUS_REASON_TOO_DARK);
    CHECK(r.n_rejected == 3 && r.n_frames == 8);

    /* 2 rejected: 2 is not more than 2, so the sweep goes on without them.
     * Accepted z = 0, 1, 2, 4, 5, 7 with scores 1, 3, 6, 10, 8, 2 (frames 3 and 6 rejected; the
     * rejected frame 3's own score 9 plays no part). lowest 1, highest 10 at z = 4;
     * threshold 5.5: fit set z = 2, 4, 5 with scores 6, 10, 8. z_ref = 11/3; through 3 points:
     *   from z=4 to z=5: slope -2; from z=2 to z=4: slope +2; a = (-2 - 2)/(5 - 2) = -4/3.
     *   y = 10 + m1 (z-4) + a (z-4)(z-5) with m1 = -2: top where dy/dz = 0:
     *   -2 + a (2z - 9) = 0  =>  2z - 9 = -2/(4/3) = -1.5  =>  z = 3.75. */
    const uint8_t two_dark[8] = {1, 1, 1, 0, 1, 1, 0, 1};
    CHECK(focus_fit(&p, z, s, two_dark, 8, in_fit, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && r.n_rejected == 2 && r.n_fit == 3);
    CHECK(fabs(r.peak_z - 3.75) < 1e-9 && fabs(r.a + 4.0 / 3.0) < 1e-9);
    CHECK(in_fit[3] == 0 && in_fit[2] == 1 && in_fit[4] == 1 && in_fit[5] == 1 && in_fit[7] == 0);

    /* A rejected frame with a huge score does not become the best. */
    const double s_big[8] = {1, 3, 6, 9e9, 10, 8, 4, 2};
    CHECK(focus_fit(&p, z, s_big, two_dark, 8, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_OK && fabs(r.peak_z - 3.75) < 1e-9 && r.best == 4);

    /* Fewer than 3 frames: LOW_SIGNAL (too few), whether they were sent or accepted. */
    CHECK(focus_fit(&p, z, s, all_ok, 2, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_LOW_SIGNAL && r.reason == FOCUS_REASON_TOO_FEW);
    CHECK(focus_fit(&p, NULL, NULL, NULL, 0, NULL, &r) == FOCUS_OK);
    CHECK(r.status == FOCUS_STATUS_LOW_SIGNAL && r.reason == FOCUS_REASON_TOO_FEW && r.best == -1);

    /* Bad arguments. */
    CHECK(focus_fit(&p, z, s, all_ok, -1, NULL, &r) == FOCUS_EINVAL);
    CHECK(focus_fit(&p, z, s, all_ok, FOCUS_MAX_FRAMES + 1, NULL, &r) == FOCUS_EINVAL);
    CHECK(focus_fit(&p, NULL, s, all_ok, 3, NULL, &r) == FOCUS_EINVAL);
    CHECK(focus_fit(&p, z, s, all_ok, 3, NULL, NULL) == FOCUS_EINVAL);
    const double s_nan[3] = {1, NAN, 1};
    CHECK(focus_fit(&p, z, s_nan, all_ok, 3, NULL, &r) == FOCUS_EINVAL);
}

/* ============================================= part 2: measurement 1, synthetic sweeps */

#define W FOCUS_FRAME_W
#define H FOCUS_FRAME_H
#define N_SWEEPS 20      /* per group */
#define N_GROUPS 2
#define MAX_PLANES 17
#define MAX_SWEEP_FRAMES 40
#define MAX_RADIUS 40
#define IN_FOCUS_R 1   /* blur radius of the in-focus image (see measurement_1) */
#define PLANE_UM 0.5   /* plane spacing, as in the blood-tile stacks (plan, "Peak error ...") */

/* A small fixed random-number generator (a linear congruential generator), so every run makes
 * exactly the same synthetic images on every machine. */
static uint32_t rng;
static uint32_t rnd(void)
{
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;                    /* 24 bits */
}
static double rnd01(void)
{
    return (double)rnd() / 16777216.0;  /* 0 <= x < 1 */
}

/* The synthetic sharp pattern: a bright, finely speckled background (190 +- 12) with 350 dark
 * round "cells" (radius 5 to 16 pixels, grey 80 to 150) each with a darker 2-pixel rim. */
static void make_sharp(float *img, uint32_t seed)
{
    rng = seed;
    for (int i = 0; i < W * H; i++)
        img[i] = (float)(190.0 + (rnd01() - 0.5) * 24.0);
    for (int k = 0; k < 350; k++) {
        double cx = rnd01() * W, cy = rnd01() * H, rad = 5.0 + rnd01() * 11.0;
        double grey = 80.0 + rnd01() * 70.0;
        for (int y = (int)(cy - rad) - 1; y <= (int)(cy + rad) + 1; y++) {
            for (int x = (int)(cx - rad) - 1; x <= (int)(cx + rad) + 1; x++) {
                if (x < 0 || x >= W || y < 0 || y >= H)
                    continue;
                double d = hypot(x - cx, y - cy);
                if (d <= rad)
                    img[y * W + x] = (float)(d > rad - 2.0 ? grey - 30.0 : grey);
            }
        }
    }
}

/* One box-blur pass of radius r along a line of n values, `step` apart; edges repeat the end
 * value. out[i] = mean of in[i-r .. i+r]. */
static void box_line(const float *in, float *out, int n, int step, int r)
{
    double sum = 0.0;
    for (int k = -r; k <= r; k++) {
        int j = k < 0 ? 0 : (k >= n ? n - 1 : k);
        sum += in[j * step];
    }
    for (int i = 0; i < n; i++) {
        out[i * step] = (float)(sum / (2 * r + 1));
        int add = i + r + 1, sub = i - r;
        add = add >= n ? n - 1 : add;
        sub = sub < 0 ? 0 : sub;
        sum += in[add * step] - in[sub * step];
    }
}

/* Blur img in place by radius r: three box passes across and three down, close to a Gaussian
 * blur of variance r (r+1) (each box pass adds r(r+1)/3 each way). r = 0 leaves it as it is.
 * tmp is scratch space of the same size. */
static void blur_float(float *img, int r, float *tmp)
{
    for (int pass = 0; r > 0 && pass < 3; pass++) {
        for (int y = 0; y < H; y++)
            box_line(img + y * W, tmp + y * W, W, 1, r);
        for (int x = 0; x < W; x++)
            box_line(tmp + x, img + x, H, W, r);
    }
}

/* The image of a plane: the in-focus image blurred by radius r, rounded to whole grey levels. */
static void plane_image(const float *in_focus, uint8_t *out, int r, float *a, float *b)
{
    memcpy(a, in_focus, sizeof(float) * W * H);
    blur_float(a, r, b);
    for (int i = 0; i < W * H; i++) {
        float v = a[i] + 0.5f;
        out[i] = (uint8_t)(v < 0.0f ? 0 : (v > 255.0f ? 255 : (int)v));
    }
}

/*
 * The two groups of 20 sweeps. Each group has its own seeds: one for its sharp pattern, and
 * bases for each sweep's shape and each plane's noise.
 *   tuning:   the first 20 sweeps. fit_fraction's default (0.75) was chosen on these, by
 *             trying 0.3 to 0.8 (agents/handoff/06.md).
 *   held_out: 20 more sweeps made the same way but from other seeds (so a different pattern,
 *             different sweep shapes and different noise). Added in m06 fix round 1 and never
 *             used to choose any parameter. The same limits are checked on it; if it fails, the
 *             failure is reported, not tuned away.
 */
struct m1_group {
    const char *name;
    uint32_t pattern_seed;   /* make_sharp() */
    uint32_t shape_base;     /* sweep s's shape: shape_base + shape_mult * s */
    uint32_t shape_mult;
    uint32_t noise_base;     /* plane j's noise in sweep s: noise_base + 131 * s + j */
};

static const struct m1_group m1_groups[N_GROUPS] = {
    {"tuning",   12345u,  1000u,    7919u,   50000u},
    {"held_out", 424243u, 2000003u, 104729u, 900007u},
};

struct m1_row {
    int group, sweep, repeated, n_frames, n_planes, best_plane;
    double frame_step_um, best_plane_z_um;
    enum focus_metric metric;
    struct focus_result res;
    double frames_off;   /* NAN when the status is not OK */
};

static struct m1_row m1_rows[N_GROUPS * N_SWEEPS * FOCUS_N_METRICS];
static int m1_n_rows;

static void measurement_1(int gi)
{
    const struct m1_group *grp = &m1_groups[gi];
    float *sharp = malloc(sizeof(float) * W * H);
    float *ta = malloc(sizeof(float) * W * H);
    float *tb = malloc(sizeof(float) * W * H);
    uint8_t *frame = malloc((size_t)W * H);
    uint8_t *cache[MAX_RADIUS + 1] = {0};       /* blurred pattern by radius, made when needed */
    CHECK(sharp && ta && tb && frame);
    if (!(sharp && ta && tb && frame))
        goto done;
    /* Even at best focus a microscope image is not pixel-sharp: the in-focus image is the
     * pattern blurred by radius IN_FOCUS_R (variance 2, about 1.4 pixels). A plane |d| planes
     * from the best is blurred further by radius k |d|, so its total blur variance is
     * 2 + k|d| (k|d| + 1). */
    make_sharp(sharp, grp->pattern_seed);
    blur_float(sharp, IN_FOCUS_R, ta);

    struct focus_params p;
    focus_params_default(&p);
    int n_rows = 0;

    for (int s = 0; s < N_SWEEPS; s++) {
        /* This sweep's shape, from its own seed. */
        rng = grp->shape_base + grp->shape_mult * (uint32_t)s;
        int n_planes = 9 + (int)(rnd() % 9);                  /* 9 .. 17 planes */
        int best = 2 + (int)(rnd() % (uint32_t)(n_planes - 4)); /* 2 .. n_planes-3 */
        int k_below = 1 + (int)(rnd() % 2);   /* blur radius grows 1 or 2 pixels per plane, */
        int k_above = 1 + (int)(rnd() % 2);   /* chosen apart on each side (uneven blur)    */
        double z_plane0 = -90.0 + rnd01() * 20.0;
        int repeated = s % 2;                 /* odd sweeps: planes repeat over 1 to 2 frames */
        double step = repeated ? PLANE_UM * (0.5 + 0.45 * rnd01()) : PLANE_UM;
        double z_first = repeated ? z_plane0 - PLANE_UM / 2 + rnd01() * step * 0.999 : z_plane0;

        /* Frames: frame i is at z_first + i * step and shows the plane nearest to it. */
        double z[MAX_SWEEP_FRAMES];
        int plane[MAX_SWEEP_FRAMES];
        int n = 0;
        while (n < MAX_SWEEP_FRAMES) {
            double zi = z_first + n * step;
            int j = (int)floor((zi - z_plane0) / PLANE_UM + 0.5);
            if (j > n_planes - 1)
                break;
            z[n] = zi;
            plane[n] = j;
            n++;
        }
        /* Each plane shows in 1 frame (plain sweeps) or 1 to 2 frames (repeated sweeps), and a
         * repeated sweep has at least one plane shown twice. */
        int count[MAX_PLANES] = {0}, twice = 0, bad_count = 0;
        for (int i = 0; i < n; i++)
            count[plane[i]]++;
        for (int j = 0; j < n_planes; j++) {
            if (count[j] < 1 || count[j] > (repeated ? 2 : 1))
                bad_count++;
            twice += count[j] == 2;
        }
        CHECK(bad_count == 0 && plane[0] == 0);
        CHECK(repeated ? twice > 0 : twice == 0);

        /* Score every frame with every metric. Each plane gets its own fixed noise (+-2 grey
         * levels), so frames of the same plane are identical images and score exactly alike. */
        double score[FOCUS_N_METRICS][MAX_SWEEP_FRAMES];
        uint8_t accepted[MAX_SWEEP_FRAMES];
        for (int i = 0; i < n; i++) {
            int dist = plane[i] - best;
            int r = dist < 0 ? -dist * k_below : dist * k_above;
            if (cache[r] == NULL) {
                cache[r] = malloc((size_t)W * H);
                CHECK(cache[r] != NULL);
                if (cache[r] == NULL)
                    goto done;
                plane_image(sharp, cache[r], r, ta, tb);
            }
            rng = grp->noise_base + 131u * (uint32_t)s + (uint32_t)plane[i];
            for (int q = 0; q < W * H; q++) {
                int v = cache[r][q] + (int)(rnd() % 5) - 2;
                frame[q] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
            struct focus_guard_info g;
            CHECK(focus_guard(&p, frame, W, H, &g) == FOCUS_OK);
            accepted[i] = (uint8_t)g.accepted;
            CHECK(g.accepted == 1);
            for (int m = 0; m < FOCUS_N_METRICS; m++)
                CHECK(focus_score((enum focus_metric)m, frame, W, H, &score[m][i]) == FOCUS_OK);
        }

        /* Fit with each metric; frames off = distance from the peak to the nearest frame that
         * shows the best plane, in frame steps. */
        for (int m = 0; m < FOCUS_N_METRICS; m++) {
            struct m1_row *row = &m1_rows[m1_n_rows + n_rows++];
            row->group = gi;
            row->sweep = s;
            row->repeated = repeated;
            row->n_frames = n;
            row->n_planes = n_planes;
            row->best_plane = best;
            row->frame_step_um = step;
            row->best_plane_z_um = z_plane0 + best * PLANE_UM;
            row->metric = (enum focus_metric)m;
            p.metric = (enum focus_metric)m;
            CHECK(focus_fit(&p, z, score[m], accepted, n, NULL, &row->res) == FOCUS_OK);
            row->frames_off = NAN;
            if (row->res.status == FOCUS_STATUS_OK) {
                double off = INFINITY;
                for (int i = 0; i < n; i++)
                    if (plane[i] == best && fabs(row->res.peak_z - z[i]) / step < off)
                        off = fabs(row->res.peak_z - z[i]) / step;
                row->frames_off = off;
            }
            /* Done-when lines: within 1 frame on every sweep; no repeated-plane sweep is EDGE. */
            CHECK(row->res.status == FOCUS_STATUS_OK);
            CHECK(row->frames_off <= 1.0);
            if (repeated)
                CHECK(row->res.status != FOCUS_STATUS_EDGE);
            if (!(row->res.status == FOCUS_STATUS_OK && row->frames_off <= 1.0))
                fprintf(stderr, "  %s sweep %d metric %s: status %s (%s), frames off %.3f\n",
                        grp->name, s, focus_metric_name(row->metric), focus_status_name(row->res.status),
                        focus_reason_name(row->res.reason), row->frames_off);
        }
    }
    CHECK(n_rows == N_SWEEPS * FOCUS_N_METRICS);
    m1_n_rows += n_rows;

    /* Every exit comes here, so nothing is leaked even when an allocation failed part way
     * (free(NULL) does nothing). After a failed allocation m1_n_rows is not advanced, so the
     * row-count check in main fails and no CSV is written. */
done:
    for (int r = 0; r <= MAX_RADIUS; r++)
        free(cache[r]);
    free(sharp);
    free(ta);
    free(tb);
    free(frame);
}

/* A commit id: 40 lower-case hex characters, optionally followed by "-dirty". */
static int good_commit(const char *c)
{
    size_t len = strlen(c);
    if (len != 40 && !(len == 46 && strcmp(c + 40, "-dirty") == 0))
        return 0;
    for (int i = 0; i < 40; i++)
        if (!((c[i] >= '0' && c[i] <= '9') || (c[i] >= 'a' && c[i] <= 'f')))
            return 0;
    return 1;
}

/* Writes results/m1-metrics.csv (or the given path): written to <path>.tmp, then renamed, so a
 * failed write never leaves a half file under the real name. Returns 0 on success. */
static int write_csv(const char *path, const char *commit)
{
    char tmp[4096];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "w");
    if (f == NULL)
        return -1;
    struct focus_params p;
    focus_params_default(&p);
    fprintf(f, "# ClearSweep measurement 1: focus metrics and peak fit on SYNTHETIC blur sweeps, "
               "written by tests/test_focus.c\n");
    fprintf(f, "# git_commit: %s\n", commit);
    fprintf(f, "# data: synthetic; per group one synthetic sharp pattern (%d x %d, 8-bit grey); in focus it is "
               "blurred by 3 box passes each way of radius %d; each plane is blurred further by "
               "radius 1 or 2 pixels per plane from the best plane; +-2 grey levels of fixed "
               "noise per plane; not microscope images\n", W, H, IN_FOCUS_R);
    fprintf(f, "# groups: tuning and held_out, %d sweeps each, numbered 0 to %d in each; each "
               "group has its own seeds for its pattern, sweep shapes and noise\n",
            N_SWEEPS, N_SWEEPS - 1);
    fprintf(f, "# tuning: fit_fraction %g was chosen on the tuning group (its first 20 sweeps) by "
               "trying 0.3 to 0.8; held_out: never used to choose any parameter\n",
            p.fit_fraction);
    fprintf(f, "# sweeps: even sweeps show each plane in 1 frame; odd sweeps show each plane "
               "in 1 to 2 frames (repeated = 1); planes %.1f um apart\n", PLANE_UM);
    fprintf(f, "# params: dark_mean_min %g, bright_level_min %d, bright_fraction %g, "
               "max_rejected_fraction %g, fit_fraction %g, min_rel_range %g\n",
            p.dark_mean_min, p.bright_level_min, p.bright_fraction, p.max_rejected_fraction,
            p.fit_fraction, p.min_rel_range);
    fprintf(f, "# frames_off: distance from the fitted peak z to the nearest frame showing the "
               "best plane, divided by the frame step; empty when the status is not ok\n");
    fprintf(f, "group,sweep,data,repeated,n_frames,n_planes,best_plane,frame_step_um,best_plane_z_um,"
               "metric,status,reason,n_fit,peak_z_um,frames_off\n");
    for (int i = 0; i < m1_n_rows; i++) {
        const struct m1_row *r = &m1_rows[i];
        fprintf(f, "%s,%d,synthetic,%d,%d,%d,%d,%.6f,%.6f,%s,%s,%s,%d,", m1_groups[r->group].name,
                r->sweep, r->repeated,
                r->n_frames, r->n_planes, r->best_plane, r->frame_step_um, r->best_plane_z_um,
                focus_metric_name(r->metric), focus_status_name(r->res.status),
                focus_reason_name(r->res.reason), r->res.n_fit);
        if (r->res.status == FOCUS_STATUS_OK)
            fprintf(f, "%.6f,%.4f\n", r->res.peak_z, r->frames_off);
        else
            fprintf(f, ",\n");
    }
    if (fflush(f) != 0 || ferror(f)) {
        fclose(f);
        remove(tmp);
        return -1;
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *csv = NULL, *commit = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--csv") == 0 && i + 1 < argc)
            csv = argv[++i];
        else if (strcmp(argv[i], "--commit") == 0 && i + 1 < argc)
            commit = argv[++i];
        else {
            fprintf(stderr, "usage: %s [--csv <path> --commit <40-hex sha>[-dirty]]\n", argv[0]);
            return 2;
        }
    }
    if ((csv == NULL) != (commit == NULL) || (commit != NULL && !good_commit(commit))) {
        fprintf(stderr, "test_focus: --csv and --commit go together; the commit is 40 lower-case "
                        "hex characters, optionally followed by -dirty\n");
        return 2;
    }

    test_metrics_image_a();
    test_metrics_flat_and_stripes();
    test_metrics_errors();
    test_size_limit();
    test_params();
    test_guard();
    test_fit_exact_parabola();
    test_fit_tied_copies();
    test_fit_edge();
    test_fit_low_signal();
    for (int gi = 0; gi < N_GROUPS; gi++)
        measurement_1(gi);
    CHECK(m1_n_rows == N_GROUPS * N_SWEEPS * FOCUS_N_METRICS);

    /* A results file must come only from a passing run: if any check failed, the CSV is not
     * written (an old copy at that path is left untouched) and the exit code says so. */
    if (csv != NULL && test_failed != 0) {
        fprintf(stderr, "test_focus: %d check(s) failed, so %s was not written\n", test_failed,
                csv);
    } else if (csv != NULL) {
        if (write_csv(csv, commit) != 0) {
            fprintf(stderr, "test_focus: could not write %s\n", csv);
            return 1;
        }
        printf("test_focus: wrote %s\n", csv);
    }
    return TEST_DONE();
}
