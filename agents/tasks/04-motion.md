# 04: stage motion model          (branch: m04-motion)

## Goal
`lib/motion/` is the plain-C model `staged` will use: where the stage truly is, and what the
controller is told, at any instant.

## Read first
- docs/plan.md: "`staged` works from a motion plan", "`staged` keeps a true and a reported
  position", "The camera and the stage do not share a perfect clock", "Backlash is taken up
  before every sweep"

## Build
- `lib/motion/motion.h` and `motion.c`, no QNX calls:
  - A move plan: start time, start z, target z, speed, acceleration. Trapezoid profile, or
    triangle when the move is too short to reach full speed.
  - Commanded z at time t; reported z (commanded rounded to the step size); true z (commanded
    plus backlash on direction reversal plus slow drift, with the motion starting a set command
    delay after the command).
  - All parameters in one struct, with the plan's defaults: backlash 6.9 µm; the others marked
    as assumptions.
- `tests/test_motion.c`: hand-worked cases, including a triangle move, a zero-length move, t
  before the start and after the end, a reversal that takes up backlash, a take-up move
  followed by an upward sweep, step rounding, and a non-zero command delay.

## Rules for this task
- Times are in nanoseconds as 64-bit integers from CLOCK_MONOTONIC; check for overflow.

## David decides
- Nothing expected; parameter values are assumptions stated in the code.

## Done when
- [ ] Every listed test case exists and expected values are worked out by hand in comments,
      not copied from the code's output.
- [ ] `make test` passes with 0 warnings.
