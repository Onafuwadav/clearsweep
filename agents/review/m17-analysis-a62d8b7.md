Verdict: FIX FIRST

## Done when
- `make test` passes with 0 warnings and runs `tools/test_analyse.py`: **Met.** The C tests report 0 failed. The Python run says "Ran 125 tests … OK" with no warnings. Test discovery picks up `tools/test_*.py`, so the new file runs.
- Every statistic in rows 2 to 5 has a test with a hand-worked value in a comment: **Met.** `TestM2`, `TestM3`, `TestM4` and `TestM5` each have a `test_statistics` with the working in comments, and I checked several of them by hand. But the peak-error and final-focus-error values are worked against the wrong reference (see the High finding).
- Each claim rule has a MET test, a NOT MET test and refuses fewer than 3 repeats: **Met.** `TestClaims` covers m2, m3, both m4 comparisons and m5.
- `make analysis-test` writes `build/analysis/tables.md`, and a test shows a failed check stops the tool and writes nothing: **Met.** `test_failed_check_writes_nothing` passes, and the output folder does not exist afterwards.
- `tables.md` starts with the git commit and lists its input files: **Met.** Line 1 is `git_commit: …`, and there are 204 `input:` lines for 204 input files.
- `grep -rn "results/" tools/analyse.py` shows no path that writes under `results/`: **Met.** The grep prints nothing.

## Findings

**[High] tools/analyse.py:193–246, 820–822, 1076–1077: the code follows the old reference-focus rule, not the current task**
- **What is wrong:** The trusted task says to read the reference focus from `--reference FILE`, with the default `results/reference-focus.csv` written by task 19. If that file is missing, the tool should skip peak and final focus errors with a clear message. Instead, the code has no `--reference` option. It works out the reference itself, as the sharpest plane by Brenner on the frames. That was the old wording of the task. Commit 44ee828 on `main` changed it at 15:41, about a minute before the Builder's first commit (15:42). The handoff's "Questions for David" still asks about a "sub-plane reference", which is the deleted "David decides" item. That confirms the Builder worked from the stale task.
- **Why it matters:** `docs/notes/decisions.md`, "Reference focus", says:
  - zea/8 and USAF/11 use David's by-eye pick.
  - Blood tiles use the median of the four C metrics' sharpest planes, rounded to the nearest plane.
  - "Neither depends on the loop's own metric."

  Brenner is the loop's default metric, so the code breaks the rule meant to stop the reference from favouring the loop. Every peak error (m3, m4) and final focus error (m2) in the tables would be measured against the wrong reference. A missing frames folder also stops the whole analysis, where the task says to skip only the error statistics. The tests check the Brenner reference (`TestReference`, `REF`) instead of using a made-up reference file, as the task asks.
- **Fix:**
  - Add `--reference FILE` (default `results/reference-focus.csv`) and read the reference per tile from it. Drop the Brenner reference computation.
  - If the file is missing, skip the m2 final-error statistics and the m3/m4 peak-error statistics, and put a clear line in `tables.md`. Keep the line saying the reference is limited by plane spacing.
  - Add tests that use a made-up reference CSV, including one where the file is missing.
  - Update `tools/README.md` and the handoff to match.

**[Medium] tools/analyse.py:449–479: m4 neither drops nor flags sweeps that contain an out-of-stack scored frame**
- **What is wrong:** The plan's "`camd` never tells `focusd`…" bullet says the analysis must "drop or flag any scored sweep that contains such a frame". m2 and m3 drop those sweeps and count them. m4 keeps their frames in z error, shift, remainder and peak error, with no count and no flag. Its table has no "dropped / flagged" column.
- **Why it matters:** m4 is the zea accuracy comparison. A peak fitted partly on frames that show the nearest edge plane gives a peak error nobody can see is suspect.
- **Fix:** Count those sweeps per repeat in m4 (a `sweeps_out_of_stack` statistic and table column). Either leave them out of the peak error, or mark the peak error as flagged. Add a test case.

**[Low] tools/analyse.py:404–407: m3 drops out-of-stack sweeps from the wait statistics as well**
- **What is wrong:** A sweep with an out-of-stack frame loses all of its capture waits, missed counts and pings, not just its peak error.
- **Why it matters:** The p95 wait is the headline claim (m3). The time `focusd` waits does not depend on which image was shown, so removing captures shrinks the sample for no reason, and it can remove different numbers of captures in the inheritance-on and inheritance-off conditions. The plan allows "flag" here.
- **Fix:** In m3, keep every sweep for wait, missed frames and pings. Drop or flag only its peak error.

**[Low] tools/analyse.py:703–720: the "moderate" timing setting is guessed from the data, not taken from the decided values**
- **What is wrong:** The decisions fix the timing settings as none 0/0/0, moderate 10/±2/10 and large 30/±5/30. The code guesses "moderate" as the smaller of whatever two non-zero settings it finds. If the input holds only the none and moderate runs (for example, after a partial night), both m4 claims are REFUSED. The tests use invented values (5/2/1 and 20/8/4), not the decided ones.
- **Why it matters:** The claim rule is tied to one named setting. Guessing that setting makes the claim depend on which other files happen to be in the folder.
- **Fix:** Pick moderate by the decided values, or by a config label written by task 14. Or keep the guess, but refuse with a clear message if the guessed values differ from the decided ones. Use the decided values in the tests.

**[Low] tools/analyse.py:67: the data path is hard-coded**
- **What is wrong:** `DEFAULT_FRAMES` holds the absolute path `/home/david-onafuwa/clearsweep-data/frames`.
- **Why it matters:** This goes away with the High fix, since the reference will come from a file. If any frames path stays, it should come from the Makefile variable only.
- **Fix:** Remove it, or take the folder from `FRAMES` in the Makefile.

## Test run
- `make`: exit 0. All C sources and tests built with `-Wall -Wextra -Werror`, no warnings.
- `make test`: exit 0.
  - C tests: test_config 128 passed, test_focus 4456 passed, test_motion 163 passed, test_smoke 2 passed, test_stamp 119 passed, 0 failed in each.
  - `check_results.py` on the stamp output: 8 files checked, 0 problems.
  - Python: "Ran 125 tests in 15.247s", OK.
- `make analysis-test`: exit 0. It printed `m2: MET`, `m3: MET`, `m4: MET`, `m4: MET`, `m5: MET` and wrote `build/analysis/tables.md`.
  - Line 1 is `git_commit: a62d8b7…-dirty`. The `-dirty` comes from the overseer's untracked `.review-input/` folder.
  - There are 204 `input:` lines, matching the WARNING line's count of 204 TEST DATA files.
- `grep -rn "results/" tools/analyse.py`: no output.
- Protected paths: only `agents/handoff/17.md` changed, which is allowed.
