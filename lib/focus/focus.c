// Focus metrics, dark-frame guard and peak fit, in 64-bit integer sums so order never matters.

#include "focus.h"

#include <math.h>
#include <stddef.h>

// Returns 1 if a w x h image has more than FOCUS_MAX_PIXELS pixels; the 64-bit product cannot
// overflow for any int w and h.
static int too_big(int w, int h)
{
    return (uint64_t)w * (uint64_t)h > FOCUS_MAX_PIXELS;
}

// Signed 64 bits, so differences of pixels can be negative.
#define PX(img, w, r, c) ((int64_t)(img)[(size_t)(r) * (size_t)(w) + (size_t)(c)])

void focus_params_default(struct focus_params *p)
{
    if (p == NULL)
        return;
    p->metric = FOCUS_BRENNER;
    p->dark_mean_min = 20.0;
    p->bright_level_min = 50;
    p->bright_fraction = 0.01;
    p->max_rejected_fraction = 0.25;
    p->fit_fraction = 0.75;
    p->min_rel_range = 0.05;
}

static int in_range(double v, double lo, double hi)
{
    return isfinite(v) && v >= lo && v <= hi;
}

int focus_params_check(const struct focus_params *p)
{
    if (p == NULL)
        return FOCUS_EINVAL;
    if ((int)p->metric < 0 || (int)p->metric >= FOCUS_N_METRICS)
        return FOCUS_EINVAL;
    if (!in_range(p->dark_mean_min, 0.0, 255.0))
        return FOCUS_EINVAL;
    if (p->bright_level_min < 0 || p->bright_level_min > 255)
        return FOCUS_EINVAL;
    if (!in_range(p->bright_fraction, 0.0, 1.0) || p->bright_fraction <= 0.0)
        return FOCUS_EINVAL;
    if (!in_range(p->max_rejected_fraction, 0.0, 1.0))
        return FOCUS_EINVAL;
    if (!in_range(p->fit_fraction, 0.0, 1.0) || p->fit_fraction >= 1.0)
        return FOCUS_EINVAL;
    if (!in_range(p->min_rel_range, 0.0, 1.0) || p->min_rel_range >= 1.0)
        return FOCUS_EINVAL;
    return FOCUS_OK;
}

// Brenner: sum over r, c = 0..w-3 of (I(r, c+2) - I(r, c))^2, no threshold, as neighbour_check.py.
// At most 255^2 * 2^21 (about 1.4e11) for the largest image, well within 64 bits.
int focus_brenner(const uint8_t *img, int w, int h, double *out)
{
    if (img == NULL || out == NULL || w < 3 || h < 1 || too_big(w, h))
        return FOCUS_EINVAL;
    uint64_t sum = 0;
    for (int r = 0; r < h; r++) {
        for (int c = 0; c <= w - 3; c++) {
            int64_t d = PX(img, w, r, c + 2) - PX(img, w, r, c);
            sum += (uint64_t)(d * d);
        }
    }
    *out = (double)sum;
    return FOCUS_OK;
}

// Tenengrad: sum over inner pixels of Gx^2 + Gy^2 (3 x 3 Sobel), gradient threshold 0.
// |Gx|, |Gy| <= 1020, so at most 2 * 1020^2 * 2^21 (about 4.4e12) for the largest image.
int focus_tenengrad(const uint8_t *img, int w, int h, double *out)
{
    if (img == NULL || out == NULL || w < 3 || h < 3 || too_big(w, h))
        return FOCUS_EINVAL;
    uint64_t sum = 0;
    for (int r = 1; r <= h - 2; r++) {
        for (int c = 1; c <= w - 2; c++) {
            int64_t gx = PX(img, w, r - 1, c + 1) + 2 * PX(img, w, r, c + 1) + PX(img, w, r + 1, c + 1)
                       - PX(img, w, r - 1, c - 1) - 2 * PX(img, w, r, c - 1) - PX(img, w, r + 1, c - 1);
            int64_t gy = PX(img, w, r + 1, c - 1) + 2 * PX(img, w, r + 1, c) + PX(img, w, r + 1, c + 1)
                       - PX(img, w, r - 1, c - 1) - 2 * PX(img, w, r - 1, c) - PX(img, w, r - 1, c + 1);
            sum += (uint64_t)(gx * gx + gy * gy);
        }
    }
    *out = (double)sum;
    return FOCUS_OK;
}

