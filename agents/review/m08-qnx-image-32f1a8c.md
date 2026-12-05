Verdict: ACCEPT

## Done when
- Met. From a fresh terminal, `make image`, then `make guest-start` and `make guest CMD='uname -a'` print the QNX version. I rebuilt the image myself. The guest printed `QNX clearsweep 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` and came up in 13 s with KVM on.
- Met. `make qnx` builds `bench/hello.c` with `qcc`, and `make qnx-test` runs it in the guest: `qnx-test: 1 passed, 0 failed`. It printed the process ID, priority 10 with round robin scheduling, and 2 CPUs.
- Met. A file written to the data area survives a stop and a new start. I wrote `review-token-32f1a8c` to `/data/clearsweep/review-check.txt`, ran `make guest-stop` and `make guest-start`, and `cat` still printed it. `/data` is 1.7 GB, which meets the task's minimum of 1.5 GB.
- Met. Two `make guest` calls started together ran one after the other. A ran 14:14:17–14:14:21. B printed "waiting for the lock" and then ran 14:14:22–14:14:26.
- Met. The handoff says KVM was used ("**KVM was used** for every guest start"). My own starts also printed `KVM on`.

## Findings

**[Medium] qnx/common.sh:511–525: SSH calls have no time limit once connected, so a hung guest can block every script forever**
- **What's wrong:** `ConnectTimeout=5` only limits how long SSH waits to connect. After that, nothing ends the session if the guest freezes: there is no `ServerAliveInterval` and no outer `timeout`. `guest.sh` holds the guest lock while its SSH session runs. `stop-guest.sh` runs `guest_ssh sync` before it ever sends SIGTERM to QEMU.
- **Why it matters:** if the guest hangs partway through a command, the call never returns and keeps the lock. Every other caller waits behind it indefinitely. `make guest-stop` can also hang at the `sync` step, which is exactly when the guest needs stopping. That breaks the plan's recovery path for "Whole QEMU guest restarts" and its host watchdog. I did not reproduce a hang; this conclusion comes from reading the code.
- **Fix:**
  - Add `-o ServerAliveInterval=5 -o ServerAliveCountMax=3` to `SSH_COMMON_OPTS`.
  - In `stop-guest.sh`, wrap the `sync` and `shutdown` calls in `timeout 30`, so QEMU is still stopped if the guest does not answer.

**[Low] Makefile:1–56, 64–145: the branch is behind `main` and its QNX build of the new focus library is untested**
- **What's wrong:** `main` has moved on since this branch started at `c2ab747`. It now includes the m06 focus library (`lib/focus/focus.c`) and m15's `m1`/`m1-check` targets. Both branches edit the same parts of the Makefile: the header comment, the `.PHONY` lines and the end of the file. A merge will probably hit conflicts there.
- **Why it matters:** after the merge, `make qnx` will also cross-compile `lib/focus/focus.c` with `qcc` using `-std=c11 -D_QNX_SOURCE -Werror`. Nobody has tried that yet, so `make qnx` could fail on `main` right after this merge.
- **Fix:** merge `main` into the branch, resolve the Makefile, then rerun `make test`, `make qnx` and `make qnx-test`.

**[Low] qnx/run-info.sh:745: `qemu_args` is not QEMU's exact command line**
- **What's wrong:** the script replaces the home folder with `~`. `docs/results-format.md` defines `qemu_args` as "QEMU's full command line". `$HOME` is also used unquoted as a pattern, so any wildcard characters in a home path would be read as wildcards.
- **Why it matters:** every results file copies this line into its header, so it should record exactly what ran. The Builder has already asked David about this in the handoff.
- **Fix:** wait for David's answer. If the `~` stays, quote the pattern: `${qemu_args//"$HOME"/\~}`.

**[Low] qnx/build-image.sh: `make image` wipes `/data` without asking**
- **What's wrong:** rebuilding the image replaces the whole disk. I confirmed this: `/data/clearsweep` was gone after my rebuild. The script has no guard against running it by mistake. The Builder noted this too.
- **Why it matters:** later tasks will keep the frame store and `scand`'s progress file in `/data`. One stray `make image` would delete them.
- **Fix:** if an image already exists, refuse to rebuild unless the caller sets something like `FORCE=1`.

Nothing else was wrong:
- **Protected files:** the branch changes only `CLAUDE.md` (inside "Build and test", which the task allows) and its own handoff `agents/handoff/08.md`.
- **QNX calls in `bench/hello.c`:** each call's return value is checked, and each QNX call names its documentation page in a comment.
- **Documentation pages:** the comments name the pages for `mkqnximage`, `qcc`, `sync` and `shutdown`.
- **The Builder's claims:** I checked every claim in the handoff that I could repeat, and each one held.

## Test run
- `make`: built with no warnings.
- `make test`: passed. The C tests passed (config 128, motion 163, smoke 2, stamp 119), `check_results` found 0 problems, and Python ran 93 tests, OK.
- `make qnx`: built with no warnings. It marks the build `-dirty` because the overseer's `.review-input/` folder is untracked.
- `make guest-start`: guest up after 12 s, KVM on. `make guest CMD='uname -a; df -h /data; …'` showed QNX 8.0.0 with `/data` at 1.7 GB, plus the Builder's earlier `persist-check.txt`.
- `make qnx-test`: 1 passed, 0 failed.
- Lock test: two background `make guest` calls ran one after the other, as shown above.
- Persistence: wrote a file, ran `make guest-stop` then `make guest-start`, and the file was still there.
- `make guest-stop`, then `make image`: printed "Image ready". `make guest-start` came up after 13 s. `make guest CMD='uname -a; …'` printed the QNX version. On the fresh disk `/data/clearsweep` no longer existed, so the command returned exit code 1, which was passed back correctly (`guest.sh: exit code 1`, then make exited 2).
- `make run-info`: refused correctly because the worktree had uncommitted changes. I could not test a successful run without committing, which a reviewer must not do.
- `make guest-stop`: the guest is left stopped. Its `/data` is now empty because of my rebuild; before that it held only test files.
