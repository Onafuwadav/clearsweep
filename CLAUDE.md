# ClearSweep: rules for every Claude session in this repo

ClearSweep is a QNX 8.0 hackathon entry: seven small C programs in QEMU that autofocus a
simulated microscope stage on real OpenFlexure focal stacks and keep a 100-tile scan going
when the camera process crashes or hangs.

David is the project manager. Explain every QNX call in
plain words, in code comments and in what you write to him.

## Where things are

- `docs/notes/decisions.md`: David's decisions on open questions. Read it; never edit it.
- `docs/plan.md`: the design plan. It is the source of truth. If code and plan disagree,
  stop and tell David; do not change the plan yourself.
- `agents/`: everything about how the work is run. `agents/tasks/NN-name.md` is one task per
  milestone with its "Done when"; `agents/handoff/NN.md` is the Builder's factual handoff;
  `agents/review/` holds the Reviewer's findings, written by `agents/scripts/review.sh`, never by
  hand; `agents/prompts/` holds the role prompts, never edited.
- Dataset and converted frames: `/home/david-onafuwa/clearsweep-data`, with `raw/` (the three OpenFlexure zip
  archives, read in place and never extracted in full) and `frames/` (written by
  `tools/convert.py`). Never commit data, never change anything in `raw/`.

## Hard rules

1. All QNX code is C, written for this project. Host tools are Python 3. No code copied from
   OpenFlexure (it is GPL); Flow B is written only from the plain-word notes in `docs/notes/`.
2. No number is ever typed into the README, docs or results by hand. Numbers come only from
   stamped CSVs in `results/`, through scripts. Never edit files in `results/`.
3. Never invent a result. If something could not be run, say so plainly.
4. The simulation must not leak the truth: `focusd` never sees true z; `camd` replies carry no
   z; only `camd` opens `/dev/focus_sim`; the out-of-stack flag goes only in `camd`'s own log.
5. Every message to `camd` has a `TimerTimeout()` deadline. All times come from
   `clock_gettime(CLOCK_MONOTONIC)`. `focusd` never touches disk or network mid-sweep.
6. `include/clearsweep.h`, `docs/`, `agents/`, `CLAUDE.md` and `.claude/` change only when the task
   file says so or David approves it in the chat. The one exception: the Builder writes its own
   `agents/handoff/NN.md`.
7. Git: work only on your milestone branch. Never commit to, merge into, rebase or push `main`.
   Commit messages say what changed, not why.
8. Results files come only from passing runs, and the Reviewer can rerun them:
   - A program or script that writes a results file writes nothing under `results/` if any of
     its own checks failed. It prints how many failed and exits non-zero.
   - Every results file has a make target that writes a fresh copy under `build/`, never
     `results/`, so the Reviewer can rerun it with `make` alone.
   - If the file comes from fixed seeds and no timing, that target also compares the fresh copy
     with the committed one, ignoring the `git_commit` line, as `make m1-check` does. If it
     depends on timing, the target runs the checker on the fresh copy instead
     (`make check-results RESULTS=build/<folder>`).

## Build and test

- `make` builds the host-side libraries and tests; `make test` runs every host test (C and Python).
- Keep `make test` passing after every commit.
- The Reviewer may only run `make` targets and a few listed commands, so every tool or test it
  needs to run gets a make target.

### On QNX (QEMU guest)

- Settings (SDP path `~/qnx800`, guest folder `~/clearsweep-qnx/`, RAM, vCPUs, KVM, SSH port)
  are all in `qnx/config.sh`. The scripts in `qnx/` load the SDP environment themselves.
- `make image` builds the guest disk with the SDP's `mkqnximage`. If the disk exists it refuses,
  because rebuilding wipes `/data`; `make image FORCE=1` rebuilds anyway.
- `make guest-start` starts it headless (KVM if `/dev/kvm` is usable; serial console in
  `~/clearsweep-qnx/serial.log`); `make guest-stop` syncs and stops it.
- `make qnx` cross-compiles `src/`, `bench/` and `tests/qnx/` with `qcc` into `build/qnx/`;
  `make qnx-test` copies the QNX test programs into the guest and runs them.
- `make guest CMD='<command>'` runs one command in the guest and prints its exit code;
  `qnx/deploy.sh <files…>` copies files to `/data/clearsweep/` (persistent across reboots).
- `make run-info` writes `build/qnx/run-info.txt` (clean worktree, after `make qnx`).
- Only one caller uses the guest at a time: every guest script waits for one lock file.
