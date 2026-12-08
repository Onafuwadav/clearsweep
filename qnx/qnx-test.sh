#!/usr/bin/env bash
# qnx-test.sh <program...>: copies QNX test programs into the guest, runs each; 1 if any fail.
set -euo pipefail
. "$(dirname "$0")/common.sh"

[ $# -ge 1 ] || die "usage: qnx/qnx-test.sh <program under build/qnx/...>"
qbuild=$REPO_DIR/build/qnx
for p in "$@"; do
    [ -x "$qbuild/$p" ] || die "not built: build/qnx/$p (run: make qnx)"
done

guest_lock
require_guest_up

gdir=$GUEST_WORK_DIR/qnx
if [ -d "$qbuild/bin" ]; then
    "$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" "$qbuild/bin" >/dev/null
fi
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir/tests" "$REPO_DIR/tests/fixtures" >/dev/null
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir/results" "$REPO_DIR/results/reference-focus.csv" >/dev/null
for p in "$@"; do
    "$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir/$(dirname "$p")" "$qbuild/$p" >/dev/null
done

passed=0
failed=0
for p in "$@"; do
    echo "== $p"
    if "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && './$p'"; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: $p"
    fi
done
echo "qnx-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
