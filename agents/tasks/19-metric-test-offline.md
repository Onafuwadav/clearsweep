# 19: measurement 6, offline half (five-metric test)          (branch: m19-metric-test-offline)

## Needs
m16 merged. Host only; never uses the QNX guest. The final result also needs David's by-eye
picks (see Build), but the task does not wait for them.

## Goal
The offline half of measurement 6: score every plane of about 20 real stacks with the five
metrics and compare each metric against David's by-eye sharpest plane on Sun et al.'s criteria.
It then applies the rule in `docs/notes/decisions.md` ("The loop's metric is chosen by the
offline test") to say which metric the loop uses. It also checks the dark-frame guard and the
peak fit on real frames, and writes the reference focus table that task 17 reads. All of this
is done before `focusd` (task 12) is built. The QNX half (ms per frame on QNX, then the top two
inside the sweep) is a later task.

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
  - **Host timing:** median ms per frame for each C metric through `libfocus.so`, over at least
    1,000 frames, with the CPU model in the output. It is labelled "host timing, not QNX".
  - **The rule:** applies the three tests from `decisions.md` and prints, for each C metric,
    each test's numbers and PASS or FAIL, then "Loop metric by the rule: <name>". It writes this
    to `m6-rule.md`. It never edits `decisions.md`; David records the result there.
  - **Dark-frame guard on real frames:** with `focus_params` defaults, it counts how many planes
    of every stack in `index.txt` (all 100 blood tiles, zea and USAF) the guard rejects, and
    lists every rejected plane with its mean and brightest-1 % level. It is written to
    `m6-guard.csv`.
  - **Peak fit on real stacks:** with `focus_params` defaults and each C metric, it runs
    `focus_fit` over each of the 20 stacks' planes in z order and reports the status (OK, EDGE
    or LOW_SIGNAL) and the fitted peak against the by-eye pick, in planes. It is written to
    `m6-fit.csv`.
  - **Reference focus table:** `reference-focus.csv`, in the layout `tools/analyse.py` (task 17)
    reads: a `# git_commit:` header line, then the columns `stack, tile_x, tile_y, z_um, rule`.
    One row per stack in `index.txt`, with
    the rule from `decisions.md` ("Reference focus"): the by-eye pick for zea/8 and USAF/11, and
    the four-metric consensus for every blood tile. Each row says which rule it used.
  - It refuses to run, and writes nothing, if the picks file is missing, has fewer than 20
    stacks, or names a z that is not a plane of that stack.
- **`Makefile`:**
  - `make m6-offline FRAMES=<dir>` writes to `build/m6/`.
  - `make m6-results FRAMES=<dir>` writes `results/m6-offline.csv`, `.md`, `m6-rule.md`,
    `m6-guard.csv`, `m6-fit.csv` and `results/reference-focus.csv`, only if every check passed
    (rule 8).
  - `make m6-check FRAMES=<dir>` reruns into `build/m6/` and compares with the committed
    results, ignoring the `git_commit` line, like `make m1-check`.
- **`tools/test_m6.py`:** tests on tiny made-up stacks (labelled test data) with a known
  sharpest plane and hand-worked criteria. It covers:
  - each criterion;
  - the picks-file refusals;
  - that the sheets contain no scores;
  - that `libfocus.so` gives the same score as `tests/test_focus.c`'s hand-worked images.

## Rules for this task
- Its files under `results/` are host results with no QEMU facts to stamp, so they go on
  `tools/check_results.py`'s exempt list, as `results/m1-metrics.csv` did (approved in
  `docs/notes/decisions.md`). Each still starts with the git commit.
- Real-data results are written only through `make m6-results`, after David's picks file
  exists. The Builder does not write a picks file or guess picks.
- No protected file changes apart from `agents/handoff/19.md`.

## David decides
- If the guard rejects any real plane that is not near-black, or the fit gives EDGE or
  LOW_SIGNAL on a real stack whose by-eye pick is not at an end: report it with the numbers.
  Do not change any `focus_params` default; David decides before task 12.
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
- [ ] The rule, guard, fit and reference-focus code each have a test on made-up data with a
      hand-worked answer, including a rule case where a metric passes 2 of 3 tests (Brenner stays).
- [ ] Nothing under `results/` changes on the branch unless David's picks file was committed
      first.
