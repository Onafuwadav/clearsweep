# 19: measurement 6, offline half (five-metric test)          (branch: m19-metric-test-offline)

## Needs
m16 merged. Host only; never uses the QNX guest. The final result also needs David's by-eye
picks (see Build), but the task does not wait for them.

## Goal
The offline half of measurement 6: score every plane of about 20 real stacks with the five
metrics and compare each metric against David's by-eye sharpest plane on Sun et al.'s criteria.
The QNX half (ms per frame on QNX, then the top two inside the sweep) is a later task. This
measurement is reported on its own and never changes the loop's metric (Brenner).

## Read first
- docs/plan.md: "Measurements" (the focus-metric paragraph and row 6), "Data: which stack does
  which job"
- docs/notes/decisions.md: "The focus metrics"
- docs/notes/dataset-layout.md; tools/convert.py's index format; tools/neighbour_check.py
  (reading `index.txt` and frames)
- lib/focus/focus.h
- CLAUDE.md rules 2, 3 and 8

## Build
- **The stacks:** zea/8, USAF/11, and 18 blood tiles picked with a fixed seed (the seed is
  written in every output). That makes 20 in all, listed in `build/m6/stacks.txt`.
- **`tools/m6_sheet.py`, for David's by-eye picks:**
  - For each of the 20 stacks it writes `build/m6/sheets/<stack>.html`: every plane as a PNG
    thumbnail plus a full-size link, labelled only with its plane number and z. **No metric
    score appears anywhere**, so the picks stay blind.
  - It also writes `build/m6/picks-template.csv` (stack, sharpest_plane_z_steps, notes).
  - Make target: `make m6-sheets FRAMES=<frames dir>`.
  - David fills in the template and commits it as `docs/notes/by-eye-picks.csv` himself.
- **`tools/m6_offline.py`, the comparison:**
  - The four C metrics come from the real library: `make` also builds `build/libfocus.so` from
    `lib/focus/focus.c` (with `-fPIC`), and Python calls `focus_score` through `ctypes`. Do not
    rewrite the metrics in Python.
  - JPEG size: Pillow encodes each grey frame as a JPEG at a fixed quality, held in memory, and
    the score is its size in bytes. The quality is OpenFlexure's stream quality if
    `docs/notes/` or OpenFlexure's public code states it (read only, never copied; cite the file
    and line). Otherwise it is marked ASSUMPTION. Label JPEG size in every output as "an
    approximation of OpenFlexure's colour hardware encoder; computed on grey frames".
  - Criteria: Sun et al. 2004's accuracy, range, number of false maxima, width at 50 % and noise
    level, each defined from the paper's own text (cite the section). Any definition that cannot
    be read from the paper is marked ASSUMPTION. Accuracy is measured against
    `docs/notes/by-eye-picks.csv`, in planes and in µm.
  - Synthetic robustness, labelled SYNTHETIC in every output, all with fixed seeds:
    - (a) every stack dimmed (one fixed factor);
    - (b) added Gaussian noise (one fixed sigma);
    - (c) one near-black frame (mean under the dark-frame guard's threshold) inserted into
      each stack, recording whether each metric picks it as sharpest.
    - Both factors are marked ASSUMPTION.
  - Output: `--out DIR` (default `build/m6/`): `m6-offline.csv` (one row per stack, metric and
    condition) and `m6-offline.md` (one summary table per criterion). Both start with the git
    commit, the seeds, the JPEG quality and the picks file's git hash.
  - It refuses to run, and writes nothing, if the picks file is missing, has fewer than 20
    stacks, or names a z that is not a plane of that stack.
- **`Makefile`:**
  - `make m6-offline FRAMES=<dir>` writes to `build/m6/`.
  - `make m6-results FRAMES=<dir>` writes `results/m6-offline.csv` and `.md`, only if every
    check passed (rule 8).
  - `make m6-check FRAMES=<dir>` reruns into `build/m6/` and compares with the committed
    results, ignoring the `git_commit` line, like `make m1-check`.
- **`tools/test_m6.py`:** tests on tiny made-up stacks (labelled test data) with a known
  sharpest plane and hand-worked criteria. It covers:
  - each criterion;
  - the picks-file refusals;
  - that the sheets contain no scores;
  - that `libfocus.so` gives the same score as `tests/test_focus.c`'s hand-worked images.

## Rules for this task
- Real-data results are written only through `make m6-results`, after David's picks file
  exists. The Builder does not write a picks file or guess picks.
- No protected file changes apart from `agents/handoff/19.md`.

## David decides
- The by-eye picks themselves (`docs/notes/by-eye-picks.csv`). If the file is not there when the
  rest is done, finish the task without real results; the handoff gives David the exact
  commands to run after committing his picks.

## Done when
- [ ] `make test` passes with 0 warnings, and it runs `tools/test_m6.py`.
- [ ] `make m6-sheets FRAMES=/home/david-onafuwa/clearsweep-data/frames` writes 20 sheets and
      the template, and `grep -il "score" build/m6/sheets/*.html` prints nothing.
- [ ] Each Sun et al. criterion has a test with a hand-worked value, and its definition in the
      code cites the paper's section or is marked ASSUMPTION.
- [ ] The JPEG-size label and quality source appear in every output.
- [ ] `m6_offline.py` refuses, and writes nothing, for a missing or incomplete picks file.
- [ ] Nothing under `results/` changes on the branch unless David's picks file was committed
      first.
