# Flow C: the stop-and-go method in Knapper et al.

Source paper: J. Knapper, J. T. Collins, J. Stirling, S. McDermott, W. Wadsworth, R. Bowman,
"Fast, high-precision autofocus on a motorised microscope: Automating blood sample imaging on
the OpenFlexure Microscope", Journal of Microscopy 285 (2022) 29–39, published online 2021,
doi:[10.1111/jmi.13064](https://doi.org/10.1111/jmi.13064).

**Version read:** the arXiv preprint, [arXiv:2109.06842v2](https://arxiv.org/abs/2109.06842v2)
(15 Sep 2021, 14 pages). Europe PMC lists the journal version as not open access, and it was not
read. Page and section numbers below are the arXiv v2 ones. The journal text may differ.

Anything the paper does not say is marked **not stated; assumed: ...**.

## The paper has two stop-and-go procedures

The paper never uses the words "stop-and-go". Two procedures in it move, stop, capture one
image and score it, then move again:

- **A. The Laplacian autofocus** (Section 3, "Measuring sharpness", p. 5). This is the paper's
  only stop-and-go *autofocus*, and the one it compares with the sweep ("fast") autofocus.
- **B. The smart stack's z-stack** (Section 4, "Hardware positioning", pp. 7–11, and Section 5,
  p. 11). This steps through a stack after a sweep has already found focus. It is not an
  autofocus on its own.

Procedure A is the closer match to ClearSweep's Flow C ("for each z step ... capture one frame
and score it", `docs/plan.md`). Which one Flow C follows is listed as a question in the handoff.

## A. The Laplacian stop-and-go autofocus (Section 3, p. 5)

What the paper says:

- "The microscope captured a z-stack of 7 images equally spaced throughout the range to be
  searched." **Step count: 7 images.**
- "The Laplacian sharpness of each image was assessed, and the objective returned to the position
  of greatest sharpness." **Peak: the single image with the highest score. No curve fit is
  mentioned.**
- Score (p. 5, eq. 1): the image is converted to grey and convolved with the 3 × 3 Laplacian
  kernel (0 1 0 / 1 −4 1 / 0 1 0). The result is squared and averaged over the image.
- Timing reported: 10 trials on an ipomoea root sample took on average 14.9 s with a standard
  deviation of 1.0 s (p. 5). The sweep (JPEG-size) autofocus took on average 4.1 s with a standard
  deviation of 0.4 s over 10 trials on the same sample (p. 6).

What it does not say:

- **Range searched: not stated** for this procedure. The paper gives "typically 100 µm" only for
  the sweep autofocus (p. 5). **Assumed: the same 100 µm**, so 7 images give 6 gaps of about
  16.7 µm. This is a guess.
- **Step size: not stated.** Assumed: range ÷ 6, which follows from "equally spaced" and the
  assumed range above.
- **Where the range sits: not stated.** Assumed: centred on the current z, as OpenFlexure's sweep
  autofocus is by default (see `flowb-method.md`). A guess.
- **Settle time: not stated.** Assumed: the same settle time as the OpenFlexure code of that
  period (see "Settle time" below). A guess.
- **Direction and backlash handling: not stated** for this procedure. Assumed: bottom to top,
  with the move back to the best image made from below, as in the sweep autofocus. A guess.
- **Image resolution for scoring: not stated** for this trial. The paper finds the Laplacian
  works on down-sampled 832 × 624 images and fails on full resolution (pp. 4, 6). Assumed:
  down-sampled.
- **Objective: not stated** for the ipomoea trial.

## B. The smart stack's stop-and-go z-stack (Sections 4–5)

What the paper says:

- It runs after a sweep: first an "initial sweep" over "a range of 150 µm" centred on the height
  of the previous stack (p. 8), then "a second, shorter curve" from below, whose shift against the
  first estimates backlash ("lag") (p. 8). Then an intentionally undershot move to the start of
  the stack (p. 8).
- **Step count: 9 images. Step size: dz = 0.5 µm** (p. 11, and the Figure 8 caption, p. 12).
- Each image's JPEG size is checked against the peak of the initial sweep. If high enough, a
  **fourth-order Chebyshev polynomial** is fitted to the stack's sharpnesses (p. 8).
- **How the peak is picked** (pp. 8 and 11): the fit is accepted if it has a single turning point
  near the focus, the sharpness rises on the way in and falls on the way out, and the peak lies
  near the middle of the stack. Then "the image closest to the peak of the fitted polynomial is
  marked as the focused image".
- If the peak is lower than the bottom of the stack, the procedure restarts. If the peak is
  unclear or above the centre image, the stage steps up once more and the lowest image is
  dropped, so the stack slides upward. A "break height" far above the predicted peak stops it
  (pp. 8 and 11).
- Moves are only ever upward during the stack, "eliminating the effect of backlash" (p. 8).
- Backlash measured: 6.9 ± 1.0 µm in z (p. 7). z step: 50 ± 2 nm per half-step (p. 7).

What it does not say:

- **Settle time: not stated.**
- **Restart distance, break height and the closeness thresholds: not stated** as numbers.

### The authors' own code for B, read for parameters only

The paper cites the code as reference [18], <https://gitlab.com/jaknapper/smart-stack>. Read at
commit `66e73520884484408e00ae308ca050064d9a4948` (2022-06-13). The repository has no licence
file. Nothing from it is copied here; only these settings are reported.

| Setting | Value in the code | Where |
| --- | --- | --- |
| Settle time before each capture | 1.5 s default for the scan action; 0.5 s default in the stack helper itself | `smart_stack/ofm_extension.py` line 247; `smart_stack/decisions_pi.py` line 235 |
| Initial sweep range | 3000 steps | `smart_stack/ofm_extension.py` line 245 |
| Second, shorter sweep | 900 steps | `smart_stack/ofm_extension.py` line 239 |
| Backlash allowance | 100 steps | `smart_stack/ofm_extension.py` line 240 |
| Fit | fourth-order Chebyshev by default ("chevy"); a quadratic is an option | `smart_stack/ofm_extension.py` line 241; `smart_stack/decisions_pi.py` lines 150–211 |
| Peak must lie within | 1.5 × dz either side of the stack's centre image | `smart_stack/decisions_pi.py` lines 157, 201–203 |
| Break height | the first sweep's peak plus (number of images + 15) × dz, less the lag | `smart_stack/decisions_pi.py` line 420 |

## Settle time

- The paper: not stated, for either procedure.
- The smart-stack code of 2022: 1.5 s by default (table above).
- OpenFlexure v3 today: 0.05 s between a move and a capture by default (`autofocus.py` lines
  72–73 at tag `v3.0.0-beta1`, see `flowb-method.md` for the repository and commit). This is the
  v3 stack code, not the paper.
- **Assumed for Flow C: none chosen here.** These three values are the sourced candidates; the choice is
  decided separately.

## Bridge to the dataset (facts only)

- The blood tiles in the dataset are 9 planes, 10 steps apart (`docs/plan.md`, "Data"), which is
  9 images at 0.5 µm with 0.05 µm per step: the smart stack's output size.
- Each tile's `data.json` holds, under `stack_0`, the keys `c_heights`, `c_sizes`, `a_heights`,
  `a_sizes`, `heights`, `sharpness`, `lag` and `result`, and under `overall` an `image_index`. These match the smart-stack code's
  calibration sweep, approach sweep, stack, lag and result (`smart_stack/decisions_pi.py` lines
  364–434). Checked by reading one tile's `data.json` (`tile_example/-1000_-1000/data.json`)
  inside `tile_example.zip`.
