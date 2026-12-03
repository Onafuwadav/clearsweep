Verdict: ACCEPT

## Done when
- Met: **Editing `lib/motion/motion.h` and running `make` rebuilds everything that includes it.** The compiler now writes a dependency file for each output. `build/lib/motion/motion.d` lists `lib/motion/motion.h`, and `build/tests/test_motion.d` lists `tests/../lib/motion/motion.h`. A dry run that pretends the header changed (`make -n -W lib/motion/motion.h`) rebuilds `motion.o`, `test_motion` and `test_smoke`. The Makefile uses its own `$(BUILD)` variable in the `-include` line, as the task asks.
- Met: **The seeded-drift tests show all four things.** In `test_seeded_drift`:
  - Seed 42 gives identical true z, bit for bit, at 1 s, 10 s and 3600 s.
  - Seeds 1 and 2 give different rates.
  - All 10,000 seeds from 1 to 10,000 give a rate inside ±0.01, and both signs occur.
  - Seed 0 gives exactly `drift_um_s`.
  - The generator is checked against a published reference value: seed 1234567 gives 6457827717110365317 first. That is the standard splitmix64 test value, not this code's own output.
- Met: **Every listed test case exists, with hand-worked expected values.** The cases are triangle, zero-length move, t before the start and after the end, a reversal that takes up backlash, a take-up move followed by an upward sweep, step rounding and a 50 ms command delay. I re-derived the trapezoid, triangle, reversal, take-up, rounding and delay values from the formulas and they agree. One check is the exception: it compares true z against `10 × motion_drift_rate()`, the code's own output (Low finding 1).
- Met: **`make test` passes with 0 warnings.** The build uses `-Werror`, which turns any warning into a failure, and it built cleanly. Results: 163 passed and 0 failed in `test_motion`, 2 passed and 0 failed in `test_smoke`, and the Python test passed.

## Findings

No High or Medium findings.

**Plan and rules.** The code follows the plan:
- **Motion plan:** a move is stored as a plan (start time, start z, target, speed, acceleration) and the position is worked out by formula, with no ticking loop.
- **Command delay:** true z starts `cmd_delay_ns` after the command, while the plan handed back to the controller assumes the move started at once.
- **Reported z:** the commanded z rounded to the step size.
- **True z:** commanded z plus backlash and drift.
- **Defaults:** backlash is 6.9 µm. Speed, acceleration, step size and drift are each marked ASSUMPTION, which is what the plan asks for.
- **No QNX calls:** `lib/motion` contains none.

Time arithmetic checks for overflow: adding and subtracting times goes through checked helpers, and a computed duration is bounded before it is turned into an integer. Only one protected file changed, `agents/handoff/04.md`, and the Builder is allowed to write that one. The handoff's claims match what I saw, including the new test count of 163.

- **[Low] `tests/test_motion.c` (`test_seeded_drift`): one drift check compares the code with itself, and no seed has a worked-out expected rate.**
  - **What is wrong:** `near(true_z(&a, 10*S), 10.0 * motion_drift_rate(&p))` calls the code under test for its own expected value. The step that turns the generator's number into a rate (keep the top 53 bits, divide by 2^53, scale to ±`drift_um_s`) is never pinned to a value worked out by hand.
  - **Why it matters:** the plan relies on the same seed giving the same run on the host and on QNX. The generator itself is pinned by the reference value, but a later change to the scaling step would still pass every test.
  - **Fix:** take the reference output 6457827717110365317 for seed 1234567, shift it right by 11 bits and divide by 2^53 by hand to get u. Then assert that `motion_drift_rate` with seed 1234567 and `drift_um_s = 0.01` equals 0.01 × (2u − 1), with the arithmetic written in a comment.

## Test run
- `make clean` was refused by the permission system, so I could not start from a fully clean build. `make test` still recompiled `motion.c`, `test_motion` and `test_smoke` from scratch.
- `make test` exited 0 with no warnings. Results: `tests/test_motion.c: 163 passed, 0 failed`, `tests/test_smoke.c: 2 passed, 0 failed`, Python `Ran 1 test ... OK`.
- `make -n -W lib/motion/motion.h` (a dry run that pretends the header changed) would rebuild `build/lib/motion/motion.o`, `build/tests/test_motion` and `build/tests/test_smoke`.
- I read `build/tests/test_motion.d` and `build/lib/motion/motion.d`; both list `motion.h`.
- `git diff main...HEAD --stat` shows the same five files as `diffstat.txt`. The only protected path among them is `agents/handoff/04.md`.
