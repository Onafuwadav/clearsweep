#!/usr/bin/env bash
# watchdog.sh [-m min] [-g n] [-c s] -d <text> -- <cmd>: restarts a stuck guest and its work.
set -euo pipefail
. "$(dirname "$0")/common.sh"

# Defaults: restart after 10 min with no new console line; give up after 6 restarts, so a run
# that kills the guest every time cannot loop all night; look every 15 s.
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
say "watching $(show_path "$GUEST_SERIAL_LOG"): restart after $minutes min without a new line, or if QEMU dies; finished when the console prints '$done_text'"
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