// OpenFlexure's Laplacian: mean over inner pixels of L^2, L = 4-neighbour sum - 4 I(r, c); no mean
// subtracted. Sum at most 1020^2 * 2^21 (about 2.2e12), below 2^53, so its double is exact.
// ASSUMPTION: edge pixels (without all 4 neighbours) are left out; the source does not say.
int focus_laplacian(const uint8_t *img, int w, int h, double *out)
{
    if (img == NULL || out == NULL || w < 3 || h < 3 || too_big(w, h))
        return FOCUS_EINVAL;
    uint64_t sumsq = 0;
    for (int r = 1; r <= h - 2; r++) {
        for (int c = 1; c <= w - 2; c++) {
            int64_t l = PX(img, w, r - 1, c) + PX(img, w, r + 1, c) + PX(img, w, r, c - 1)
                      + PX(img, w, r, c + 1) - 4 * PX(img, w, r, c);
            sumsq += (uint64_t)(l * l);
        }
    }
    uint64_t m = (uint64_t)(w - 2) * (uint64_t)(h - 2);
    *out = (double)sumsq / (double)m;
    return FOCUS_OK;
}

// Normalised variance: (N * S2 - S1^2) / (N * S1), variance over mean so a brighter frame does
// not score higher for brightness alone. An all-black frame (S1 = 0) scores 0.
int focus_normvar(const uint8_t *img, int w, int h, double *out)
{
    if (img == NULL || out == NULL || w < 1 || h < 1 || too_big(w, h))
        return FOCUS_EINVAL;
    uint64_t s1 = 0, s2 = 0;
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        uint64_t v = img[i];
        s1 += v;
        s2 += v * v;
    }
    if (s1 == 0) {
        *out = 0.0;
        return FOCUS_OK;
    }
    // Non-negative by Cauchy-Schwarz
    uint64_t num = (uint64_t)n * s2 - s1 * s1;
    *out = (double)num / ((double)n * (double)s1);
    return FOCUS_OK;
}

int focus_score(enum focus_metric m, const uint8_t *img, int w, int h, double *out)
{
    switch (m) {
    case FOCUS_BRENNER:   return focus_brenner(img, w, h, out);
    case FOCUS_TENENGRAD: return focus_tenengrad(img, w, h, out);
    case FOCUS_LAPLACIAN: return focus_laplacian(img, w, h, out);
    case FOCUS_NORMVAR:   return focus_normvar(img, w, h, out);
    default:              return FOCUS_EINVAL;
    }
}

const char *focus_metric_name(enum focus_metric m)
{
    switch (m) {
    case FOCUS_BRENNER:   return "brenner";
    case FOCUS_TENENGRAD: return "tenengrad";
    case FOCUS_LAPLACIAN: return "laplacian";
    case FOCUS_NORMVAR:   return "normvar";
    default:              return NULL;
    }
}

const char *focus_status_name(enum focus_status s)
{
    switch (s) {
    case FOCUS_STATUS_OK:         return "ok";
    case FOCUS_STATUS_EDGE:       return "edge";
    case FOCUS_STATUS_LOW_SIGNAL: return "low_signal";
    default:                      return NULL;
    }
}

const char *focus_reason_name(enum focus_reason r)
{
    switch (r) {
    case FOCUS_REASON_NONE:         return "none";
    case FOCUS_REASON_TOO_DARK:     return "too_dark";
    case FOCUS_REASON_TOO_FEW:      return "too_few";
    case FOCUS_REASON_FLAT:         return "flat";
    case FOCUS_REASON_BEST_AT_END:  return "best_at_end";
    case FOCUS_REASON_NOT_DOWN:     return "not_down";
    case FOCUS_REASON_PEAK_OUTSIDE: return "peak_outside";
    default:                        return NULL;
    }
}

