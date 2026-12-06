/*
 * focus.c: sharpness metrics, the dark-frame guard and the peak fit. See focus.h.
 *
 * Notation used in the formulas: I(r, c) is the grey level at row r, column c of a w x h
 * image, rows 0..h-1, columns 0..w-1. N = w * h.
 *
 * Sums are kept in 64-bit whole numbers wherever the formula allows, so a score does not
 * depend on the order pixels are added in. The largest sums, for a 832 x 624 frame, fit with
 * room to spare (each is noted below).
 *
 * Sources. The formulas follow the comparison papers below; the original paper for each metric
 * is named next to it. Which record was checked for each citation, and which claims its own
 * text confirms, is in docs/notes/citations.md (task 18). In short: the Laplacian matches its
 * source; the normalised variance does not match [Groen85]'s text (see that metric); the
 * Brenner and Tenengrad sources could not be read, so those formulas are unchecked.
 *   [Sun04]   Y. Sun, S. Duthaler, B. J. Nelson, "Autofocusing in computer microscopy: selecting
 *             the optimal focus algorithm", Microscopy Research and Technique 65(3), 139-149,
 *             2004.
 *   [Groen85] F. C. A. Groen, I. T. Young, G. Ligthart, "A comparison of different focus
 *             functions for use in autofocus algorithms", Cytometry 6(2), 81-91, 1985.
 */
#include "focus.h"

#include <math.h>
#include <stddef.h>

/* 1 if a w x h image (w, h >= 1) has more than FOCUS_MAX_PIXELS pixels. The product is taken in
 * 64 bits, so it cannot overflow for any int w and h. */
static int too_big(int w, int h)
{
    return (uint64_t)w * (uint64_t)h > FOCUS_MAX_PIXELS;
}

/* Pixel (r, c) of a w-wide image, as a signed 64-bit number so differences can be negative. */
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

/* ------------------------------------------------------------------------------- metrics */

/*
 * Brenner gradient. The squared difference between each pixel and the pixel two columns to its
 * right, summed over the image:
 *     B = sum over r = 0..h-1, c = 0..w-3 of ( I(r, c+2) - I(r, c) )^2
 * No threshold. This is the same formula as tools/neighbour_check.py.
 * Source: J. F. Brenner et al., "An automated microscope for cytologic research: a preliminary
 * evaluation", Journal of Histochemistry and Cytochemistry 24(1), 100-111, 1976; as in [Sun04].
 * Largest value for 832 x 624: 255^2 * 830 * 624, about 3.4e10; for FOCUS_MAX_PIXELS (2^21):
 * 255^2 * 2^21, about 1.4e11. Both fit in 64 bits.
 */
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

/*
 * Tenengrad. The squared Sobel gradient, summed over every pixel that has all 8 neighbours:
 *     Gx(r, c) =  I(r-1,c+1) + 2 I(r,c+1) + I(r+1,c+1) - I(r-1,c-1) - 2 I(r,c-1) - I(r+1,c-1)
 *     Gy(r, c) =  I(r+1,c-1) + 2 I(r+1,c) + I(r+1,c+1) - I(r-1,c-1) - 2 I(r-1,c) - I(r-1,c+1)
 *     T = sum over r = 1..h-2, c = 1..w-2 of Gx^2 + Gy^2
 * [Sun04] also allows a threshold below which a gradient is not counted; here it is 0 (every
 * pixel counts), so the metric has no extra parameter.
 * Source: J. M. Tenenbaum, "Accommodation in computer vision", PhD thesis, Stanford, 1970;
 * E. Krotkov, "Focusing", International Journal of Computer Vision 1(3), 223-237, 1988 (the
 * publisher's Crossref record dates the issue October 1988); as in
 * [Sun04].
 * Largest value: |Gx|, |Gy| <= 4 * 255 = 1020, so 2 * 1020^2 * 830 * 622, about 1.1e12, for a
 * frame; 2 * 1020^2 * 2^21, about 4.4e12, for FOCUS_MAX_PIXELS.
 */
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

