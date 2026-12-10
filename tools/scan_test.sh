#!/usr/bin/env bash
# scan_test.sh <out> <frames>: 8 test scans (faults, resume, drift) in the guest, then their checks.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 2 ] && [ -n "$1" ] && [ -n "$2" ] ||
    die "usage: tools/scan_test.sh <output folder> <frames folder>"
out=$1
frames=$2
case "$out" in
    results|results/*|*/results|*/results/*) die "scan_test.sh never writes under results/" ;;
esac
SCANS="crash hang_before hang_holding resume drift_meas_on drift_meas_off drift_stress_on drift_stress_off"

qbuild=$REPO_DIR/build/qnx
for p in bin/staged bin/superd bin/camd bin/focusd bin/scand bin/csctl; do
    [ -x "$qbuild/$p" ] || die "not built: build/qnx/$p (run: make qnx)"
done
[ -f "$frames/index.txt" ] || die "no index.txt in '$frames'"
[ -f "$qbuild/run-info.txt" ] || die "no build/qnx/run-info.txt (run: make run-info)"

guest_lock
require_guest_up

"$QNX_SCRIPT_DIR/deploy-frames.sh" "$frames" "$REPO_DIR/src/superd/stacks.conf"

gdir=$GUEST_WORK_DIR/scan-test
files=("$qbuild/bin/staged" "$qbuild/bin/superd" "$qbuild/bin/camd" "$qbuild/bin/focusd"
       "$qbuild/bin/scand" "$qbuild/bin/csctl" "$qbuild/run-info.txt"
       "$REPO_DIR/tools/qnx/scan-test-one.sh" "$REPO_DIR/tools/qnx/loop.sh")
for s in $SCANS; do
    files+=("$REPO_DIR/tools/qnx/scan-test-$s.conf")
done
"$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" "${files[@]}" >/dev/null
"$QNX_SCRIPT_DIR/guest.sh" "rm -rf '$gdir/out' && mkdir -p '$gdir/out'" >/dev/null

failed=0
for s in $SCANS; do
    mode=fault
    [ "$s" = resume ] && mode=resume
    echo "== scan $s ($mode)"
    if ! "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && sh scan-test-one.sh scan-test-$s.conf \
            '$GUEST_WORK_DIR/frames' '$GUEST_WORK_DIR/stacks.conf' 'out/$s' $mode"; then
        echo "tools/scan_test.sh: the $s scan failed" >&2
        failed=$((failed + 1))
    fi
done

# The scans share one frame store; remove it, so it does not keep the store's size of the
# guest's memory (/dev/shmem is RAM).
"$QNX_SCRIPT_DIR/guest.sh" "rm -f /dev/shmem/cs-scan-test-frames" >/dev/null

rm -rf "$out"
mkdir -p "$out"
# scp -r: copy the guest's run folders, every file in them, to the host.
if ! scp -rpq "${SSH_COMMON_OPTS[@]}" -P "$GUEST_SSH_PORT" "root@127.0.0.1:$gdir/out/." "$out/"; then
    echo "tools/scan_test.sh: could not copy the run folders from the guest" >&2
    failed=$((failed + 1))
else
    echo "tools/scan_test.sh: run folders copied to $(show_path "$out")"
fi

if ! python3 "$REPO_DIR/tools/check_results.py" "$out"; then
    echo "tools/scan_test.sh: CSVs failed tools/check_results.py" >&2
    failed=$((failed + 1))
fi
if ! python3 "$REPO_DIR/tools/scan_test_check.py" "$out" --frames "$frames"; then
    failed=$((failed + 1))
fi
if [ "$failed" -ne 0 ]; then
    echo "tools/scan_test.sh: $failed failure(s)" >&2
    exit 1
fi
echo "tools/scan_test.sh: all scans passed"
