# 01: repo skeleton and host test harness          (branch: m01-skeleton)

## Goal
Set up the folders, the Makefile and a tiny test harness so every later milestone can add
code and tests without touching the build plumbing.

## Read first
- docs/plan.md: "Code layout"

## Build
- The folders from "Code layout": `include/`, `lib/motion/`, `lib/focus/`, `src/`, `bench/`,
  `tools/`, `dashboard/`, `secpol/`, `codelab/`, `results/`, `docs/notes/`, each with a short
  README.md or .gitkeep.
- A `Makefile` for the host side only (gcc on Ubuntu): `make` builds `lib/` and the C tests
  into `build/`; `make test` runs every C test and `python3 -m unittest discover -s tools -p "test_*.py"`;
  `make clean` removes `build/`. Use `-std=c11 -Wall -Wextra -Werror`.
- A minimal C test helper in `tests/` (plain asserts with a pass/fail count, no external library).
- One trivial C test and one trivial Python test, so `make test` proves the plumbing works.
- `.gitignore`: add to the existing file and keep every line already in it (including
  `.claude/worktrees/`). It must cover `build/`, Python caches, `.claude/settings.local.json`
  and any `*.raw` frame files.
- `.github/workflows/host-tests.yml`: on push and pull request, ubuntu-latest: install
  `python3-pil` and `python3-numpy` with apt, then run `make test`.
- `LICENSE` stays as it is.

## Rules for this task
- No QNX code yet. Nothing in `src/`.

## David decides
- Nothing expected.

## Done when
- [ ] `make clean && make && make test` passes on Ubuntu with 0 warnings.
- [ ] A deliberately broken assert in the C test makes `make test` fail (check, then undo).
- [ ] The CI workflow installs `python3-pil` and `python3-numpy`, then runs `make test`, and nothing else.
- [ ] All folders from "Code layout" exist, and `.gitignore` still has every line it started with.
