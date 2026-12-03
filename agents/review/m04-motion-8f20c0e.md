Verdict: ACCEPT

## Done when
- **Met.** Every listed test case exists, and each expected value is worked out by hand in a comment. The cases are a triangle move, a zero-length move, a time before the start and after the end, a reversal that takes up backlash, a take-up move followed by an upward sweep, step rounding, and a non-zero command delay. I redid several values myself and they match the formulas, not the code: trapezoid 0.125 / 5.5 / 9.875; triangle 1.96875 / 1.78125; reversal 3.1 + 6.9 = 10 and 2.1 + 6.9 = 9.0; take-up end at 9.0; with the delay, 9.955 at 2.12 s.
- **Met.** `make test` passes. The build uses `-Wall -Wextra -Werror`, so any warning would have stopped it, and it built cleanly.

## Findings

**[Medium] lib/motion/motion.c:241–248, drift is a fixed straight line with no random seed, but the plan expects seeded drift**
- **What is wrong:** True z drifts by exactly `drift_um_s × time since setup`. It is the same every run, and the parameter struct has no seed. The plan's "Repeats" paragraph (docs/plan.md, line 230) says each repeat uses its own random seed "for the jitter and for the stage's drift alike", and that the seed goes into every CSV header.
- **Why it matters:** The plan warns that if repeats share one seed, "3 repeats … would give almost the same numbers, and the no-overlap rule would pass whatever the real difference." With this drift, all 3 repeats of measurements 2–4 get identical drift. So drift cannot add the variation between repeats that the plan relies on. The task file only says "slow drift", and the sections it told the Builder to read do not mention a seed, so the task and the plan disagree here. CLAUDE.md says that decision is yours, not the Builder's or mine.
- **Fix:** David decides. One option is a `drift_seed` in `struct motion_params` that sets a random but repeatable drift rate or direction for each run, logged with the other parameters. The other is to change the plan's wording so drift is deterministic. Either way, settle it before `staged` is built on this library.

**[Low] Makefile, a header change does not trigger a rebuild**
- **What is wrong:** The objects and tests do not list `lib/*/*.h` as files they depend on. If someone edits `motion.h` and runs `make`, it says "Nothing to be done" and old binaries keep running. The Builder reported this, and the Makefile is not changed on this branch, so it predates this work.
- **Why it matters:** After a header edit, `make test` could pass against stale code, so a green test run would mean less than it should.
- **Fix:** In a later task that is allowed to touch the Makefile, add `-MMD -MP` to the compile flags and `-include` the generated `.d` files.

Nothing else is wrong:
- **Overflow checks:** Every time calculation that could overflow is checked: start plus duration, t minus command delay, and t minus setup time. Very long or invalid moves are rejected, including the "not a number" case.
- **Command delay:** It shifts only the true motion. The plan handed to the controller still starts at the command time, as the plan says.
- **Backlash:** It follows the plan, and a downward approach leaves true z 6.9 µm above the commanded z.
- **Parameters:** The defaults sit in one struct. Backlash is 6.9 µm with its source given, and the other values are marked ASSUMPTION.
- **No QNX calls:** This is plain C with no operating-system calls, so the true-z, `camd` deadline and `CLOCK_MONOTONIC` rules do not apply to this code.
- **Branch contents:** It changes only `lib/motion/*`, `tests/test_motion.c` and its own `agents/handoff/04.md`. `include/clearsweep.h`, `docs/`, `CLAUDE.md` and `.claude/` are untouched.
- **Tests:** A failed call returns NAN, which always fails the comparison, so no check can pass by accident.

## Test run
- `make -C <review worktree> clean all`: succeeded. It compiled `motion.o`, `test_motion` and `test_smoke` with `-Werror` and no warnings.
- `make -C <review worktree> test`:
  - `tests/test_motion.c: 149 passed, 0 failed`
  - `tests/test_smoke.c: 2 passed, 0 failed`
  - Python `Ran 1 test … OK`
- I could not check the Builder's claimed mutation results (6, 2, 12 and 1 failures). Rerunning them means editing `motion.c`, which a review must not do.
- The permission system blocked my `git log` and `git diff` commands in the worktree. I worked from the commit list and diff stat from my first command, and read all four changed files in full.
