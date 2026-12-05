#!/usr/bin/env bash
# qnx/stop-guest.sh: stop the QNX guest so that what was written to /data is kept.
#
# Steps:
#   1. In the guest, run "sync": it tells the filesystem to write all cached data to disk.
#      Its page in the SDP (Utilities Reference, "sync",
#      com.qnx.doc.neutrino.utilities/topic/s/sync.html) says it returns before the writing is
#      finished and that this rarely takes more than four to five seconds, so we wait 5 s.
#   2. In the guest, run "shutdown -b -q" (Utilities Reference, "shutdown",
#      com.qnx.doc.neutrino.utilities/topic/s/shutdown.html): an orderly shutdown that asks
#      every process to end (SIGTERM, then SIGKILL if it does not), -b = do not reboot,
#      -q = quiet. QEMU itself keeps running after this, so:
#   3. Ask QEMU to exit (SIGTERM), and kill it (SIGKILL) only if it has not exited after 10 s.
# Steps 1 and 2 each get at most 30 s (timeout 30), so QEMU is stopped in step 3 even if the
# guest hangs. If SSH does not answer, steps 1 and 2 are skipped and a warning is printed.
set -euo pipefail
. "$(dirname "$0")/common.sh"

guest_lock

if ! pid=$(guest_pid); then
    rm -f "$GUEST_PIDFILE"
    echo "The guest is not running."
    exit 0
fi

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
