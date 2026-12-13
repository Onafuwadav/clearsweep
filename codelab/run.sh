#!/usr/bin/env bash
# run.sh <step 1-5>...: starts the guest if needed, copies the codelab programs in, runs each step.
# Prints each step's output, then one verdict line per step; exits 1 if any was not as expected.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -ge 1 ] || die "usage: codelab/run.sh <step 1-5>..."
for s in "$@"; do
    case "$s" in [1-5]) ;; *) die "steps are 1 to 5, not '$s'" ;; esac
done
qbuild=$REPO_DIR/build/qnx/codelab
PROGS=(message inversion fixed_server deadline)
files=()
for p in "${PROGS[@]}"; do
    [ -x "$qbuild/$p" ] || die "not built: build/qnx/codelab/$p (run: make codelab)"
    files+=("$qbuild/$p")
done

# The command line that runs step $1 in the guest's codelab folder.
step_cmd() {
    case "$1" in
        1) echo "./message" ;;
        2) echo "./inversion fixed" ;;
        3) echo "./inversion inherit" ;;
        4) echo "./fixed_server" ;;
        5) echo "./deadline" ;;
    esac
}

guest_lock
if ! guest_pid >/dev/null; then
    "$QNX_SCRIPT_DIR/start-guest.sh"
fi
gdir=$GUEST_WORK_DIR/codelab
# Removed first: a program that has only just exited can still hold its file busy, so copying over
# it fails, while removing it never does. scp's own errors would name host folders, so are hidden.
guest_ssh "rm -rf '$gdir'" || die "could not clear the guest's codelab folder"
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" "${files[@]}" >/dev/null 2>&1 ||
    die "copying the codelab programs into the guest failed"

log=$REPO_DIR/build/codelab
mkdir -p "$log"
summary=()
failed=0
for s in "$@"; do
    echo "== step $s: $(step_cmd "$s")"
    set +e
    # guest.sh adds its own "exit code" line on stderr; the step's exit code is kept instead.
    "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && $(step_cmd "$s")" 2>&1 |
        grep -v '^guest.sh: exit code ' | tee "$log/step-$s.txt"
    rc=${PIPESTATUS[0]}
    set -e
    verdict=$(grep '^verdict: ' "$log/step-$s.txt" | tail -n 1 || true)
    if [ "$rc" -ne 0 ] || [ -z "$verdict" ]; then
        failed=$((failed + 1))
        [ -n "$verdict" ] || verdict="verdict: NOT as expected: no verdict line (exit code $rc)"
    fi
    summary+=("step $s: ${verdict#verdict: }")
done

echo
printf '%s\n' "${summary[@]}"
echo "codelab: $(( $# - failed )) of $# step(s) as expected; the guest is left running" \
     "(make guest-stop)"
[ "$failed" -eq 0 ]
