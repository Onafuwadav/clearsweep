#!/bin/sh
# tools/qnx/scan-test-one.sh <config file> <frames folder> <stacks.conf> <out folder> <mode>
# Runs in the QNX guest, from the folder that holds staged, superd, camd, focusd, scand, csctl
# and run-info.txt (tools/scan_test.sh copies them there). One scan of task 13's scan test:
#   1. start superd with -o <out folder>/log: it builds (or reuses) the frame store from
#      <stacks.conf>, creates the ping counters and waits for staged; start staged; wait for
#      /dev/cam0 (camd, started by superd); start focusd. All four write their logs into
#      <out folder>/log, with the counters' name, so every CSV closes with superd's ping count;
#   2. mode "fault": csctl fault -c <config file> arms the config's fault (csctl.fault,
#      csctl.hang_s) in camd for the config's scan position (csctl.fault_scan_pos); then scand
#      runs the whole scan in the foreground;
#      mode "resume": csctl start runs scand in the background; once the progress file says
#      position 6 or later is next, scand is killed with SIGKILL (no chance to save anything);
#      the progress file's next_pos at that moment goes to <out folder>/killed-next-pos.txt.
#      Then scand is started again and runs to the end, and once more after that, when it must
#      say the scan is already complete (its output: <out folder>/scand-again.out);
#   3. stop focusd, superd (which stops camd) and staged with SIGTERM and check each exits 0.
# Every program's output goes to <out folder>/<program>.out.
# Exit code 0 only if scand finished the scan and every program stopped cleanly; otherwise 1.
# (The scan's own checks, lost tiles and fault repeats, are tools/scan_test_check.py's, on the
# host.)
conf=$1
frames=$2
stacks=$3
out=$4
mode=$5
if [ -z "$conf" ] || [ -z "$frames" ] || [ -z "$stacks" ] || [ -z "$out" ] ||
    { [ "$mode" != fault ] && [ "$mode" != resume ]; }; then
    echo "usage: scan-test-one.sh <config file> <frames folder> <stacks.conf> <out folder> fault|resume" >&2
    exit 2
fi
STORE=/cs-scan-test-frames
PINGS=/cs-scan-test-pings
RI=run-info.txt
fail=0

for p in /dev/focus /dev/cam0 /dev/name/local/clearsweep-focusd /dev/name/local/clearsweep-superd; do
    if [ -e "$p" ]; then
        echo "scan-test-one.sh: $p already exists; is another ClearSweep process running?" >&2
        exit 1
    fi
done
rm -rf "$out"
mkdir -p "$out/log"
rm -f "/dev/shmem$PINGS"

# wait_for <path> <pid> <tenths of a second>: wait until <path> exists, while <pid> runs.
wait_for() {
    n=0
    while [ ! -e "$1" ]; do
        n=$((n + 1))
        if [ "$n" -gt "$3" ] || ! kill -0 "$2" 2>/dev/null; then
            return 1
        fi
        sleep 0.1
    done
    return 0
}

# stop_prog <pid> <name>: SIGTERM, wait, check the exit code is 0.
stop_prog() {
    kill "$1" 2>/dev/null
    wait "$1"
    rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "scan-test-one.sh: $2 exited with $rc" >&2
        fail=$((fail + 1))
    fi
}

# next_pos: the progress file's next_pos, or 0 if there is none yet.
next_pos() {
    v=$(sed -n 's/^next_pos //p' "$out/progress.txt" 2>/dev/null)
    echo "${v:-0}"
}

./superd -c "$conf" -f "$frames" -l "$stacks" -s "$STORE" -x ./camd -o "$out/log" -r "$RI" \
    -p "$PINGS" > "$out/superd.out" 2>&1 &
superd=$!
if ! wait_for "/dev/shmem$PINGS" "$superd" 600; then
    echo "scan-test-one.sh: superd did not create its counters" >&2
    cat "$out/superd.out" >&2
    kill "$superd" 2>/dev/null; wait
    exit 1
