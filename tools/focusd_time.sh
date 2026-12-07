#!/usr/bin/env bash
# tools/focusd_time.sh <output folder> <frames folder>: measure focusd's time per tile in the
# QNX guest, for each of the four methods, and write focusd's two stamped CSVs into the output
# folder:
#   <output folder>/focusd-sweep.csv   one row per AUTOFOCUS request (t_reply_ns - t_request_ns
#                                      is the time per tile)
#   <output folder>/focusd-frame.csv   one row per capture attempt
# make focusd-time uses results/focusd-time; make focusd-time-rerun uses build/focusd-time.
#
# The run: blood tiles 0 to 9 (the frames folder's tile numbering), and on each tile the four
# methods in turn (clearsweep, flowb, flowb_ramps, stopgo), each over the tile's whole stack,
# with every staged, camd and focusd default (tools/qnx/focusd-time.conf). Before each request
# the stage is moved, outside the timed request, to the tile and to its stack middle, so every
# method starts from the same height (docs/notes/decisions.md, "Time-per-tile runs start every
# method from the same place"). The scan's own stack list (src/superd/stacks.conf) is loaded,
# as a scan loads it. The ping counter is a stand-in, not superd's (task 13): its pings values
# are not a measurement, and the config's comment says so in the stamp.
#
# Before it starts it checks that build/qnx/ and build/qnx/run-info.txt were made from HEAD and
# that the worktree has no changes outside results/ (so the stamp's commit is the code that
# ran). Run first:
#   make qnx && make run-info          (guest running: make guest-start)
# It copies the frames folder into the guest with qnx/deploy-frames.sh (which copies nothing if
# the guest already holds that folder).
#
# The CSVs go first to build/focusd-time-stage/; tools/check_results.py checks the stamp and
# columns there. Only if the run passed and both files passed the check are they copied to
# the output folder. Otherwise nothing is written there, the failures are printed, and the
# script exits 1.
#
# Holds the guest lock for the whole run.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 2 ] && [ -n "$1" ] && [ -n "$2" ] ||
    die "usage: tools/focusd_time.sh <output folder> <frames folder>"
out=$1
frames=$2
TILES="0 1 2 3 4 5 6 7 8 9"
FILES=(focusd-sweep.csv focusd-frame.csv)

qbuild=$REPO_DIR/build/qnx
for p in bin/staged bin/superd bin/camd bin/focusd tools/qnx/af_client; do
    [ -x "$qbuild/$p" ] || die "not built: build/qnx/$p (run: make qnx)"
done
[ -f "$frames/index.txt" ] || die "no index.txt in '$frames'"
head=$(git -C "$REPO_DIR" rev-parse HEAD)
[ -z "$(git -C "$REPO_DIR" status --porcelain -- . ':!results')" ] ||
    die "the worktree has changes outside results/; commit them, then: make qnx && make run-info"
built=$(cat "$qbuild/git-commit.txt" 2>/dev/null || true)
[ "$built" = "$head" ] || die "build/qnx/ was built from '$built', not HEAD $head (run: make qnx)"
[ -f "$qbuild/run-info.txt" ] || die "no build/qnx/run-info.txt (run: make run-info)"
ri_commit=$(sed -n 's/^git_commit *= *//p' "$qbuild/run-info.txt")
[ "$ri_commit" = "$head" ] ||
    die "build/qnx/run-info.txt is for '$ri_commit', not HEAD $head (run: make run-info)"

guest_lock
require_guest_up

"$QNX_SCRIPT_DIR/deploy-frames.sh" "$frames" "$REPO_DIR/src/superd/stacks.conf"

stage=$REPO_DIR/build/focusd-time-stage
rm -rf "$stage"
mkdir -p "$stage"

gdir=$GUEST_WORK_DIR/focusd-time
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" \
    "$qbuild/bin/staged" "$qbuild/bin/superd" "$qbuild/bin/camd" "$qbuild/bin/focusd" \
    "$qbuild/tools/qnx/af_client" "$qbuild/run-info.txt" \
    "$REPO_DIR/tools/qnx/focusd-time.conf" "$REPO_DIR/tools/qnx/focusd-time-one.sh"

failed=0
if "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && sh focusd-time-one.sh focusd-time.conf \
        '$GUEST_WORK_DIR/frames' '$GUEST_WORK_DIR/stacks.conf' out '$TILES'"; then
    for f in "${FILES[@]}"; do
        guest_scp_from "$gdir/out/$f" "$stage/$f" || {
            echo "tools/focusd_time.sh: could not copy $f from the guest" >&2
            failed=$((failed + 1))
        }
    done
else
    echo "tools/focusd_time.sh: the run failed" >&2
    failed=$((failed + 1))
fi

if [ "$failed" -eq 0 ] && ! python3 "$REPO_DIR/tools/check_results.py" "$stage"; then
    echo "tools/focusd_time.sh: the CSVs failed tools/check_results.py" >&2
    failed=$((failed + 1))
fi
if [ "$failed" -ne 0 ]; then
    echo "tools/focusd_time.sh: $failed failure(s); nothing written to $out" >&2
    exit 1
fi

mkdir -p "$out"
for f in "${FILES[@]}"; do
    cp "$stage/$f" "$out/"
    echo "tools/focusd_time.sh: wrote $out/$f"
done
