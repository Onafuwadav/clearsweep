# 07: config files and stamped results          (branch: m07-config-results)

## Needs
Nothing.

## Goal
One config format that every process reads, and one way of writing results, so every CSV
says exactly which code, settings, seed and machine produced it. Host-tested plain C plus a
Python checker.

## Read first
- docs/plan.md: "Measurements" ("Repeats", "Runs are unattended", "Guest setup for every run"),
  "Flow E" (step 7)

## Build
- `docs/results-format.md`: the config format and the CSV formats, written before the code:
  - Config: one file per condition in `configs/`, lines `process.key = value`, `#` comments.
    Includes `run.base_seed` and `run.repeat`; the seed a process uses is base seed + repeat.
  - Every CSV starts with `#`-comment lines: git commit, config file name, the full config text,
    the seed, and the machine facts (QEMU version and arguments, host CPU, KVM on or off,
    vCPU count, guest RAM) read from a `run-info.txt` the host writes before each batch.
  - The column lists for: the per-frame CSV (`focusd`), the per-sweep CSV (`focusd`), the
    per-tile CSV (`scand`), the fault log (`scand` and `superd`) and the priority benchmark,
    taken from what measurements 2 to 5 need.
- `lib/config/`: parse a config file; each process asks for its own keys with a default; an
  unknown key under that process's prefix is an error, so a typo cannot pass silently.
- `lib/stamp/`: write the stamp header at the top of a CSV.
- `tools/check_results.py`: checks that every CSV under a folder has a complete stamp and the
  columns `docs/results-format.md` lists; non-zero exit if not. Run through `make check-results`.
- Tests for all three, in C and Python.

## Rules for this task
- Plain C (no QNX calls) and Python only.

## David decides
- Nothing expected.

## Done when
- [ ] `docs/results-format.md` lists every column measurements 2 to 5 need, each traced to its
      measurement row in the plan.
- [ ] A misspelt key in a test config makes `lib/config` fail with the key's name.
- [ ] `make check-results` passes on the test fixtures, and `tools/check_results.py` rejects a CSV with a missing stamp line or column, in its tests.
- [ ] `make test` passes with 0 warnings.
