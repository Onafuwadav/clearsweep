/*
 * focus.h: the focus library. Plain C, no QNX calls, no memory allocation, so it builds and is
 * unit-tested on Ubuntu as well as in `focusd`.
 *
 * It turns a list of (z, frame) pairs into a focus answer, in three parts:
 *
 *   1. Sharpness metrics: one number per frame, higher = sharper. Four are here: Brenner,
 *      Tenengrad, OpenFlexure's Laplacian and normalised variance (docs/notes/decisions.md, "The
 *      focus metrics"). The focus loop uses Brenner (plan, "Measurements": Brenner for the whole
 *      submission); the other three are for the metric comparison (measurements 1 and 6). JPEG
 *      size, the fifth metric in measurement 6, is computed on the host and is not in this
 *      library.
 *   2. The dark-frame guard: rejects a frame that is too dark to score (a blank or near-black
 *      frame can fool a metric; plan, "Other faults").
 *   3. The peak fit: a least-squares parabola through the sweep's good frames, giving the peak z
 *      and a status: OK, EDGE or LOW_SIGNAL (plan, "Flow A", step 7).
 *
 * Images are 8-bit grey, stored row after row with no padding: pixel (row r, column c) is
 * img[r * w + c]. `focusd`'s frames are FOCUS_FRAME_W x FOCUS_FRAME_H; the functions take any
 * size from the metric's minimum up to FOCUS_MAX_PIXELS pixels, so the tests can use tiny images
 * worked out by hand.
 */
#ifndef CLEARSWEEP_FOCUS_H
#define CLEARSWEEP_FOCUS_H

#include <stdint.h>

/* The frame size of the converted OpenFlexure frames (plan, "Guest setup for every run"). */
#define FOCUS_FRAME_W 832
#define FOCUS_FRAME_H 624

/*
 * The most pixels (w * h) an image may have. Above it every metric and the guard return
 * FOCUS_EINVAL, because the 64-bit whole-number sums in focus.c are only shown to fit up to
 * here. 2^21 = 2,097,152 pixels, about 4 frames' worth (a frame is 519,168). With N <= 2^21
 * pixels, the largest whole-number sum of each user (focus.c notes each one) is:
 *   normalised variance: N * S2  <= 2^21 * 2^21 * 255^2  = about 2.9e17, and
 *                        S1^2    <= (255 * 2^21)^2       = about 2.9e17;
 *   Tenengrad:           sum     <= 2 * 1020^2 * 2^21    = about 4.4e12;
 *   Laplacian:           sum L^2 <= 1020^2 * 2^21        = about 2.2e12;
 *   Brenner:             sum     <= 255^2 * 2^21         = about 1.4e11;
 *   the guard:           sum     <= 255 * 2^21           = about 5.3e8.
 * The tightest is normalised variance's, about 64 times below 2^64 - 1 (about 1.8e19). Its bound
 * grows with N^2, so it would reach 2^64 near N = 2^32 / 255, about 2^24 pixels; the limit is
 * kept at 2^21 (task 16), well inside that. It is not raised without redoing these bounds.
 */
#define FOCUS_MAX_PIXELS (UINT64_C(1) << 21)

/* The most frames one sweep may pass to focus_fit(). A 4 um sweep at 10 um/s and 30 frames a
 * second is about 12 frames; an EDGE retry widens it to about 24. */
#define FOCUS_MAX_FRAMES 512

/* Return codes. */
#define FOCUS_OK       0
#define FOCUS_EINVAL (-1) /* NULL pointer, image too small or over FOCUS_MAX_PIXELS, n out of
                             range, a bad parameter */

/* The four metrics in this library (JPEG size, measurement 6's fifth, is host-only). */
enum focus_metric {
    FOCUS_BRENNER = 0,
    FOCUS_TENENGRAD,
    FOCUS_LAPLACIAN,   /* OpenFlexure's Laplacian: squared and averaged, no mean subtracted */
    FOCUS_NORMVAR,     /* normalised variance */
    FOCUS_N_METRICS
};

/* The result of a sweep. */
enum focus_status {
    FOCUS_STATUS_OK = 0,
    FOCUS_STATUS_EDGE,        /* the peak is at or past the sweep's ends, or the curve is too flat */
    FOCUS_STATUS_LOW_SIGNAL   /* too many frames rejected as dark, or too few left to fit */
};

/* Why a sweep got its status, for logs and tests. */
enum focus_reason {
    FOCUS_REASON_NONE = 0,       /* status OK */
    FOCUS_REASON_TOO_DARK,       /* LOW_SIGNAL: more than max_rejected_fraction frames rejected */
    FOCUS_REASON_TOO_FEW,        /* LOW_SIGNAL: fewer than 3 frames passed the guard */
    FOCUS_REASON_FLAT,           /* EDGE: highest and lowest score too close (min_rel_range) */
    FOCUS_REASON_BEST_AT_END,    /* EDGE: the highest score is on the first or last frame */
    FOCUS_REASON_NOT_DOWN,       /* EDGE: the fitted parabola does not open downwards */
    FOCUS_REASON_PEAK_OUTSIDE    /* EDGE: the parabola's top lies outside the frames' z range */
};

/*
 * Every parameter of the library, in one place. focus_params_default() fills in the defaults
 * below. The thresholds are not taken from any source; each is marked ASSUMPTION.
 */
