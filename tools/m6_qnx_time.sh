#!/usr/bin/env bash
# m6_qnx_time.sh <out> <frames>: each C focus metric timed in the guest -> one stamped CSV in <out>.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 2 ] && [ -n "$1" ] && [ -n "$2" ] ||
    die "usage: tools/m6_qnx_time.sh <output folder> <frames folder>"
out=$1
frames=$2
FILE=m6-qnx-time.csv

qbuild=$REPO_DIR/build/qnx
for p in bin/staged bin/superd bin/camd tools/qnx/m6_time; do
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

# The CSV is staged and checked here; only if the run and the file passed is it copied out.
stage=$REPO_DIR/build/m6-qnx-stage
rm -rf "$stage"
mkdir -p "$stage"

gdir=$GUEST_WORK_DIR/m6-qnx
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" \
    "$qbuild/bin/staged" "$qbuild/bin/superd" "$qbuild/bin/camd" "$qbuild/tools/qnx/m6_time" \
    "$qbuild/run-info.txt" "$REPO_DIR/tools/qnx/m6-time.conf" "$REPO_DIR/tools/qnx/m6-time-one.sh"

failed=0
if "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && sh m6-time-one.sh m6-time.conf \
        '$GUEST_WORK_DIR/frames' '$GUEST_WORK_DIR/stacks.conf' out"; then
    guest_scp_from "$gdir/out/$FILE" "$stage/$FILE" || {
        echo "tools/m6_qnx_time.sh: could not copy $FILE from the guest" >&2
        failed=$((failed + 1))
    }
else
    echo "tools/m6_qnx_time.sh: the run failed" >&2
    failed=$((failed + 1))
fi

# Run from the repo with relative paths, so their output names no machine folder.
if [ "$failed" -eq 0 ] && ! (cd "$REPO_DIR" && python3 tools/check_results.py build/m6-qnx-stage); then
    echo "tools/m6_qnx_time.sh: the CSV failed tools/check_results.py" >&2
    failed=$((failed + 1))
fi
if [ "$failed" -eq 0 ] &&
        ! (cd "$REPO_DIR" && python3 tools/m6_qnx_summary.py build/m6-qnx-stage >/dev/null); then
    echo "tools/m6_qnx_time.sh: the CSV failed tools/m6_qnx_summary.py's row checks" >&2
    failed=$((failed + 1))
fi
if [ "$failed" -ne 0 ]; then
    echo "tools/m6_qnx_time.sh: $failed failure(s); nothing written to $out" >&2
    exit 1
fi

mkdir -p "$out"
cp "$stage/$FILE" "$out/"
echo "tools/m6_qnx_time.sh: wrote $out/$FILE"
