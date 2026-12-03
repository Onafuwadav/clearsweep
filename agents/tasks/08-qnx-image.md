# 08: QNX guest image and scripts          (branch: m08-qnx-image)

## Needs
m07 merged; QNX SDP 8.0 installed by David.

## Goal
A scripted QNX 8.0 x86_64 guest in QEMU that every later task uses the same way: build the
image, start it, copy files in, run a command in it and get the output back. Plus a `qcc` hello
world to prove the cross-compiler works.

## Before starting (David)
- QNX SDP 8.0 is installed through the QNX Software Center (it needs David's sign-in), and its
  environment script (in the SDP install folder) can be sourced. Write its path in the handoff.

## Read first
- docs/plan.md: "Measurements" ("Guest setup for every run"), "Flow E" (step 2), "Other faults"
  (the "Whole QEMU guest restarts" row)

## Build
- `qnx/config.sh`: the SDP path, where the image lives (outside the repo, for example
  `~/clearsweep-qnx/`), guest RAM (2 GB), vCPU count (2) and whether KVM is used, all in one place.
- `qnx/build-image.sh`: builds the guest image with the SDP's own tool for QEMU images (look it
  up in the SDP 8.0 documentation installed with the SDP, and name the page in a comment). The
  image needs a writable data area of at least 1.5 GB that survives a reboot (for the frames and
  for `scand`'s progress file) and a way in for the scripts below (for example SSH).
- `qnx/start-guest.sh`, `qnx/stop-guest.sh`: start the guest headless in the background with KVM
  if `/dev/kvm` exists, otherwise without, and log QEMU's serial console to a file.
- `qnx/deploy.sh <files…>`: copy files into the guest. `qnx/guest.sh '<command>'`: run one command
  in the guest and print its output and exit code. Both wait for, and hold, one lock file, so
  only one Builder or Reviewer uses the guest at a time.
- `qnx/run-info.sh`: write `run-info.txt` (QEMU version and arguments, host CPU, KVM on or off,
  vCPU count, guest RAM) for the stamps in `docs/results-format.md`.
- Makefile: `make qnx` cross-compiles everything under `src/` and `bench/` with `qcc` into
  `build/qnx/`; `make qnx-test` deploys and runs the QNX test programs through `qnx/guest.sh`.
- `bench/hello.c`: prints its PID, priority and the number of CPUs.
- Make targets for everything the Reviewer must run, because it may only run `make` and a few
  listed commands: `make image`, `make guest-start`, `make guest-stop`, `make guest CMD='<command>'`,
  `make qnx`, `make qnx-test`, `make run-info`.
- In CLAUDE.md's "Build and test" section, add how to build and run on QNX.

## Rules for this task
- This task may change `CLAUDE.md` ("Build and test" only) and the Makefile.
- Every QNX tool, option and path you use is looked up in the installed SDP documentation, not
  guessed. Name the doc page in a comment.

## David decides
- Anything that needs `sudo`, the BIOS or the QNX Software Center. Ask, do not work around it.

## Done when
- [ ] From a fresh terminal: `make image`, then `make guest-start` and
      `make guest CMD='uname -a'` print the QNX version.
- [ ] `make qnx` builds `bench/hello.c` with `qcc`, and `make qnx-test` runs it in the guest.
- [ ] A file written to the data area is still there after `make guest-stop` and a new start.
- [ ] Two `make guest` calls started together run one after the other, not at once.
- [ ] The handoff says whether KVM was used.
