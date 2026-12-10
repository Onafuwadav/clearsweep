#!/usr/bin/env bash
# secpol_test.sh <frames>: on the running secpol guest, shows each refusal the policy makes.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: tools/secpol_test.sh <frames folder>"
frames=$1
[ "$GUEST_DIR" != "$MAIN_GUEST_DIR" ] ||
    die "the measurement guest has no policy; run: make secpol-test"
qbuild=$REPO_DIR/build/qnx
for p in bin/staged tools/qnx/secpol_probe; do
    [ -x "$qbuild/$p" ] || die "not built: build/qnx/$p (run: make qnx)"
done
[ -f "$frames/index.txt" ] || die "no index.txt in '$frames'"

guest_lock
require_guest_up
"$QNX_SCRIPT_DIR/deploy-frames.sh" "$frames" "$REPO_DIR/src/superd/stacks.conf"
gdir=$GUEST_WORK_DIR/secpol-test
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" "$qbuild/bin/staged" "$qbuild/tools/qnx/secpol_probe" \
    "$REPO_DIR/tools/qnx/secpol-test-one.sh" "$REPO_DIR/tools/qnx/demo.conf" >/dev/null
"$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && sh secpol-test-one.sh '$GUEST_WORK_DIR/frames'" ||
    die "a case did not end as the policy says"