// bright_level: counting down from grey level 255, the first level by which ceil(bright_fraction
// * N) pixels (at least 1) have been counted. Accepted if mean and bright_level reach the minimums.
int focus_guard(const struct focus_params *p, const uint8_t *img, int w, int h,
                struct focus_guard_info *out)
{
    if (img == NULL || out == NULL || w < 1 || h < 1 || too_big(w, h) ||
        focus_params_check(p) != FOCUS_OK)
        return FOCUS_EINVAL;
    uint64_t hist[256] = {0};
    uint64_t sum = 0;
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        hist[img[i]]++;
        sum += img[i];
    }
    uint64_t k = (uint64_t)ceil(p->bright_fraction * (double)n);
    if (k < 1)
        k = 1;
    if (k > n)
        k = n;
    uint64_t counted = 0;
    int level = 0;
    for (int g = 255; g >= 0; g--) {
        counted += hist[g];
        if (counted >= k) {
            level = g;
            break;
        }
    }
    out->mean = (double)sum / (double)n;
    out->bright_level = level;
    out->accepted = (out->mean >= p->dark_mean_min && level >= p->bright_level_min) ? 1 : 0;
    return FOCUS_OK;
}

// Takes k points, writes the least-squares parabola y = A v^2 + B v + C. Returns 0 if fewer than 3
// distinct v fix no parabola, else 1. Callers scale v and y to about 1 to keep it well conditioned.
static int fit_parabola(const double *v, const double *y, int k, double *A, double *B, double *C)
{
    double s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, t0 = 0, t1 = 0, t2 = 0;
    for (int i = 0; i < k; i++) {
        double x = v[i], x2 = x * x;
        s0 += 1.0;
        s1 += x;
        s2 += x2;
        s3 += x2 * x;
        s4 += x2 * x2;
        t0 += y[i];
        t1 += y[i] * x;
        t2 += y[i] * x2;
    }
    // Normal equations [s4 s3 s2; s3 s2 s1; s2 s1 s0] [A B C] = [t2 t1 t0], by Cramer's rule.
    double det = s4 * (s2 * s0 - s1 * s1) - s3 * (s3 * s0 - s1 * s2) + s2 * (s3 * s1 - s2 * s2);
    if (!(fabs(det) > 1e-12 * (s4 * s2 * s0 + 1e-300)))
        return 0;
    double dA = t2 * (s2 * s0 - s1 * s1) - s3 * (t1 * s0 - s1 * t0) + s2 * (t1 * s1 - s2 * t0);
    double dB = s4 * (t1 * s0 - t0 * s1) - t2 * (s3 * s0 - s1 * s2) + s2 * (s3 * t0 - t1 * s2);
    double dC = s4 * (s2 * t0 - s1 * t1) - s3 * (s3 * t0 - s1 * t2) + t2 * (s3 * s1 - s2 * s2);
    *A = dA / det;
    *B = dB / det;
    *C = dC / det;
    return 1;
}

