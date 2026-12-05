# 16: focus metric set to match the decision          (branch: m16-metric-set)

## Needs
m15 merged.

## Goal
Make `lib/focus` hold the four C metrics David chose: Brenner, Tenengrad, normalised variance and
OpenFlexure's Laplacian. Variance of the Laplacian becomes OpenFlexure's form and Vollath F4 is
removed. Measurement 1 is rerun so `results/m1-metrics.csv` matches the new set.

## Read first
- docs/notes/decisions.md: "The focus metrics" (the new Settled entry)
- docs/notes/stop-and-go.md: "A. The Laplacian stop-and-go autofocus" (the formula, from the
  paper's p. 5, eq. 1)
- docs/plan.md: "Measurements" (the focus-metric paragraph, rows 1 and 6)
- CLAUDE.md rule 8

## Build
- `lib/focus/focus.h` and `focus.c`:
  - Replace `focus_varlap` / `FOCUS_VARLAP` / `"varlap"` with `focus_laplacian` /
    `FOCUS_LAPLACIAN` / `"laplacian"`: the 4-neighbour Laplacian (kernel 0 1 0 / 1 −4 1 / 0 1 0)
    at every pixel that has all 4 neighbours, squared, then averaged over those pixels. No
    subtraction of the mean. Source: J. Knapper et al., arXiv 2109.06842, p. 5, eq. 1, via
    `docs/notes/stop-and-go.md`. The comment says that the paper does not state how edge pixels
    are handled, so using only the inner pixels is an ASSUMPTION.
  - Remove `focus_vollath4`, `FOCUS_VOLLATH4`, `"vollath4"` and their tests and source comment.
  - Update every comment that says "five metrics" to say four, and say that JPEG size, the fifth
    metric in measurement 6, is computed on the host and is not in this library.
  - `FOCUS_MAX_PIXELS`: its comment works the bound out from the variance of the Laplacian.
    Redo the working for the sums that remain and keep the value at 2^21 unless the new working
    shows it must change.
- `tests/test_focus.c`: a hand-worked test of `focus_laplacian` on a tiny image (worked out in a
  comment, not copied from output), replacing the variance-of-the-Laplacian one. Measurement 1
  runs over the four metrics.
- `results/m1-metrics.csv`: rewritten by the test program (`make test` with the CSV option, as in
  m06), never by hand.

## Rules for this task
- No parameter in `struct focus_params` changes. In particular `fit_fraction` stays 0.75.
- No protected file changes on the branch apart from `agents/handoff/16.md`.

## David decides
- If `focus_laplacian` misses the "within 1 frame on every sweep" rule, stop and report the
  sweep, the frames off and the scores. Do not retune any parameter.

## Done when
- [ ] `grep -rn -i "vollath\|varlap" lib tests` prints nothing.
- [ ] `focus_metric_name` returns "brenner", "tenengrad", "laplacian" and "normvar", and
      `FOCUS_N_METRICS` is 4.
- [ ] The `focus_laplacian` comment gives the kernel, "squared and averaged", the source with page
      and equation, and the edge-pixel ASSUMPTION.
- [ ] Every metric is within 1 frame of the known best on every one of the 20 sweeps, and no
      repeated-plane sweep is wrongly called EDGE.
- [ ] `results/m1-metrics.csv` has rows for exactly the four metrics, starts with the git commit,
      and was written by the test.
- [ ] `make m1-check` prints "m1-check: rerun matches results/m1-metrics.csv".
- [ ] `make test` passes with 0 warnings.
