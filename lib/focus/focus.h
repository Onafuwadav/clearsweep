// Focus library: sharpness metrics, the dark-frame guard and the peak fit for 8-bit grey frames
#ifndef CLEARSWEEP_FOCUS_H
#define CLEARSWEEP_FOCUS_H

#include <stdint.h>

// Converted OpenFlexure frame size, in pixels.
#define FOCUS_FRAME_W 832
#define FOCUS_FRAME_H 624

// Largest image, in pixels (2^21, about 4 frames): focus.c's 64-bit sums are shown to stay below
// 2^64 up to here, tightest for normalised variance (about 2.9e17). Raise it only with new bounds.
#define FOCUS_MAX_PIXELS (UINT64_C(1) << 21)

// Most frames one sweep may fit: a 4 µm sweep at 10 µm/s and 30 frames/s is about 12 frames,
// an EDGE retry about 24.
#define FOCUS_MAX_FRAMES 512

#define FOCUS_OK       0
// NULL pointer, image too small or too large, n out of range, or a bad parameter
#define FOCUS_EINVAL (-1)

// JPEG size, the fifth metric compared, is computed on the host and is not here.
enum focus_metric {
    FOCUS_BRENNER = 0,
    FOCUS_TENENGRAD,
    // Squared and averaged, no mean subtracted
    FOCUS_LAPLACIAN,
    FOCUS_NORMVAR,
    FOCUS_N_METRICS
};

enum focus_status {
    FOCUS_STATUS_OK = 0,
    // The peak is at or past the sweep's ends, or the curve is too flat
    FOCUS_STATUS_EDGE,
    // Too many frames rejected as dark, or too few left to fit
    FOCUS_STATUS_LOW_SIGNAL
};

// Why a sweep got its status, for logs and tests.
enum focus_reason {
    FOCUS_REASON_NONE = 0,
    // LOW_SIGNAL: more than max_rejected_fraction of the frames rejected
    FOCUS_REASON_TOO_DARK,
    // LOW_SIGNAL: fewer than 3 frames passed the guard
    FOCUS_REASON_TOO_FEW,
    // EDGE: highest and lowest score closer than min_rel_range
    FOCUS_REASON_FLAT,
    // EDGE: the highest score is on the first or last frame
    FOCUS_REASON_BEST_AT_END,
    // EDGE: the fitted parabola does not open downwards
    FOCUS_REASON_NOT_DOWN,
    // EDGE: the parabola's top lies outside the frames' z range
    FOCUS_REASON_PEAK_OUTSIDE
};

// Every tunable of the library; focus_params_default() fills in the defaults. No threshold has
// a source, so each is an ASSUMPTION.
struct focus_params {
    // Metric the sweep scores with; default FOCUS_BRENNER.
    enum focus_metric metric;

    // Guard: reject a frame with mean below dark_mean_min or its brightest bright_fraction below
    // bright_level_min, so one stuck bright pixel cannot make a black frame look lit.
    // ASSUMPTION: dark_mean_min = 20 grey levels (of 0..255).
    double dark_mean_min;
    // ASSUMPTION: bright_level_min = 50 grey levels.
    int    bright_level_min;
    // ASSUMPTION: bright_fraction = 0.01 (the brightest 1 % of pixels).
    double bright_fraction;

    // ASSUMPTION: max_rejected_fraction = 0.25; more rejected frames than this gives LOW_SIGNAL.
    double max_rejected_fraction;

    // Fit frames: score >= lowest + fit_fraction * (highest - lowest), over accepted frames.
    // ASSUMPTION: fit_fraction = 0.75 (0.5 left normvar more than 1 frame off on a sweep).
    double fit_fraction;

    // ASSUMPTION: min_rel_range = 0.05; EDGE when (highest - lowest) <= min_rel_range * |highest|.
    double min_rel_range;
};

// Fills *p with the defaults given above.
void focus_params_default(struct focus_params *p);

// Takes a parameter set; returns FOCUS_OK if the metric is known and every value is finite and in
// range, else FOCUS_EINVAL.
int focus_params_check(const struct focus_params *p);

// Each metric takes a w x h image and writes its score to *out (higher is sharper).
// Returns FOCUS_EINVAL, leaving *out alone, on NULL or an image too small (w >= 3) or too large.
int focus_brenner(const uint8_t *img, int w, int h, double *out);
// Needs w >= 3, h >= 3.
int focus_tenengrad(const uint8_t *img, int w, int h, double *out);
// Needs w >= 3, h >= 3.
int focus_laplacian(const uint8_t *img, int w, int h, double *out);
// Needs w >= 1, h >= 1.
int focus_normvar(const uint8_t *img, int w, int h, double *out);

// Takes a metric and an image, writes that metric's score to *out.
// Returns FOCUS_EINVAL for an unknown metric or a bad image.
int focus_score(enum focus_metric m, const uint8_t *img, int w, int h, double *out);

// Returns the metric's short name as written in CSVs ("brenner" ...), or NULL for an unknown m.
const char *focus_metric_name(enum focus_metric m);

struct focus_guard_info {
    double mean;
    // Grey level reached by the brightest bright_fraction of pixels
    int    bright_level;
    // 1 if the frame passed the guard, 0 if it was rejected
    int    accepted;
};

// Takes a frame and fills *info with its mean, bright level and whether it passed the guard.
// Returns FOCUS_EINVAL on NULL, an empty image or one over FOCUS_MAX_PIXELS pixels.
int focus_guard(const struct focus_params *p, const uint8_t *img, int w, int h,
                struct focus_guard_info *out);

struct focus_result {
    enum focus_status status;
    enum focus_reason reason;
    int    n_frames;
    int    n_rejected;
    // Frames in the parabola fit; 0 if no fit was made
    int    n_fit;
    // Index of the highest-scoring accepted frame, or -1
    int    best;
    // Score threshold for joining the fit, or 0 if not reached
    double threshold;
    // score = a*u^2 + b*u + c with u = z - z_ref (µm); 0 if no fit
    double a, b, c;
    // Mean z of the fit frames (µm); fitting about it keeps the sums accurate
    double z_ref;
    // The parabola's top in µm, z_ref - b/(2a); only meaningful when OK
    double peak_z;
};

// Takes n frames' z (µm, distinct), scores and guard verdicts; fits the peak into *out, and marks
// the frames used in in_fit if not NULL. Returns FOCUS_EINVAL on bad arguments or n out of range.
int focus_fit(const struct focus_params *p, const double *z, const double *score,
              const uint8_t *accepted, int n, uint8_t *in_fit, struct focus_result *out);

// Returns "ok", "edge", "low_signal", or NULL for an unknown value.
const char *focus_status_name(enum focus_status s);

// Returns the reason's name as written in CSVs ("none", "too_dark" ...), or NULL.
const char *focus_reason_name(enum focus_reason r);

#endif