// Status rules, first match wins: 1 TOO_DARK, 2 TOO_FEW (< 3 accepted), 3 FLAT, 4 BEST_AT_END,
// 5 fit set, 6 NOT_DOWN, 7 PEAK_OUTSIDE, else OK. "best" breaks a tie by lowest z.
int focus_fit(const struct focus_params *p, const double *z, const double *score,
              const uint8_t *accepted, int n, uint8_t *in_fit, struct focus_result *out)
{
    if (out == NULL || focus_params_check(p) != FOCUS_OK || n < 0 || n > FOCUS_MAX_FRAMES)
        return FOCUS_EINVAL;
    if (n > 0 && (z == NULL || score == NULL || accepted == NULL))
        return FOCUS_EINVAL;

    // Accepted frame indices, sorted by z
    int order[FOCUS_MAX_FRAMES];
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (accepted[i] && !(isfinite(z[i]) && isfinite(score[i])))
            return FOCUS_EINVAL;
    }

    *out = (struct focus_result){0};
    out->n_frames = n;
    out->best = -1;
    if (in_fit != NULL) {
        for (int i = 0; i < n; i++)
            in_fit[i] = 0;
    }

    // Insertion sort: n is small and nothing is allocated.
    for (int i = 0; i < n; i++) {
        if (!accepted[i]) {
            out->n_rejected++;
            continue;
        }
        int j = k++;
        while (j > 0 && z[order[j - 1]] > z[i]) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }

    // Rule 1: too many frames rejected by the guard.
    if ((double)out->n_rejected > p->max_rejected_fraction * (double)n) {
        out->status = FOCUS_STATUS_LOW_SIGNAL;
        out->reason = FOCUS_REASON_TOO_DARK;
        return FOCUS_OK;
    }
    // Rule 2: a parabola needs 3 frames.
    if (k < 3) {
        out->status = FOCUS_STATUS_LOW_SIGNAL;
        out->reason = FOCUS_REASON_TOO_FEW;
        return FOCUS_OK;
    }

    double lowest = score[order[0]], highest = score[order[0]];
    // Position of the best frame in order[]
    int best_pos = 0;
    for (int j = 1; j < k; j++) {
        double s = score[order[j]];
        if (s < lowest)
            lowest = s;
        if (s > highest) {
            highest = s;
            best_pos = j;
        }
    }
    out->best = order[best_pos];

    // Rule 3: too flat to place a peak.
    if (highest - lowest <= p->min_rel_range * fabs(highest)) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_FLAT;
        return FOCUS_OK;
    }
    // Rule 4: the best score at either end means the peak would be extrapolated.
    if (score[order[0]] == highest || score[order[k - 1]] == highest) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_BEST_AT_END;
        return FOCUS_OK;
    }

    // Frames above the threshold, widened so each side of the best holds a lower score: blood
    // tiles repeat planes (scores 10, 10, 7, 7 on one side), which alone fit a flat parabola.
    double thr = lowest + p->fit_fraction * (highest - lowest);
    out->threshold = thr;
    uint8_t use[FOCUS_MAX_FRAMES];
    int m = 0;
    for (int j = 0; j < k; j++) {
        use[j] = score[order[j]] >= thr;
        m += use[j];
    }
    // Rule 4 guarantees a frame scoring below `highest` on each side, so each search ends.
    for (int dir = -1; dir <= 1; dir += 2) {
        int has_lower = 0;
        for (int j = best_pos + dir; j >= 0 && j < k; j += dir)
            if (use[j] && score[order[j]] < highest)
                has_lower = 1;
        for (int j = best_pos + dir; !has_lower && j >= 0 && j < k; j += dir) {
            if (!use[j]) {
                use[j] = 1;
                m++;
            }
            if (score[order[j]] < highest)
                has_lower = 1;
        }
    }

    // Rule 6: fit about the fit set's mean z, z scaled by its largest distance and scores by
    // `highest`, so every sum is near 1.
    double zref = 0.0;
    for (int j = 0; j < k; j++)
        if (use[j])
            zref += z[order[j]];
    zref /= m;
    double zs = 0.0;
    for (int j = 0; j < k; j++)
        if (use[j] && fabs(z[order[j]] - zref) > zs)
            zs = fabs(z[order[j]] - zref);
    double ys = fabs(highest) > 0.0 ? fabs(highest) : 1.0;
    double v[FOCUS_MAX_FRAMES], y[FOCUS_MAX_FRAMES];
    int q = 0;
    for (int j = 0; j < k; j++) {
        if (!use[j])
            continue;
        v[q] = zs > 0.0 ? (z[order[j]] - zref) / zs : 0.0;
        y[q] = score[order[j]] / ys;
        q++;
    }
    out->n_fit = m;
    out->z_ref = zref;
    if (in_fit != NULL) {
        for (int j = 0; j < k; j++)
            if (use[j])
                in_fit[order[j]] = 1;
    }
    double A, B, C;
    if (zs == 0.0 || !fit_parabola(v, y, m, &A, &B, &C)) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_NOT_DOWN;
        return FOCUS_OK;
    }
    // Back from scaled units: score = ys * (A (u/zs)^2 + B (u/zs) + C), u = z - zref.
    out->a = ys * A / (zs * zs);
    out->b = ys * B / zs;
    out->c = ys * C;
    if (!(A < 0.0)) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_NOT_DOWN;
        return FOCUS_OK;
    }
    out->peak_z = zref + zs * (-B / (2.0 * A));

    // Rule 7: the top must lie within the accepted frames' z range.
    if (out->peak_z < z[order[0]] || out->peak_z > z[order[k - 1]]) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_PEAK_OUTSIDE;
        return FOCUS_OK;
    }
    out->status = FOCUS_STATUS_OK;
    out->reason = FOCUS_REASON_NONE;
    return FOCUS_OK;
}