/*
 * OpenFlexure's Laplacian. The image is convolved with the 3 x 3 Laplacian kernel
 *      0  1  0
 *      1 -4  1
 *      0  1  0
 * and the result is squared and averaged over the image. No mean is subtracted (so this is the
 * mean square of the Laplacian, not its variance). Here the kernel is applied at every pixel
 * that has all 4 neighbours,
 *     L(r, c) = I(r-1,c) + I(r+1,c) + I(r,c-1) + I(r,c+1) - 4 I(r,c),
 * r = 1..h-2, c = 1..w-2 (M = (w-2)(h-2) values), and
 *     LAP = (1/M) sum L^2
 * The sum is exact in 64-bit whole numbers; the one division is at the end.
 * Source: J. Knapper et al., "Fast, high-precision autofocus on a motorised microscope:
 * Automating blood sample imaging on the OpenFlexure Microscope", arXiv:2109.06842v2, p. 5,
 * eq. 1 (journal version: Journal of Microscopy 285, 29-39, 2022); read via
 * docs/notes/stop-and-go.md, section A. The frames here are already grey, so the paper's
 * conversion to grey is not needed.
 * ASSUMPTION: the paper does not state how the edge pixels (those without all 4 neighbours) are
 * handled. Using only the inner pixels, and averaging over those M pixels, is an assumption.
 * Largest values: |L| <= 4 * 255 = 1020, so sum L^2 <= 1020^2 * 516,260, about 5.4e11, for a
 * frame; 1020^2 * 2^21, about 2.2e12, for FOCUS_MAX_PIXELS. Both fit in 64 bits, and both are
 * below 2^53 (about 9.0e15), so turning the sum into a double is exact too.
 */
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

/*
 * Normalised variance. The grey-level variance divided by the mean, so a brighter frame does
 * not score higher just for being brighter:
 *     mu = (1/N) sum I,   NV = (1 / (N * mu)) sum (I - mu)^2
 * which, with S1 = sum I and S2 = sum I^2, is exactly
 *     NV = ( N * S2 - S1^2 ) / ( N * S1 )
 * The numerator is computed exactly in 64-bit whole numbers. An all-black frame (S1 = 0) has
 * no mean to divide by; it scores 0.
 * Source: [Groen85]; as in [Sun04]. NOTE (task 18, docs/notes/citations.md): [Groen85]'s own
 * text (p. 85) divides the variance by the squared mean, not the mean as here. Whether [Sun04]
 * uses the form here could not be checked.
 * Largest values: N * S2 <= 519,168 * 519,168 * 255^2, about 1.8e16, for a frame; for
 * FOCUS_MAX_PIXELS, 2^21 * 2^21 * 255^2, about 2.9e17. S1^2 is the same in both cases.
 */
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
    uint64_t num = (uint64_t)n * s2 - s1 * s1;   /* >= 0 by Cauchy-Schwarz */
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

/* -------------------------------------------------------------------------- dark-frame guard */

/*
 * The guard counts how many pixels have each grey level (a histogram, 256 counts), then:
 *   mean          = (sum of all grey levels) / N
 *   bright_level  = counting pixels down from grey level 255, the first level at which at least
 *                   k = ceil(bright_fraction * N) pixels (and at least 1) have been counted.
 *                   So with bright_fraction 0.01, it is the level the brightest 1 % reach.
 * The frame is accepted if mean >= dark_mean_min and bright_level >= bright_level_min.
 */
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

/* ------------------------------------------------------------------------------- peak fit */

/*
 * Least-squares parabola y = A v^2 + B v + C through k points (v[i], y[i]), by the normal
 * equations, solved with Cramer's rule. Returns 0 if the points do not fix a parabola (fewer
 * than 3 distinct v), 1 otherwise. The caller scales v and y to about 1 first, so the sums
 * stay well conditioned.
 */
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
    /* Normal equations:  [s4 s3 s2] [A]   [t2]
     *                    [s3 s2 s1] [B] = [t1]
     *                    [s2 s1 s0] [C]   [t0]                                               */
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