struct focus_params {
    /* The metric the sweep scores with. Default FOCUS_BRENNER (plan, "Measurements"). */
    enum focus_metric metric;

    /* Dark-frame guard. A frame is rejected if its mean grey level is below dark_mean_min, or
     * if its brightest pixels are below bright_level_min. "Its brightest pixels" means the
     * grey level reached by the brightest bright_fraction of the frame's pixels (counted down
     * from 255), so one stuck bright pixel cannot make a black frame look lit. */
    double dark_mean_min;      /* Default 20 grey levels (of 0..255).            ASSUMPTION */
    int    bright_level_min;   /* Default 50 grey levels.                         ASSUMPTION */
    double bright_fraction;    /* Default 0.01 (the brightest 1 % of pixels).     ASSUMPTION */

    /* LOW_SIGNAL when more than this fraction of the sweep's frames are rejected. */
    double max_rejected_fraction;   /* Default 0.25.                              ASSUMPTION */

    /* Peak fit. A frame is in the fit if its score is at least
     *     lowest + fit_fraction * (highest - lowest)
     * where lowest and highest are over the frames the guard accepted. */
    double fit_fraction;            /* Default 0.75.                              ASSUMPTION
                                     * Chosen from measurement 1's synthetic sweeps: with 0.5,
                                     * normalised variance ended over 1 frame off on one sweep;
                                     * see agents/handoff/06.md. */

    /* EDGE ("too flat to fit") when (highest - lowest) <= min_rel_range * |highest|. */
    double min_rel_range;           /* Default 0.05.                              ASSUMPTION */
};

void focus_params_default(struct focus_params *p);

/* Checks every field of p: a known metric, fractions within their ranges, finite numbers. */
int focus_params_check(const struct focus_params *p);

/*
 * Metrics. Each writes its score to *out and returns FOCUS_OK, or returns FOCUS_EINVAL (and
 * leaves *out alone) if a pointer is NULL, the image is smaller than the metric needs, or it
 * has more than FOCUS_MAX_PIXELS pixels.
 * The formula and source of each are in focus.c.
 */
int focus_brenner(const uint8_t *img, int w, int h, double *out);    /* needs w >= 3, h >= 1 */
int focus_tenengrad(const uint8_t *img, int w, int h, double *out);  /* needs w >= 3, h >= 3 */
int focus_laplacian(const uint8_t *img, int w, int h, double *out);  /* needs w >= 3, h >= 3 */
int focus_normvar(const uint8_t *img, int w, int h, double *out);    /* needs w >= 1, h >= 1 */

/* The metric chosen by m, or FOCUS_EINVAL for an unknown m. */
int focus_score(enum focus_metric m, const uint8_t *img, int w, int h, double *out);

/* The metric's short name, used in CSVs ("brenner", "tenengrad", "laplacian", "normvar"), or
 * NULL for an unknown m. */
const char *focus_metric_name(enum focus_metric m);

/* What the guard measured on one frame. */
struct focus_guard_info {
    double mean;          /* mean grey level */
    int    bright_level;  /* grey level reached by the brightest bright_fraction of pixels */
    int    accepted;      /* 1 if the frame passed the guard, 0 if it was rejected */
};

/* Runs the dark-frame guard on one frame. Needs w >= 1, h >= 1, w * h <= FOCUS_MAX_PIXELS. */
int focus_guard(const struct focus_params *p, const uint8_t *img, int w, int h,
                struct focus_guard_info *out);

/* The answer for one sweep. */
struct focus_result {
    enum focus_status status;
    enum focus_reason reason;
    int    n_frames;     /* frames passed in */
    int    n_rejected;   /* frames the guard rejected */
    int    n_fit;        /* frames in the parabola fit (0 if no fit was made) */
    int    best;         /* index (as passed in) of the highest-scoring accepted frame, or -1 */
    double threshold;    /* the fit threshold on the score, or 0 if not reached */
    double a, b, c;      /* score = a*u^2 + b*u + c with u = z - z_ref; 0 if no fit */
    double z_ref;        /* mean z of the fit frames (the fit is done about it for accuracy) */
    double peak_z;       /* the parabola's top, z_ref - b/(2a); only meaningful when OK */
};

/*
 * Fits the peak of one sweep.
 *   z[i]        the z of frame i (um), any order; z values should be distinct
 *   score[i]    its metric score
 *   accepted[i] 1 if the guard accepted it, 0 if not (a rejected frame's z and score are
 *               ignored)
 *   n           number of frames, 0 .. FOCUS_MAX_FRAMES
 *   in_fit      if not NULL, n bytes: set to 1 for each frame used in the parabola fit, else 0
 * The status rules are in focus.c, above focus_fit().
 */
int focus_fit(const struct focus_params *p, const double *z, const double *score,
              const uint8_t *accepted, int n, uint8_t *in_fit, struct focus_result *out);

/* "ok", "edge", "low_signal", or NULL for an unknown value. */
const char *focus_status_name(enum focus_status s);

/* "none", "too_dark", "too_few", "flat", "best_at_end", "not_down", "peak_outside", or NULL. */
const char *focus_reason_name(enum focus_reason r);

#endif /* CLEARSWEEP_FOCUS_H */
