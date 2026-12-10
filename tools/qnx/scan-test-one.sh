#!/bin/sh
# scan-test-one.sh <conf> <frames> <stacks> <out> fault|resume, in the guest: one test scan.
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

rm -rf "$out"
mkdir -p "$out/log"
. ./loop.sh

# next_pos: the progress file's next_pos, or 0 if there is none yet.
next_pos() {
    v=$(sed -n 's/^next_pos //p' "$out/progress.txt" 2>/dev/null)
    echo "${v:-0}"
}

loop_start || exit 1

if [ "$mode" = fault ]; then
    if ! $(as_type csctl) ./csctl fault -c "$conf" -f "$frames" > "$out/csctl.out" 2>&1; then
        echo "scan-test-one.sh: csctl fault failed" >&2
        cat "$out/csctl.out" >&2
        fail=$((fail + 1))
    elif ! $(as_type scand) ./scand -c "$conf" -f "$frames" -P "$out/progress.txt" -o "$out/log" \
            -r "$RI" -p "$PINGS" > "$out/scand.out" 2>&1; then
        echo "scan-test-one.sh: scand failed" >&2
        tail -5 "$out/scand.out" >&2
        fail=$((fail + 1))
    fi
else
    if ! $(as_type csctl) ./csctl start -c "$conf" -f "$frames" -P "$out/progress.txt" \
            -o "$out/log" -r "$RI" \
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
            if ! $(as_type scand) ./scand -c "$conf" -f "$frames" -P "$out/progress.txt" \
                    -o "$out/log" -r "$RI" -p "$PINGS" > "$out/scand-2.out" 2>&1; then
                echo "scan-test-one.sh: scand (started again) failed" >&2
                tail -5 "$out/scand-2.out" >&2
                fail=$((fail + 1))
            fi
            if ! $(as_type scand) ./scand -c "$conf" -f "$frames" -P "$out/progress.txt" \
                    -o "$out/log" -r "$RI" -p "$PINGS" > "$out/scand-again.out" 2>&1; then
                echo "scan-test-one.sh: scand on the complete scan failed" >&2
                cat "$out/scand-again.out" >&2
                fail=$((fail + 1))
            fi
        fi
    fi
fi

loop_stop
rm -f "/dev/shmem$PINGS"
if [ "$fail" -ne 0 ]; then
    echo "scan-test-one.sh: $fail failure(s)" >&2
    exit 1
fi
exit 0
