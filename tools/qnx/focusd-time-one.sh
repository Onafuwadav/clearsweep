#!/bin/sh
# tools/qnx/focusd-time-one.sh <config file> <frames folder> <stacks.conf> <out folder> <tiles>
# Runs in the QNX guest, from the folder that holds staged, superd, camd, focusd, af_client and
# run-info.txt (tools/focusd_time.sh copies them there). One time-per-tile run:
#   1. make the stand-in ping counter (8 zero bytes in /dev/shmem; superd's real counter is
#      task 13; the config's comment says so, so it travels in the stamp), start staged and
#      wait for /dev/focus;
#   2. start superd, which builds the frame store from <stacks.conf> and starts camd; wait for
#      /dev/cam0;
#   3. start focusd with -o <out folder>, so it writes focusd-frame.csv and focusd-sweep.csv;
#   4. for each tile in <tiles> (blank-separated numbers) and each method, run af_client: move
#      the stage to the tile and z to the tile's stack middle (-z), wait until it has arrived,
#      then one AUTOFOCUS request over the whole stack. The moves are outside the request, so
#      outside focusd's timing, and every method starts from the same height
#      (docs/notes/decisions.md, "Time-per-tile runs start every method from the same place");
#   5. stop focusd, superd (which stops camd) and staged with SIGTERM and check their exit codes.
# Exit code 0 only if every af_client call got a reply other than ERROR and every program
# stopped cleanly; otherwise 1.
conf=$1
frames=$2
stacks=$3
out=$4
tiles=$5
if [ -z "$conf" ] || [ -z "$frames" ] || [ -z "$stacks" ] || [ -z "$out" ] || [ -z "$tiles" ]; then
    echo "usage: focusd-time-one.sh <config file> <frames folder> <stacks.conf> <out folder> <tiles>" >&2
    exit 2
fi
METHODS="clearsweep flowb flowb_ramps stopgo"
STORE=/cs-focusd-time-frames
PINGS=/cs-focusd-time-pings
fail=0

for p in /dev/focus /dev/cam0; do
    if [ -e "$p" ]; then
        echo "focusd-time-one.sh: $p already exists; is another staged or camd running?" >&2
        exit 1
    fi
done
rm -rf "$out"
mkdir -p "$out"
rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
dd if=/dev/zero of="/dev/shmem$PINGS" bs=8 count=1 2>/dev/null || {
    echo "focusd-time-one.sh: cannot make the ping counter /dev/shmem$PINGS" >&2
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
        echo "focusd-time-one.sh: $2 exited with $rc" >&2
        fail=$((fail + 1))
    fi
}

./staged -c "$conf" -f "$frames" &
staged=$!
if ! wait_for /dev/focus "$staged" 20; then
    echo "focusd-time-one.sh: staged did not start" >&2
    kill "$staged" 2>/dev/null; wait
    rm -f "/dev/shmem$PINGS"
    exit 1
fi
./superd -c "$conf" -f "$frames" -l "$stacks" -s "$STORE" -x ./camd -n &
superd=$!
if ! wait_for /dev/cam0 "$superd" 300; then
    echo "focusd-time-one.sh: camd did not appear" >&2
    kill "$superd" "$staged" 2>/dev/null; wait
    rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
    exit 1
fi
./focusd -c "$conf" -s "$STORE" -o "$out" -r run-info.txt -p "$PINGS" &
focusd=$!
n=0
while [ ! -e /dev/name/local/clearsweep-focusd ]; do
    n=$((n + 1))
    if [ "$n" -gt 20 ] || ! kill -0 "$focusd" 2>/dev/null; then
        echo "focusd-time-one.sh: focusd did not start" >&2
        kill "$focusd" "$superd" "$staged" 2>/dev/null; wait
        rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
        exit 1
    fi
    sleep 1
done

for t in $tiles; do
    for m in $METHODS; do
        if ! ./af_client -f "$frames" -t "$t" -m "$m" -z; then
            echo "focusd-time-one.sh: af_client failed on tile $t, $m" >&2
            fail=$((fail + 1))
        fi
    done
done

stop_prog "$focusd" focusd
stop_prog "$superd" superd
stop_prog "$staged" staged
rm -f "/dev/shmem$STORE" "/dev/shmem$PINGS"
if [ "$fail" -ne 0 ]; then
    echo "focusd-time-one.sh: $fail failure(s)" >&2
    exit 1
fi
exit 0
