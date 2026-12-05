Verdict: ACCEPT

## Done when

- **Met.** "`make image`, then `make guest-start` and `make guest CMD='uname -a'` print the QNX version." I did not rebuild the image: that would wipe `/data`, and the disk already existed. Using the existing image, `make guest-start` booted with KVM in 12 s, and `make guest CMD='uname -a'` printed `QNX clearsweep 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` and `exit code 0`. That the image came from `make image` is the handoff's claim.
- **Met.** "`make qnx` builds `bench/hello.c` with `qcc`, and `make qnx-test` runs it in the guest." `make qnx` compiled `lib/` into `libclearsweep.a` and built `bench/hello` with `qcc` (`-Werror`, no warnings). `make qnx-test` printed the PID, `priority: 10 (running at 10), policy: round robin`, `cpus: 2` and `qnx-test: 1 passed, 0 failed`.
- **Met.** "A file written to the data area is still there after `make guest-stop` and a new start." I wrote a new marker to `/data/clearsweep/review-persist.txt`, ran `make guest-stop` and then `make guest-start`, and `cat` printed the same marker. `/data` is `/dev/hd0t179`, 1.7G, which meets the "at least 1.5 GB" rule. I then deleted the marker.
- **Met.** "Two `make guest` calls started together run one after the other." I started two calls at the same moment, each sleeping 4 s. A ran from 1796481976 to 1796481980. B printed `waiting for the lock`, then ran from 1796481980 to 1796481984. They did not overlap.
- **Met.** "The handoff says whether KVM was used." It does: "**KVM was used** for every guest start". My own starts also printed `KVM on`.

Protected paths: the branch changes only `CLAUDE.md` (a new "On QNX" part inside "Build and test", which this task allows) and the Builder's own `agents/handoff/08.md`. `include/clearsweep.h`, `docs/` and `.claude/` are untouched. The guest settings match the plan's "Guest setup for every run": 2 vCPUs and 2 GB RAM.

## Findings

**[Low] `qnx/common.sh:534`: anyone can switch off the guest lock by setting one environment variable**
- **What is wrong:** `guest_lock` skips the lock entirely when `CLEARSWEEP_GUEST_LOCK_HELD` is set to any value. It never checks that the process that set it still holds the lock. Suppose a Builder sources `common.sh` and calls `guest_lock` in an interactive terminal, or sets the variable some other way. From then on, every `make guest`, `deploy.sh` or `guest-stop` started from that terminal skips the lock without any message.
- **Why it matters:** the lock is what stops a Builder and a Reviewer from using the guest at once. If it is silently off, one of them could stop or reload the guest in the middle of the other's measurement run.
- **Fix:** stop trusting the variable. A child script already inherits the parent's open lock file (file descriptor 9). If fd 9 points at the lock file (`[ /proc/self/fd/9 -ef "$GUEST_LOCK" ]`), `flock -n 9` succeeds at once, because the parent already holds that same lock. Otherwise, open the file and wait as now.

**[Low] `qnx/build-image.sh:463` and `qnx/start-guest.sh:871`: the two scripts check for different disk files**
- **What is wrong:** the guard that refuses to rebuild looks for `output/disk-qemu`. `start-guest.sh` and the end of `build-image.sh` look for `output/disk-qemu.vmdk`. The host test only creates the first file. If an image ever existed with only the `.vmdk` file, `make image` would rebuild without asking and wipe `/data`. I could not list `~/clearsweep-qnx/image/output/` from the review sandbox. The handoff says the guard did refuse on the real disk, so I did not test it: if it failed, the rebuild would wipe `/data`.
- **Why it matters:** this guard is all that protects the frames and `scand`'s progress file from an accidental rebuild.
- **Fix:** refuse if either `disk-qemu` or `disk-qemu.vmdk` exists, and add a host test that creates only the `.vmdk` file.

**[Low] `agents/handoff/08.md:180, 314`: two statements in the handoff are out of date after fix round 1**
- **What is wrong:** "Noticed, not done" still says "`make image` always rebuilds and wipes `/data`; there is no guard". Fix round 1 added that guard. The file list says `tools/test_qnx_scripts.py` has "9 host tests"; it now has 12.
- **Why it matters:** the handoff is the factual record that the next task starts from.
- **Fix:** delete the "no guard" bullet and change 9 to 12.

I found nothing else. The scripts check their exit codes, every SSH call to the guest has a time limit (connection and keep-alive limits, and at most 30 s each for the sync and shutdown at stop), and the tests can fail for real reasons. For example, the lock test checks timestamps from two separate processes.

## Test run

- `make`: exit 0, built every host test.
- `make test`: config 128, focus 5204, motion 163, smoke 2 and stamp 119 checks passed, 0 failed. `check_results` found 0 problems in 8 CSV files. The Python tests ran 97, all OK.
- `make guest-start`: `Guest up after 12 s … KVM on`.
- `make guest CMD='uname -a'`: QNX 8.0.0 x86_64, exit code 0.
- `make guest CMD='ls -l /data/clearsweep; cat …; df -h /data'`: `/data` is 1.7G with 61M used.
- `make qnx`: exit 0, no warnings. It printed `built from 7e7e0eb…-dirty` because the overseer's untracked `.review-input/` folder makes the worktree count as changed.
- `make qnx-test`: `1 passed, 0 failed`.
- Two `make guest` calls started together in the background ran one after the other, with B waiting for the lock.
- Persistence: wrote a marker, `make guest-stop` (`Guest stopped.`), `make guest-start`, then `cat` printed the marker.
- At the end I deleted the marker with `make guest CMD='rm -f …'` and ran `make guest-stop`. The guest is stopped, as I found it.
- Not run:
  - `make image`: the disk exists, and rebuilding it would wipe `/data`.
  - `make run-info`: it refuses while the worktree has changes, and `.review-input/` is one.
