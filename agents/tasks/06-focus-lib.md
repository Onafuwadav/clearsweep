# 06: focus library and measurement 1          (branch: m06-focus-lib)

## Needs
Nothing.

## Goal
`lib/focus/` holds everything that turns a list of (z, frame) pairs into a focus answer: five
sharpness metrics, the dark-frame guard and the peak fit. Plain C with no QNX calls, tested on
the host. Its tests are measurement 1.

## Read first
- docs/plan.md: "Flow A" (steps 6 and 7), "Other faults" (the dark-frame and EDGE rows),
  "Measurements" (the focus-metric paragraph and row 1), "Peak error on blood tiles is limited
  by the plane spacing"

## Build
- `lib/focus/focus.h`, `focus.c`:
  - Five metrics on an 8-bit grey 832 × 624 frame: Brenner (the one the loop uses), plus
    Tenengrad (Sobel gradient), variance of the Laplacian, normalised variance and Vollath F4.
    Each documented with its formula and a source.
  - Dark-frame guard: reject a frame whose mean grey level is below a threshold, or whose
    brightest pixels are below a grey-level threshold (both parameters, marked ASSUMPTION).
    Report how many frames were rejected; LOW_SIGNAL when more than a set fraction are.
  - Peak fit: least-squares parabola through every frame whose score is above a threshold, a
    set fraction of the way from the sweep's lowest score to its highest (parameter, marked
    ASSUMPTION). Status OK, EDGE (best frame is the first or last, or the parabola does not
    open downwards, or the curve is too flat to fit) or LOW_SIGNAL.
- `tests/test_focus.c`: measurement 1. 20 synthetic sweeps with a known best frame, made in
  the test by blurring one synthetic sharp pattern by an amount that grows with distance from
  the best plane. Half the sweeps repeat each plane over 1 to 2 frames, as a sweep across a
  blood tile does. Plus hand-worked tests for each metric on tiny images, the guard, and EDGE.
- Measurement 1's result goes to `results/m1-metrics.csv` (one row per sweep and metric:
  frames off from the known best), written by the test program, stamped with the git commit.

## Rules for this task
- All parameters live in one struct with documented defaults.
- The synthetic sweeps are labelled synthetic in the CSV and in comments.

## David decides
- Whether these five metrics match the handover's metric table. Do not wait for the answer:
  build these five and put the question in the handoff.

## Done when
- [ ] Every metric is within 1 frame of the known best on every one of the 20 sweeps.
- [ ] No repeated-plane sweep is wrongly called EDGE.
- [ ] Hand-worked metric values on tiny images are worked out in comments, not copied from output.
- [ ] `results/m1-metrics.csv` exists, starts with the git commit, and was written by the test.
- [ ] `make test` passes with 0 warnings.
