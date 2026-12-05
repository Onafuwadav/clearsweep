# 15: measurement 1 follow-ups          (branch: m15-m1-followups)

## Needs
m06 merged.

## Goal
Fix the Low findings from the m06 review (`agents/review/m06-focus-lib-fc49e76.md`) and let the
Reviewer rerun measurement 1 with `make` alone (CLAUDE.md rule 8). No Builder session: the code
was written in David's chat with the assistant and committed by David on this branch.

## Read first
- `agents/review/m06-focus-lib-fc49e76.md` (the three Low findings)
- CLAUDE.md rule 8

## Build
- `tests/test_focus.c`:
  - With `--csv`, write the CSV only when no check failed. Otherwise print how many checks failed
    and that the file was not written, leave any old file at that path untouched, and exit 1.
  - `measurement_1`: every exit, including a failed allocation, goes through one cleanup block
    that frees every buffer.
- `lib/focus/focus.c`: the "Sources" comment says what was checked on 2026-12-05 and what was
  not. Comment changes only; no code change.
- `Makefile`: `make m1-check` reruns measurement 1 into `build/m1/` and compares it with
  `results/m1-metrics.csv`, ignoring the `git_commit` line. It exits non-zero if they differ.

## Rules for this task
- `results/m1-metrics.csv` is not changed.
- No protected file changes on the branch apart from `agents/handoff/15.md`. CLAUDE.md rule 8,
  this task file, the TEMPLATE.md line and the ORDER.md row were committed to `main` by David.

## David decides
- Nothing.

## Done when
- [ ] `make test` passes with 0 warnings.
- [ ] `make m1-check` prints "m1-check: rerun matches results/m1-metrics.csv".
- [ ] In `tests/test_focus.c` `main`, `write_csv` cannot be reached when `test_failed` is not 0.
- [ ] In `measurement_1`, no `return` skips the frees; every early exit goes to the cleanup block.
- [ ] The "Sources" comment in `lib/focus/focus.c` no longer says the citations are unchecked, and
      says that the formulas have not been checked against the papers' text.
- [ ] `results/m1-metrics.csv` is unchanged on the branch.
