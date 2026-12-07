#!/usr/bin/env bash
# tools/scan_test.sh <output folder> <frames folder>: task 13's scan test in the QNX guest
# (make scan-test, into build/scan-test; never results/).
#
# Eight 20-tile blood scans, each with superd, staged, camd, focusd and scand running as a scan
# runs them, every log written (tools/qnx/scan-test-one.sh):
#   crash, hang_before, hang_holding   csctl arms that fault in camd for scan position 10
#                                      (tools/qnx/scan-test-<fault>.conf), then scand runs the
#                                      scan;
#   resume                             csctl starts scand; it is killed with SIGKILL once
#                                      position 6 or later is next, started again, and run once
#                                      more on the finished scan;
#   drift_meas_on, drift_meas_off      no fault (csctl.fault = none arms nothing); the measurement
#                                      drift (staged's default 0.001 um/s) and the settings and seed
#                                      of configs/m2-clearsweep-backlash-on-r1.conf;
#                                      scand.drift_tracking on, then off (task 24);
#   drift_stress_on, drift_stress_off  the same at staged.drift_um_s 0.01, seed 10: a labelled
#                                      stress test, not the measurement value.
# Then the run folders are copied to <output folder>/<scan>/, tools/check_results.py checks
# every CSV's stamp and columns, and tools/scan_test_check.py checks the scans: 0 lost tiles,
# exactly 1 fault repeat per fault, the fault log's fault, camera-back and resume times, and the
# resume at the first unfinished tile; for the drift scans, the offset rule replayed on scand's
# rows, and for the stress pair the later sweep centres following the drift staged measured and
# fewer out-of-stack frames with tracking on than off; for all four, the out-of-stack counts and
# first and last sweep centres are printed. It takes about twenty minutes.
#
# Run first: make qnx && make run-info (guest running: make guest-start). The stamp's commit is
# build/qnx/run-info.txt's. It copies the frames folder into the guest with
# qnx/deploy-frames.sh (which copies nothing if the guest already holds that folder).
# Exit code 0 only if every scan ran and every check passed.
#
# The scans share one frame store, /cs-scan-test-frames, removed at the end.
# Holds the guest lock for the whole run.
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
       "$REPO_DIR/tools/qnx/scan-test-one.sh")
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

# The four scans shared one frame store; remove it, so it does not keep about 500 MB of the
# guest's memory (/dev/shmem is RAM).
"$QNX_SCRIPT_DIR/guest.sh" "rm -f /dev/shmem/cs-scan-test-frames" >/dev/null

rm -rf "$out"
mkdir -p "$out"
# scp -r: copy the guest's run folders, every file in them, to the host.
if ! scp -rpq "${SSH_COMMON_OPTS[@]}" -P "$GUEST_SSH_PORT" "root@127.0.0.1:$gdir/out/." "$out/"; then
    echo "tools/scan_test.sh: could not copy the run folders from the guest" >&2
    failed=$((failed + 1))
fi
echo "tools/scan_test.sh: run folders copied to $out"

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
