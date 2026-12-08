#!/usr/bin/env bash
# Stops the guest so /data is kept: sync, shutdown, then QEMU (each step time-limited).
set -euo pipefail
. "$(dirname "$0")/common.sh"

guest_lock

if ! pid=$(guest_pid); then
    rm -f "$GUEST_PIDFILE"
    echo "The guest is not running."
    exit 0
fi

# sync returns before the writes finish (rarely over 5 s), hence the wait; each SSH step gets
# at most 30 s, so QEMU is still stopped below if the guest hangs.
if guest_ssh_within 30 sync; then
    sleep 5
    # The guest closes the SSH connection while shutting down, so SSH's exit code is ignored.
    guest_ssh_within 30 'shutdown -b -q' >/dev/null 2>&1 || true
    # Give the processes time to end (shutdown's own SIGTERM-to-SIGKILL wait).
    sleep 5
else
    echo "warning: SSH did not answer (it is given at most 30 s), so the guest could not sync; data written in the last seconds may be lost" >&2
fi

kill -TERM "$pid" 2>/dev/null || true
for _ in $(seq 1 10); do
    kill -0 "$pid" 2>/dev/null || break
    sleep 1
done
if kill -0 "$pid" 2>/dev/null; then
    echo "warning: QEMU did not exit after SIGTERM; sending SIGKILL" >&2
    kill -KILL "$pid" 2>/dev/null || true
    sleep 1
fi
rm -f "$GUEST_PIDFILE"
echo "Guest stopped."
