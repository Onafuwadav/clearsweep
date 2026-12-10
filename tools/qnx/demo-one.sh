#!/bin/sh
# demo-one.sh start <frames> <stacks> [crash] | stop, in the guest: the dashboard demo's processes.
cmd=$1
frames=$2
stacks=$3
fault=$4
conf=demo.conf
out=run
STORE=/cs-demo-frames
PINGS=/cs-demo-pings
RI=run-info.txt
fail=0
. ./loop.sh

# stop_all: every process the demo started, newest first, then its shared memory.
stop_all() {
    stop_prog "$scand" scand
    stop_prog "$httpd" httpd
    loop_stop
    rm -f "$out/pids" "/dev/shmem$STORE" "/dev/shmem$PINGS"
}

case "$cmd" in
start)
    if [ -z "$frames" ] || [ -z "$stacks" ] || { [ -n "$fault" ] && [ "$fault" != crash ]; }; then
        echo "usage: demo-one.sh start <frames folder> <stacks.conf> [crash]" >&2
        exit 2
    fi
    if [ -f "$out/pids" ]; then
        echo "demo-one.sh: a demo is already running; stop it first (make demo-stop)" >&2
        exit 1
    fi
    rm -rf "$out"
    mkdir -p "$out/log"
    loop_start || exit 1
    $(as_type httpd) ./httpd -d dashboard -P "$out/progress.txt" -L "$out/log" \
        -p "$PINGS" > "$out/httpd.out" 2>&1 < /dev/null &
    httpd=$!
    n=0
    while ! grep -q '^httpd: ready' "$out/httpd.out" 2>/dev/null; do
        n=$((n + 1))
        if [ "$n" -gt 50 ] || ! kill -0 "$httpd" 2>/dev/null; then
            echo "demo-one.sh: httpd did not start" >&2
            cat "$out/httpd.out" >&2
            fail=$((fail + 1))
            break
        fi
        sleep 0.1
    done
    if [ "$fail" -eq 0 ] && [ "$fault" = crash ]; then
        # The scan test's crash: camd aborts mid-sweep on scan position 10; superd restarts it.
        if ! $(as_type csctl) ./csctl fault crash -t 10 -f "$frames" > "$out/csctl-fault.out" \
                2>&1; then
            echo "demo-one.sh: csctl fault crash failed" >&2
            cat "$out/csctl-fault.out" >&2
            fail=$((fail + 1))
        fi
    fi
    if [ "$fail" -eq 0 ]; then
        if $(as_type csctl) ./csctl start -c "$conf" -f "$frames" -P "$out/progress.txt" \
                -o "$out/log" -r "$RI" \
                -p "$PINGS" -x ./scand -L "$out/scand.out" > "$out/csctl.out" 2>&1; then
            scand=$(sed -n 's/^csctl: started scand (pid \([0-9]*\)).*/\1/p' "$out/csctl.out")
        else
            echo "demo-one.sh: csctl start failed" >&2
            cat "$out/csctl.out" >&2
            fail=$((fail + 1))
        fi
    fi
    echo "superd=$superd staged=$staged focusd=$focusd httpd=$httpd scand=$scand" > "$out/pids"
    if [ "$fail" -ne 0 ]; then
        stop_all
        exit 1
    fi
    echo "demo-one.sh: started superd, staged, focusd, httpd and a 20-tile scan${fault:+ with a camd crash armed at scan position 10}"
    ;;
stop)
    if [ ! -f "$out/pids" ]; then
        echo "demo-one.sh: no demo is running"
        exit 0
    fi
    # The file this script wrote at start: plain name=pid assignments.
    . "./$out/pids"
    stop_all
    if [ "$fail" -ne 0 ]; then
        echo "demo-one.sh: $fail process(es) did not stop cleanly" >&2
        exit 1
    fi
    echo "demo-one.sh: stopped"
    ;;
*)
    echo "usage: demo-one.sh start <frames folder> <stacks.conf> [crash] | stop" >&2
    exit 2
    ;;
esac
exit 0
