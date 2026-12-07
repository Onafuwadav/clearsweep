#!/usr/bin/env bash
# qnx/qnx-test.sh <program...>: copy QNX test programs into the guest and run each one there.
# Each program is a path under build/qnx/ (for example bench/hello). It is copied to the same
# path under $GUEST_WORK_DIR/qnx/ with qnx/deploy.sh, then run with qnx/guest.sh, from that
# folder. A program passes if it exits 0.
# Also copied there first, for tests that start a ClearSweep process: the built processes
# (build/qnx/bin/ -> bin/), the test fixtures (tests/fixtures/ -> tests/fixtures/) and the
# reference focus table (results/reference-focus.csv -> results/, for test_focusd).
# Prints "qnx-test: N passed, M failed" and exits 1 if any failed.
#
# Holds the guest lock for the whole run, so another caller cannot use the guest between the
# copy and the runs.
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
