# loop.sh, in the guest: start and stop superd (with camd), staged and focusd. Sourced, never run.
# The caller sets conf, frames, stacks, out, STORE, PINGS, RI and fail first; output goes to
# $out/<name>.out and CSVs to $out/log.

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

# stop_prog <pid> <name>: SIGTERM, then its exit code if this shell started it (non-zero adds 1
# to fail); one another shell started is waited for until it is gone, at most 30 s.
stop_prog() {
    [ -n "$1" ] || return 0
    kill "$1" 2>/dev/null
    wait "$1" 2>/dev/null
    rc=$?
    if [ "$rc" -eq 127 ]; then
        n=0
        while kill -0 "$1" 2>/dev/null && [ "$n" -lt 300 ]; do
            sleep 0.1
            n=$((n + 1))
        done
        if kill -0 "$1" 2>/dev/null; then
            echo "loop.sh: $2 (pid $1) did not stop within 30 s" >&2
            fail=$((fail + 1))
        fi
        return 0
    fi
    if [ "$rc" -ne 0 ]; then
        echo "loop.sh: $2 exited with $rc" >&2
        fail=$((fail + 1))
    fi
}

# loop_start: superd (its counters, the frame store, camd), staged, then focusd, each in the
# background with stdin closed, so an SSH session that starts them can end. Sets superd, staged
# and focusd to their pids; returns 1 after saying why, with anything it started stopped.
loop_start() {
    for p in /dev/focus /dev/cam0 /dev/name/local/clearsweep-focusd \
             /dev/name/local/clearsweep-superd; do
        if [ -e "$p" ]; then
            echo "loop.sh: $p already exists; is another ClearSweep process running?" >&2
            return 1
        fi
    done
    rm -f "/dev/shmem$PINGS"
    ./superd -c "$conf" -f "$frames" -l "$stacks" -s "$STORE" -x ./camd -o "$out/log" -r "$RI" \
        -p "$PINGS" > "$out/superd.out" 2>&1 < /dev/null &
    superd=$!
    if ! wait_for "/dev/shmem$PINGS" "$superd" 600; then
        echo "loop.sh: superd did not create its counters" >&2
        cat "$out/superd.out" >&2
        kill "$superd" 2>/dev/null; wait
        return 1
    fi
    ./staged -c "$conf" -f "$frames" -o "$out/log" -r "$RI" -p "$PINGS" > "$out/staged.out" \
        2>&1 < /dev/null &
    staged=$!
    if ! wait_for /dev/cam0 "$superd" 600; then
        echo "loop.sh: camd did not appear" >&2
        cat "$out/superd.out" "$out/staged.out" >&2
        kill "$superd" 2>/dev/null; sleep 3; kill "$staged" 2>/dev/null; wait
        return 1
    fi
    ./focusd -c "$conf" -s "$STORE" -o "$out/log" -r "$RI" -p "$PINGS" > "$out/focusd.out" \
        2>&1 < /dev/null &
    focusd=$!
    if ! wait_for /dev/name/local/clearsweep-focusd "$focusd" 200; then
        echo "loop.sh: focusd did not start" >&2
        cat "$out/focusd.out" >&2
        kill "$focusd" "$superd" 2>/dev/null; sleep 3; kill "$staged" 2>/dev/null; wait
        return 1
    fi
    return 0
}

# loop_stop: focusd, superd (which stops camd), then staged, as loop_start started them.
loop_stop() {
    stop_prog "$focusd" focusd
    stop_prog "$superd" superd
    stop_prog "$staged" staged
}
