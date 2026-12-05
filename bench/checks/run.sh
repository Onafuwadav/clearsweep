#!/usr/bin/env bash
# bench/checks/run.sh <output folder>: run every QNX behaviour check (bench/checks/check_*.c) in
# the guest and write their output, stamped, to <output folder>/checks.txt.
# make bench-checks uses results/bench; make bench-rerun uses build/bench.
#
# The same preconditions as bench/run.sh: build/qnx/ and build/qnx/run-info.txt made from HEAD,
# no changes outside results/. The stamp at the top of checks.txt is "# name: value" lines: the
# commit and the machine facts copied from run-info.txt. It is a text file, not a CSV, so
# tools/check_results.py does not read it.
#
# Each check prints a RESULT line: "as the plan expects", "DIFFERS from the plan: ..." or
# "observed (...)" (see bench/checks/checks.h). A check that exits non-zero could not make its
# observation; then nothing is written to the output folder, the failures are counted and the
# script exits 1. A check whose observation differs from the plan still counts as run: the
# difference is the result, and it is counted in the last line of checks.txt.
#
# Holds the guest lock for the whole run.
set -euo pipefail
. "$(dirname "$0")/../../qnx/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: bench/checks/run.sh <output folder>"
out=$1
# In the order of the plan's "QNX behaviour to confirm with the priority micro-benchmark".
CHECKS=(check_fixed_priority check_runmask check_priority_range check_unblock
        check_open_timeout check_server_death check_shm_survives)

qbuild=$REPO_DIR/build/qnx
for c in "${CHECKS[@]}"; do
    [ -x "$qbuild/bench/checks/$c" ] || die "not built: build/qnx/bench/checks/$c (run: make qnx)"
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

stage=$REPO_DIR/build/bench-checks-stage
rm -rf "$stage"
mkdir -p "$stage"
txt=$stage/checks.txt

gdir=$GUEST_WORK_DIR/bench/checks
files=()
for c in "${CHECKS[@]}"; do
    files+=("$qbuild/bench/checks/$c")
done
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" "${files[@]}"

{
    echo "# stamp: 1"
    echo "# format: bench-checks (text)"
    echo "# writer: bench/checks/run.sh"
    # The commit and machine facts, from run-info.txt, as "# key: value".
    sed -n 's/^\([a-z_]*\) *= *\(.*\)$/# \1: \2/p' "$qbuild/run-info.txt"
    echo "# checks: ${#CHECKS[@]}"
} > "$txt"

failed=0
for c in "${CHECKS[@]}"; do
    echo "== $c"
    set +e
    output=$("$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && './$c'" 2>&1)
    rc=$?
    set -e
    # guest.sh adds its own "guest.sh: exit code N" line; the exit code is recorded below.
    output=$(printf '%s\n' "$output" | grep -v '^guest.sh: exit code ')
    printf '%s\n' "$output"
    {
        echo
        echo "== $c (exit code $rc)"
        printf '%s\n' "$output"
    } >> "$txt"
    if [ "$rc" -ne 0 ]; then
        echo "bench/checks/run.sh: $c exited with $rc" >&2
        failed=$((failed + 1))
    fi
done

if [ "$failed" -ne 0 ]; then
    echo "bench/checks/run.sh: $failed check(s) could not run; nothing written to $out" >&2
    exit 1
fi
as=$(grep -c '^RESULT: as the plan expects' "$txt" || true)
differs=$(grep -c '^RESULT: DIFFERS' "$txt" || true)
observed=$(grep -c '^RESULT: observed' "$txt" || true)
if [ $((as + differs + observed)) -ne "${#CHECKS[@]}" ]; then
    echo "bench/checks/run.sh: $((as + differs + observed)) RESULT lines for ${#CHECKS[@]} checks; nothing written to $out" >&2
    exit 1
fi
{
    echo
    echo "# summary: ${#CHECKS[@]} checks run; $as as the plan expects, $differs differ from the plan, $observed observed only"
} >> "$txt"

mkdir -p "$out"
cp "$txt" "$out/checks.txt"
echo "bench/checks/run.sh: wrote $out/checks.txt ($as as the plan expects, $differs differ, $observed observed only)"
