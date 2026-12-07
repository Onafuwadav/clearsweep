#!/usr/bin/env bash
# qnx/watchdog.sh: keep an unattended run in the QNX guest going (task 14; docs/plan.md, "One
# stuck run cannot waste a night").
#
#   qnx/watchdog.sh [-m <minutes>] [-g <restarts>] [-c <seconds>] -d <finished text> -- <start command>...
#
#   -m  restart the guest if its serial console (~/clearsweep-qnx/serial.log) shows no new line
#       for this many minutes (default 10, the plan's figure).
#   -g  give up (exit 1) after this many restarts (default 6), so a run that kills the guest
#       every time cannot loop all night.
#   -c  how often to look, in seconds (default 15).
#   -d  the line that means the work is finished (for tools/run_matrix: "run_matrix: finished:").
#       Only lines the console printed after the start command ran count.
#   <start command>  a host command that starts the work in the guest and returns at once
#       (tools/matrix.sh launch ...). It is run once at the start, and again after every
#       restart; tools/run_matrix then skips the configs that already finished.
#
# What it does:
#   1. Takes the guest lock and keeps it until it ends, so no other script uses the guest
#      meanwhile (the scripts it calls see the lock is held and do not wait for themselves).
#   2. Starts the guest if it is not running, then runs the start command.
#   3. Every -c seconds: if the console has printed the -d line since the start command ran,
#      exit 0. If QEMU is no longer running, or the console's size has not changed for -m
#      minutes, restart the guest: qnx/stop-guest.sh (sync and shut down if SSH still answers,
#      otherwise just stop QEMU), qnx/start-guest.sh, then the start command again.
#   Each event is printed with the time, and appended to ~/clearsweep-qnx/watchdog.log.
#
# Exit code 0 when the work printed its finished line; 1 if it gave up.
set -euo pipefail
. "$(dirname "$0")/common.sh"

minutes=10
max_restarts=6
check_s=15
done_text=
while getopts "m:g:c:d:" opt; do
    case $opt in
        m) minutes=$OPTARG ;;
        g) max_restarts=$OPTARG ;;
        c) check_s=$OPTARG ;;
        d) done_text=$OPTARG ;;
        *) die "usage: qnx/watchdog.sh [-m min] [-g restarts] [-c s] -d <finished text> -- <command>..." ;;
    esac
done
shift $((OPTIND - 1))
[ "${1:-}" = "--" ] && shift
[ -n "$done_text" ] && [ $# -gt 0 ] ||
    die "usage: qnx/watchdog.sh [-m min] [-g restarts] [-c s] -d <finished text> -- <command>..."
for v in "$minutes" "$max_restarts" "$check_s"; do
    [[ $v =~ ^[0-9]+$ ]] && [ "$v" -gt 0 ] || die "-m, -g and -c take whole numbers above 0"
done

WLOG=$GUEST_DIR/watchdog.log
say() {
    local line
    line="$(date '+%Y-%m-%d %H:%M:%S') watchdog: $*"
    echo "$line"
    echo "$line" >> "$WLOG"
}

size_of() { stat -c %s "$GUEST_SERIAL_LOG" 2>/dev/null || echo 0; }

guest_lock

# start_work: run the start command; remember where the console was, so only later lines count.
start_work() {
    offset=$(size_of)
    last_size=$offset
    last_change=$SECONDS
    if "$@"; then
        say "start command ran: $*"
    else
        say "start command FAILED (exit $?): $*; will restart the guest if the console stays silent"
    fi
}

if ! guest_pid >/dev/null; then
    say "the guest is not running; starting it"
    "$QNX_SCRIPT_DIR/start-guest.sh"
fi
say "watching $GUEST_SERIAL_LOG: restart after $minutes min without a new line, or if QEMU dies; finished when the console prints '$done_text'"
start_work "$@"
restarts=0
while :; do
    sleep "$check_s"
    size=$(size_of)
    if [ "$size" -lt "$offset" ]; then
        offset=0          # a new console file (the guest was restarted by someone else)
    fi
    if tail -c +"$((offset + 1))" "$GUEST_SERIAL_LOG" 2>/dev/null | grep -qF -- "$done_text"; then
        say "finished: the console printed '$done_text' ($restarts restart(s))"
        exit 0
    fi
    if [ "$size" != "$last_size" ]; then
        last_size=$size
        last_change=$SECONDS
    fi
    reason=
    if ! guest_pid >/dev/null; then
        reason="QEMU is not running"
    elif (( SECONDS - last_change >= minutes * 60 )); then
        reason="no new console line for $minutes min"
    fi
    [ -z "$reason" ] && continue
    if [ "$restarts" -ge "$max_restarts" ]; then
        say "$reason; already restarted $restarts times: giving up"
        exit 1
    fi
    restarts=$((restarts + 1))
    say "$reason: restarting the guest (restart $restarts of at most $max_restarts)"
    "$QNX_SCRIPT_DIR/stop-guest.sh" || say "stop-guest.sh failed (exit $?)"
    if ! "$QNX_SCRIPT_DIR/start-guest.sh"; then
        say "start-guest.sh failed; trying again at the next check"
        offset=0
        last_size=$(size_of)
        last_change=$SECONDS
        continue
    fi
    start_work "$@"
done
