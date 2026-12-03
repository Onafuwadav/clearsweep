Verdict: ACCEPT

## Done when
- The three notes exist, and every number in them has a source or is marked as a guess: **Met.** All three files exist. Every number I checked has a file and line, a page or section, a notebook cell, or a plan section next to it. Numbers worked out from other numbers (50 µm/s, about 16.7 µm, 500 µm/s², 100 µm and 50 µm) are labelled as arithmetic, inference or guess. I did not fetch the external sources again (GitLab, arXiv, PyPI, Raspberry Pi docs), so the accuracy of each citation is **not re-verified**. Two of them agree with what I already know: Picamera2's video configuration asks for 33,333 µs frames by default, and the IMX219 full-resolution mode tops out at 21.19 fps.
- `flowb-method.md` contains no code copied from OpenFlexure: **Met.** The note has no code blocks and no code-like lines. It does quote one string from the code; see the second finding.
- The handoff lists each value that differs from the plan (T, µm per step, sweep range): **Met.** The handoff's table covers T (differs, and labelled as an inference), µm per step (agrees) and sweep range (the source differs from the plan's claim). It also adds acceleration, speed, backlash and stream size.

## Findings

**[Low] `agents/handoff/05.md:37-40`, the no-copy check could only catch whole copied lines**
- **What is wrong:** The Builder's check took each full line of the OpenFlexure files and searched for it in the note. A fragment copied from inside a longer line would never match, so "0 matches" says less than it seems to.
- **Why it matters:** Rule 1 and the plan's "written from scratch" defence rely on this check. As it stands, it proves only that no whole line was copied.
- **Fix:** Next time, search in the other direction: look for every run of about 6 or more words from the note in the source files. Or read the note line by line against `autofocus.py` lines 345–646.

**[Low] `docs/notes/flowb-method.md:330-331`, an error message from the GPL code is quoted word for word**
- **What is wrong:** "no images were captured during the move" sits in quotes, cited to `autofocus.py` lines 430–436. That presents it as text taken straight from the code.
- **Why it matters:** It is a short phrase, not program logic. But the task says "not even a line", and a later Builder writing Flow B from this note might reuse the phrase in ClearSweep's own error message.
- **Fix:** Reword it as a plain description, for example: "the action fails with an error saying no frames arrived during the move."

**[Low] `docs/notes/camera-and-stage.md:185-186, 194, 203-205, 248-249`, comments and help text from GPL code are quoted**
- **What is wrong:** This note quotes several pieces of text written inside the source files:
  - two help texts from pysangaboard: "The step time is ``1000000/max speed``…" and "Zero means the motor runs at full speed…";
  - one comment from the v3 server: "This does not yet check the board's speed";
  - the "170 nm" comment from the z-step notebook.
- **Why it matters:** These are short, credited quotations of explanatory text, not program logic, and the task's no-copy rule names only `flowb-method.md`. But pysangaboard and the v3 server are OpenFlexure code under the GPL licence. Rule 1 is easier to defend if no OpenFlexure text appears word for word anywhere in the project.
- **Fix:** Reword the two pysangaboard texts and the server comment in plain words and keep the citations. The "170 nm" quote can stay, because the note's point is that the comment itself is wrong.

**[Low] `docs/notes/camera-and-stage.md:125-127, 181-187, 201-202`, the motor board settings come from 2025 firmware, but the dataset was recorded around 2021**
- **What is wrong:** The default speed (1000 steps per second) and the default "ramp time" of 0 (no acceleration control) come from the firmware's `master` branch as of 2025-08-19. The note does not say whether the boards that recorded the dataset ran firmware with the same defaults.
- **Why it matters:** David is being asked to decide the speed and acceleration values from these numbers (questions 2 and 3). The handoff's side reading, "about 33 steps per frame fits 30 fps", also assumes this default speed.
- **Fix:** Add one line that marks "the same defaults in about 2021" as an assumption. If the firmware's change history is easy to reach, say whether these defaults changed between 2021 and 2025.

There are no High or Medium findings. The branch only adds files under `docs/notes/` plus its own `agents/handoff/05.md`, and the task allows both. Nothing else that is protected changed. The notes make no claim that would change the plan by themselves. Every disagreement with the plan is passed to David as a question, as the task says.

## Test run
- `make -C /home/david-onafuwa/Documents/clearsweep-review` built `motion.o`, `test_motion` and `test_smoke` with `-Wall -Wextra -Werror`. No warnings or errors were printed.
- `make -C /home/david-onafuwa/Documents/clearsweep-review test`:
  - `tests/test_motion.c: 163 passed, 0 failed`
  - `tests/test_smoke.c: 2 passed, 0 failed`
  - Python: `Ran 31 tests in 15.151s`, `OK`
  - This matches what the handoff reports.
- **Could not run:**
  - A read-only Python check of the keys in `tile_example/-1000_-1000/data.json`, read inside `tile_example.zip` without unpacking it. The command needed approval and was not approved. So the claim at `stop-and-go.md:535-539` is not independently checked. It does agree with the m02 entries in `decisions.md`.
  - `git rev-parse` / `git status` in the review folder, also not approved. I took the commit (b3f09cf) and the list of changed files from `.review-input/`.
