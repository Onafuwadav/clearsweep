#!/usr/bin/env bash
# bench/run.sh <output folder>: run the priority micro-benchmark in the QNX guest, inheritance on
# and then off, and write one stamped CSV per run into the output folder:
#   <output folder>/bench-request-inherit-on.csv
#   <output folder>/bench-request-inherit-off.csv
# make bench uses results/bench; make bench-rerun uses build/bench.
#
# Before it starts it checks that build/qnx/ and build/qnx/run-info.txt were made from HEAD and
# that the worktree has no changes outside results/ (so the stamp's commit is the code that ran;
# results/ is left out so the results of one target do not block the next). Run first:
#   make qnx && make run-info          (guest running: make guest-start)
#
# Each run's CSV goes first to build/bench-stage/; tools/check_results.py checks the stamp and
# columns there. Only if every run passed and every file passed the check are the files copied
# to the output folder. Otherwise nothing is written there, the failures are printed, and the
# script exits 1.
#
# Holds the guest lock for the whole run.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: bench/run.sh <output folder>"
out=$1
CONFIGS=(inherit-on inherit-off)

qbuild=$REPO_DIR/build/qnx
for p in server client hog; do
    [ -x "$qbuild/bench/$p" ] || die "not built: build/qnx/bench/$p (run: make qnx)"
done
for c in "${CONFIGS[@]}"; do
    [ -f "$REPO_DIR/bench/configs/$c.conf" ] || die "missing bench/configs/$c.conf"
done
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

stage=$REPO_DIR/build/bench-stage
rm -rf "$stage"
mkdir -p "$stage"

gdir=$GUEST_WORK_DIR/bench
files=("$qbuild/bench/server" "$qbuild/bench/client" "$qbuild/bench/hog"
       "$REPO_DIR/bench/run-one.sh" "$qbuild/run-info.txt")
for c in "${CONFIGS[@]}"; do
    files+=("$REPO_DIR/bench/configs/$c.conf")
done
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" "${files[@]}"

failed=0
for c in "${CONFIGS[@]}"; do
    csv=bench-request-$c.csv
    echo "== $c"
    if "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && sh run-one.sh '$c.conf' '$csv'" &&
       guest_scp_from "$gdir/$csv" "$stage/$csv"; then
        :
    else
        echo "bench/run.sh: the $c run failed" >&2
        failed=$((failed + 1))
    fi
done

if [ "$failed" -eq 0 ] && ! python3 "$REPO_DIR/tools/check_results.py" "$stage"; then
    echo "bench/run.sh: the CSVs failed tools/check_results.py" >&2
    failed=$((failed + 1))
fi
if [ "$failed" -ne 0 ]; then
    echo "bench/run.sh: $failed failure(s); nothing written to $out" >&2
    exit 1
fi

mkdir -p "$out"
for c in "${CONFIGS[@]}"; do
    cp "$stage/bench-request-$c.csv" "$out/"
    echo "bench/run.sh: wrote $out/bench-request-$c.csv"
done