/*
 * focus_fit: the status rules, checked in this order (the first that applies wins).
 *
 *   1. LOW_SIGNAL (TOO_DARK) if more than max_rejected_fraction of the n frames were rejected
 *      by the guard.
 *   2. LOW_SIGNAL (TOO_FEW) if fewer than 3 frames were accepted: a parabola needs 3.
 *   From here on only accepted frames count, taken in order of z. "lowest" and "highest" are
 *   their lowest and highest scores.
 *   3. EDGE (FLAT) if highest - lowest <= min_rel_range * |highest|: the curve is too flat to
 *      place a peak.
 *   4. EDGE (BEST_AT_END) if the frame with the lowest z or the frame with the highest z scores
 *      `highest` (it is the best frame, or tied for best). A peak there would be extrapolated.
 *   5. The fit set: every accepted frame with score >= lowest + fit_fraction * (highest -
 *      lowest). Then, on each side of the best frame (lower z, higher z) separately: if no
 *      frame of the fit set on that side scores below `highest`, accepted frames on that side
 *      are added, going outwards from the best frame, until one scoring below `highest` has
 *      been added. Such a frame exists on both sides, since rule 4 has made sure neither end
 *      frame scores `highest`. So the fit always has the top and a lower frame on each side of
 *      it, at least 3 frames at 3 different z.
 *      Why: on a blood tile several frames show one plane and score exactly the same, and the
 *      blur can grow faster on one side of focus than the other. The threshold alone can then
 *      pick, say, two copies of the best plane and two copies of the next plane on one side
 *      only (scores 10, 10, 7, 7); a parabola through those is flat or opens upwards.
 *   6. EDGE (NOT_DOWN) if the least-squares parabola through the fit set does not open
 *      downwards (A >= 0), or the fit set does not fix a parabola.
 *   7. EDGE (PEAK_OUTSIDE) if the parabola's top is below the lowest z or above the highest z of
 *      the accepted frames.
 *   8. Otherwise OK, with peak_z at the parabola's top.
 * "best" is the accepted frame with the highest score; on a tie, the one with the lowest z.
 */
int focus_fit(const struct focus_params *p, const double *z, const double *score,
              const uint8_t *accepted, int n, uint8_t *in_fit, struct focus_result *out)
{
    if (out == NULL || focus_params_check(p) != FOCUS_OK || n < 0 || n > FOCUS_MAX_FRAMES)
        return FOCUS_EINVAL;
    if (n > 0 && (z == NULL || score == NULL || accepted == NULL))
        return FOCUS_EINVAL;

    int order[FOCUS_MAX_FRAMES];   /* accepted frame indices, sorted by z */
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

    /* Accepted frames, sorted by z (insertion sort: n is small and no memory is allocated). */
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

    /* Rule 1. */
    if ((double)out->n_rejected > p->max_rejected_fraction * (double)n) {
        out->status = FOCUS_STATUS_LOW_SIGNAL;
        out->reason = FOCUS_REASON_TOO_DARK;
        return FOCUS_OK;
    }
    /* Rule 2. */
    if (k < 3) {
        out->status = FOCUS_STATUS_LOW_SIGNAL;
        out->reason = FOCUS_REASON_TOO_FEW;
        return FOCUS_OK;
    }

    double lowest = score[order[0]], highest = score[order[0]];
    int best_pos = 0;                     /* position of the best frame in order[] */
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

    /* Rule 3. */
    if (highest - lowest <= p->min_rel_range * fabs(highest)) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_FLAT;
        return FOCUS_OK;
    }
    /* Rule 4. */
    if (score[order[0]] == highest || score[order[k - 1]] == highest) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_BEST_AT_END;
        return FOCUS_OK;
    }

    /* Rule 5: the fit set, as positions in order[]. */
    double thr = lowest + p->fit_fraction * (highest - lowest);
    out->threshold = thr;
    uint8_t use[FOCUS_MAX_FRAMES];
    int m = 0;
    for (int j = 0; j < k; j++) {
        use[j] = score[order[j]] >= thr;
        m += use[j];
    }
    /* Below the best (positions best_pos-1 down to 0), then above it (best_pos+1 up to k-1). */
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

    /* Rule 6: fit about the mean z of the fit set, with z scaled by its largest distance from
     * that mean and scores scaled by `highest`, so every sum is near 1 in size. */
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
    /* Back from scaled units: score = ys * (A (u/zs)^2 + B (u/zs) + C), u = z - zref. */
    out->a = ys * A / (zs * zs);
    out->b = ys * B / zs;
    out->c = ys * C;
    if (!(A < 0.0)) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_NOT_DOWN;
        return FOCUS_OK;
    }
    /* The top of y = A v^2 + B v + C is at v = -B / (2A). */
    out->peak_z = zref + zs * (-B / (2.0 * A));

    /* Rule 7. */
    if (out->peak_z < z[order[0]] || out->peak_z > z[order[k - 1]]) {
        out->status = FOCUS_STATUS_EDGE;
        out->reason = FOCUS_REASON_PEAK_OUTSIDE;
        return FOCUS_OK;
    }
    out->status = FOCUS_STATUS_OK;
    out->reason = FOCUS_REASON_NONE;
    return FOCUS_OK;
}