fi
./staged -c "$conf" -f "$frames" -o "$out/log" -r "$RI" -p "$PINGS" > "$out/staged.out" 2>&1 &
staged=$!
if ! wait_for /dev/cam0 "$superd" 600; then
    echo "scan-test-one.sh: camd did not appear" >&2
    cat "$out/superd.out" "$out/staged.out" >&2
    kill "$superd" 2>/dev/null; sleep 3; kill "$staged" 2>/dev/null; wait
    exit 1
fi
./focusd -c "$conf" -s "$STORE" -o "$out/log" -r "$RI" -p "$PINGS" > "$out/focusd.out" 2>&1 &
focusd=$!
if ! wait_for /dev/name/local/clearsweep-focusd "$focusd" 200; then
    echo "scan-test-one.sh: focusd did not start" >&2
    cat "$out/focusd.out" >&2
    kill "$focusd" "$superd" 2>/dev/null; sleep 3; kill "$staged" 2>/dev/null; wait
    exit 1
fi

if [ "$mode" = fault ]; then
    if ! ./csctl fault -c "$conf" -f "$frames" > "$out/csctl.out" 2>&1; then
        echo "scan-test-one.sh: csctl fault failed" >&2
        cat "$out/csctl.out" >&2
        fail=$((fail + 1))
    elif ! ./scand -c "$conf" -f "$frames" -P "$out/progress.txt" -o "$out/log" -r "$RI" \
            -p "$PINGS" > "$out/scand.out" 2>&1; then
        echo "scan-test-one.sh: scand failed" >&2
        tail -5 "$out/scand.out" >&2
        fail=$((fail + 1))
    fi
else
    if ! ./csctl start -c "$conf" -f "$frames" -P "$out/progress.txt" -o "$out/log" -r "$RI" \
            -p "$PINGS" -x ./scand -L "$out/scand-1.out" > "$out/csctl.out" 2>&1; then
        echo "scan-test-one.sh: csctl start failed" >&2
        cat "$out/csctl.out" >&2
        fail=$((fail + 1))
    else
        pid=$(sed -n 's/^csctl: started scand (pid \([0-9]*\)).*/\1/p' "$out/csctl.out")
        n=0
        while [ "$(next_pos)" -lt 6 ] && [ "$n" -lt 3000 ] && kill -0 "$pid" 2>/dev/null; do
            sleep 0.1
            n=$((n + 1))
        done
        # Kill it mid-tile: a little after the save, so the next tile's call is under way.
        sleep 0.5
        if [ -z "$pid" ] || ! kill -9 "$pid" 2>/dev/null; then
            echo "scan-test-one.sh: scand (pid '$pid') was not running to be killed" >&2
            fail=$((fail + 1))
        else
            sleep 0.5
            next_pos > "$out/killed-next-pos.txt"
            echo "scan-test-one.sh: scand killed with SIGKILL; progress says next_pos $(next_pos)"
            if ! ./scand -c "$conf" -f "$frames" -P "$out/progress.txt" -o "$out/log" -r "$RI" \
                    -p "$PINGS" > "$out/scand-2.out" 2>&1; then
                echo "scan-test-one.sh: scand (started again) failed" >&2
                tail -5 "$out/scand-2.out" >&2
                fail=$((fail + 1))
            fi
            if ! ./scand -c "$conf" -f "$frames" -P "$out/progress.txt" -o "$out/log" -r "$RI" \
                    -p "$PINGS" > "$out/scand-again.out" 2>&1; then
                echo "scan-test-one.sh: scand on the complete scan failed" >&2
                cat "$out/scand-again.out" >&2
                fail=$((fail + 1))
            fi
        fi
    fi
fi

stop_prog "$focusd" focusd
stop_prog "$superd" superd
stop_prog "$staged" staged
rm -f "/dev/shmem$PINGS"
if [ "$fail" -ne 0 ]; then
    echo "scan-test-one.sh: $fail failure(s)" >&2
    exit 1
fi
exit 0
