Verdict: ACCEPT

## Done when
- **Met:** Editing `lib/motion/motion.h` and running `make` rebuilds everything that includes it. I did a dry run that pretends the header changed. It rebuilds `build/lib/motion/motion.o`, `build/tests/test_motion` and `build/tests/test_smoke`. The generated `build/tests/test_motion.d` lists `tests/test.h` and the motion header. Pretending `tests/test.h` changed rebuilds both test programs.
- **Met:** The tests show all four seed properties. The same seed (42) gives identical true z, checked to the exact bit, at 1 s, 10 s and 3600 s. Seeds 1 and 2 give different rates. Seeds 1 to 10000 all give rates within ±0.01 µm/s, with both signs occurring. Seed 0 gives exactly 0.01 µm/s, and true z is 0.1 µm at 10 s.
- **Met (one small exception, see the Low finding):** Every listed case exists: triangle, zero-length move, t before the start and after the end, reversal, take-up then upward sweep, step rounding (positive and negative z), and a 50 ms command delay. I re-worked several expected values by hand and they are right: the reversal at 2.74 s and 2.84 s, the delay case at 2.12 s (9.955 µm) and 2.15 s, the take-up ending at 9.0 µm, and the triangle points. The splitmix64 check uses a published reference value, not the code's own output.
- **Met:** `make test` passes with 0 warnings. The build uses `-Wall -Wextra -Werror`, so any warning would have stopped it.

## Findings

**[Low] tests/test_motion.c:363, the seeded drift rate is only checked against the code itself**
- **What is wrong:** `CHECK(near(true_z(&a, 10 * S), 10.0 * motion_drift_rate(&p)))` gets its expected value from the function under test. No test fixes the rate for a known seed to a number worked out by hand. The range and sign tests do catch the obvious mistakes. But a subtler change to how the random 64-bit number becomes a rate (bit selection, scaling) could get through unnoticed.
- **Why it matters:** The task chose splitmix64 so the host and QNX give exactly the same rates from the same seed. The plan's repeats depend on that, because a logged seed must reproduce a run. A rate fixed to a known value is the only test that would catch the two drifting apart.
- **Fix:** Add a case for seed 1234567, whose first splitmix64 output is already in the test (6457827717110365317). With drift 0.01 µm/s, the hand working is: u = (x >> 11) / 2^53 ≈ 0.35008, so the rate is 0.01 × (2u − 1) ≈ −0.0029983 µm/s. Write that out in a comment and check it to about 1e-9.

**[Low] tests/test_motion.c:355-361, the "same seed" test could hardly fail**
- **What is wrong:** It sets up two stages one after the other in the same process with seed 42 and compares them. That only fails if the code keeps some hidden shared state, for example `rand()`. It does meet the task's wording.
- **Why it matters:** Low. It does not show that the same seed gives the same result across runs or machines, which is what the plan's repeats rely on.
- **Fix:** The fixed-value check from the finding above covers this too.

I found nothing else wrong:
- **Plan names and values:** The plan's names and values are used: backlash defaults to 6.9 µm, and the step size, speed, acceleration and drift are marked ASSUMPTION. The command delay defaults to 0, and the commanded plan assumes the motion starts at once.
- **Model logic:** Backlash is modelled as a dead band: after a reversal, the commanded position must travel the full gap before the stage moves. Reported z is commanded z rounded to the nearest step. True z follows the plan with the command delay applied, and drift counts from setup.
- **Time arithmetic:** All time maths is checked for overflow: start plus duration, t minus the delay, and t minus setup time. Errors leave the stage unchanged.
- **CLAUDE.md rules:** This library makes no QNX calls and needs none, so the rules about deadlines on calls to `camd` and about who may see true z do not apply yet.
- **Shortcuts:** There are no stubs or TODOs.
- **Protected files:** The only protected file changed is `agents/handoff/04.md`, which the rules allow.

**Handoff claims:** The claims I checked match what I saw: 163 C tests passed, the Makefile change is in, and the `.d` files listed are the ones that exist. I did not re-run the Builder's mutation checks, because that would mean editing the code.

## Test run
- `make clean && make`: succeeded. It compiled `motion.o`, `test_motion` and `test_smoke` with no warnings.
- `make test`: exit 0. `tests/test_motion.c: 163 passed, 0 failed`, `tests/test_smoke.c: 2 passed, 0 failed`, Python `Ran 1 test ... OK`.
- `find build -name '*.d'`: found `build/lib/motion/motion.d`, `build/tests/test_motion.d` and `build/tests/test_smoke.d`.
- Dry runs (`make -n -W <file>`, which shows what would rebuild if a file had changed, without building or touching anything):
  - `lib/motion/motion.h` would rebuild `motion.o` and both tests.
  - `tests/test.h` would rebuild both tests.
  - `include/clearsweep.h` would rebuild nothing, which is correct because nothing includes it yet.
