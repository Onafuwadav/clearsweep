#!/usr/bin/env bash
# demo.sh start [crash] | stop: the dashboard demo in the guest, served at 127.0.0.1:GUEST_HTTP_PORT.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

usage() {
    die "usage: tools/demo.sh start [crash] <frames folder> | stop"
}
[ $# -ge 1 ] || usage
cmd=$1
gdir=$GUEST_WORK_DIR/demo
qbuild=$REPO_DIR/build/qnx

case "$cmd" in
start)
    fault=
    if [ "${2:-}" = crash ]; then
        fault=crash
        shift
    fi
    [ $# -eq 2 ] && [ -n "$2" ] || usage
    frames=$2
    for p in bin/staged bin/superd bin/camd bin/focusd bin/scand bin/csctl bin/httpd; do
        [ -x "$qbuild/$p" ] || die "not built: build/qnx/$p (run: make qnx)"
    done
    [ -f "$frames/index.txt" ] || die "no index.txt in '$frames'"
    [ -f "$qbuild/run-info.txt" ] || die "no build/qnx/run-info.txt (run: make run-info)"

    guest_lock
    if ! guest_pid >/dev/null; then
        "$QNX_SCRIPT_DIR/start-guest.sh"
    fi
    pid=$(guest_pid) || die "the guest is not running"
    # QEMU's arguments are NUL-separated in /proc; the forward must be there for a browser.
    if ! tr '\0' '\n' < "/proc/$pid/cmdline" |
            grep -q "hostfwd=tcp:127.0.0.1:$GUEST_HTTP_PORT-:8080"; then
        die "the guest was started without the forward to 127.0.0.1:$GUEST_HTTP_PORT; restart it: make guest-stop && make guest-start"
    fi

    "$QNX_SCRIPT_DIR/deploy-frames.sh" "$frames" "$REPO_DIR/src/superd/stacks.conf"
    "$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir" \
        "$qbuild/bin/staged" "$qbuild/bin/superd" "$qbuild/bin/camd" "$qbuild/bin/focusd" \
        "$qbuild/bin/scand" "$qbuild/bin/csctl" "$qbuild/bin/httpd" "$qbuild/run-info.txt" \
        "$REPO_DIR/tools/qnx/loop.sh" "$REPO_DIR/tools/qnx/demo-one.sh" \
        "$REPO_DIR/tools/qnx/demo.conf" >/dev/null
    "$QNX_SCRIPT_DIR/deploy.sh" -d "$gdir/dashboard" "$REPO_DIR/dashboard/index.html" >/dev/null
    "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' && sh demo-one.sh start '$GUEST_WORK_DIR/frames' \
        '$GUEST_WORK_DIR/stacks.conf' $fault" || die "the demo did not start"
    echo "Open http://127.0.0.1:$GUEST_HTTP_PORT"
    ;;
stop)
    [ $# -eq 1 ] || usage
    guest_lock
    require_guest_up
    "$QNX_SCRIPT_DIR/guest.sh" "cd '$gdir' 2>/dev/null && sh demo-one.sh stop" ||
        die "the demo did not stop cleanly"
    ;;
*)
    usage
    ;;
esac
