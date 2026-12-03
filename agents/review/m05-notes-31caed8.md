Verdict: ACCEPT

## Done when
- **The three notes exist and every number in them has a source or is marked as a guess: Met.** `docs/notes/flowb-method.md`, `docs/notes/stop-and-go.md` and `docs/notes/camera-and-stage.md` all exist. I read every number in them. Each one cites a file and line, a paper page or section, a commit, or a notebook cell, or it is labelled guess, inference, assumption or "arithmetic on sourced values". The worked arithmetic is right: 1,000,000 ÷ 1000 µs = 1000 steps/s = 50 µm/s; 1000 ÷ 0.1 s = 10,000 steps/s² = 500 µm/s²; 1 ÷ 21.19 ≈ 47 ms; 100 ÷ 6 ≈ 16.7 µm; 2000 × 0.05 = 100 µm. I could not check the numbers against the sources themselves (see Test run).
- **`flowb-method.md` contains no code copied from OpenFlexure: Met (by reading the note).** The note is prose only. It has no code blocks, and the only things in backticks are file paths, commit IDs and the setting name "centre". I could not rerun the Builder's 6-word comparison against the source, because the cloned repositories live in the Builder's scratch folder, not in the repo. I also chose not to open the GPL `autofocus.py` myself, so that the plan's "read once" rule (item 36) stays true.
- **The handoff lists each value that differs from the plan (T, µm per step, sweep range): Met.** The table in `agents/handoff/05.md` covers T, µm per step and sweep range, plus acceleration, speed, backlash and stream size. Every question it raises now has an answer in `decisions.md` (m05 entries), and the trusted plan already matches the notes. For example, plan line 161 uses the 0.05 s settle time and line 279 uses v3's 2000-step default.

## Findings
- **[Low] docs/notes/camera-and-stage.md:314, the section heading lists the wrong notebook cells**
  - **What is wrong:** the heading "How it was worked out (cells 0, 4, 6–9)" leaves out cell 3. Step 3 just below cites cell 3, for "first 5 frames of each sweep dropped".
  - **Why it matters:** only for tracing the source. Someone checking the notebook from the heading alone would skip cell 3. The numbers are not affected.
  - **Fix:** change the heading to "cells 0, 3, 4, 6–9".

Nothing else wrong:
- **Scope:** the branch adds only files under `docs/notes/` plus the Builder's own `agents/handoff/05.md`, both allowed. `include/`, `CLAUDE.md`, `.claude/` and the plan are untouched.
- **No code:** the branch adds no code, so the C and z-leak checks don't apply.
- **Hard rule 2 (no hand-typed numbers in docs):** the notes do contain numbers typed from their sources. The task asks for exactly that ("every number has a source"), so this does not break rule 2. They describe sources, not results.

## Test run
- **`make`:** succeeded. It compiled `motion.c`, `test_motion` and `test_smoke` with `-Wall -Wextra -Werror`, with no warnings.
- **`make test`:** passed.
  - `tests/test_motion.c`: 163 passed, 0 failed
  - `tests/test_smoke.c`: 2 passed, 0 failed
  - Python: "Ran 31 tests … OK"
  - These are the same counts the handoff gives.
- **Not checked, because of permissions:**
  - **The paper:** fetching arXiv:2109.06842v2 was refused. Its quotes and figures are not checked against the paper: 7 images, 14.9 ± 1.0 s, 4.1 ± 0.4 s, 50 ± 2 nm, 6.9 ± 1.0 µm, dz 0.5 µm, 150 µm, and "typically 100 µm".
  - **The dataset:** two read-only commands against `raw/tile_example.zip` needed approval I don't have, so the zip entry dates and the `data.json` keys the notes give are not checked. I wrote nothing to the data folder.
  - **The GitLab and GitHub sources:** the line-cited facts from OpenFlexure, the firmware, pysangaboard, the z-step notebook and the smart-stack repository are taken as cited, not checked against those repositories.
