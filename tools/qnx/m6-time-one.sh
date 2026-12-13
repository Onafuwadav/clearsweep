#!/bin/sh
# m6-time-one.sh <conf> <frames> <stacks> <out>, in the guest: superd loads the store, m6_time runs.
conf=$1
frames=$2
stacks=$3
out=$4
if [ -z "$conf" ] || [ -z "$frames" ] || [ -z "$stacks" ] || [ -z "$out" ]; then
    echo "usage: m6-time-one.sh <config file> <frames folder> <stacks.conf> <out folder>" >&2
    exit 2
fi
STORE=/cs-m6-time-frames
PINGS=/cs-m6-time-pings
fail=0

for p in /dev/focus /dev/cam0; do
    if [ -e "$p" ]; then
        echo "m6-time-one.sh: $p already exists; is another staged or camd running?" >&2
        exit 1
    fi
done
rm -rf "$out"
mkdir -p "$out"
rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
# A stand-in ping counter (8 zero bytes): superd runs with -n and sends no pings.
dd if=/dev/zero of="/dev/shmem$PINGS" bs=8 count=1 2>/dev/null || {
    echo "m6-time-one.sh: cannot make the ping counter /dev/shmem$PINGS" >&2
    exit 1
}

# wait_for <path> <pid> <seconds>: wait until <path> exists, while <pid> runs.
wait_for() {
    n=0
    while [ ! -e "$1" ]; do
        n=$((n + 1))
        if [ "$n" -gt "$3" ] || ! kill -0 "$2" 2>/dev/null; then
            return 1
        fi
        sleep 1
    done
    return 0
}

# stop_prog <pid> <name>: SIGTERM, wait, check the exit code is 0.
stop_prog() {
    kill "$1" 2>/dev/null
    wait "$1"
    rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "m6-time-one.sh: $2 exited with $rc" >&2
        fail=$((fail + 1))
    fi
}

# staged and camd as in the time-per-tile run: superd starts camd only once the store is ready,
# so /dev/cam0 appearing means the store can be mapped. Both stay idle while m6_time runs.
./staged -c "$conf" -f "$frames" &
staged=$!
if ! wait_for /dev/focus "$staged" 20; then
    echo "m6-time-one.sh: staged did not start" >&2
    kill "$staged" 2>/dev/null; wait
    rm -f "/dev/shmem$PINGS"
    exit 1
fi
./superd -c "$conf" -f "$frames" -l "$stacks" -s "$STORE" -x ./camd -n &
superd=$!
if ! wait_for /dev/cam0 "$superd" 300; then
    echo "m6-time-one.sh: camd did not appear" >&2
    kill "$superd" "$staged" 2>/dev/null; wait
    rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
    exit 1
fi

if ! ./m6_time -c "$conf" -s "$STORE" -r run-info.txt -p "$PINGS" -o "$out"; then
    echo "m6-time-one.sh: m6_time failed" >&2
    fail=$((fail + 1))
fi

stop_prog "$superd" superd
stop_prog "$staged" staged
rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
if [ "$fail" -ne 0 ]; then
    echo "m6-time-one.sh: $fail failure(s)" >&2
    exit 1
fi
exit 0
