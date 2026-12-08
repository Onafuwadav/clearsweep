#!/usr/bin/env bash
# run.sh <folder>: every QNX behaviour check in the guest -> stamped checks.txt, all or none.
set -euo pipefail
. "$(dirname "$0")/../../qnx/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: bench/checks/run.sh <output folder>"
out=$1
# The checks, run in this order.
CHECKS=(check_fixed_priority check_runmask check_priority_range check_unblock
        check_open_timeout check_server_death check_shm_survives)

qbuild=$REPO_DIR/build/qnx
for c in "${CHECKS[@]}"; do
    [ -x "$qbuild/bench/checks/$c" ] || die "not built: build/qnx/bench/checks/$c (run: make qnx)"
done
# The stamp's commit must be the code that ran: build and run-info from HEAD, no changes
# outside results/ (left out so one target's results do not block the next).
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
