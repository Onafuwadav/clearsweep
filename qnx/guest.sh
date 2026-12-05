#!/usr/bin/env bash
# qnx/guest.sh '<command>': run one command line in the QNX guest, as root, through SSH.
# Prints the command's output, then "guest.sh: exit code N" on stderr, and exits with N.
# The command runs in the guest's own shell, so pipes, ";" and "&&" work inside the quotes.
# Exit code 255 can also mean SSH itself could not reach the guest.
#
# Waits for, and holds, the guest lock while the command runs, so two callers never use the
# guest at the same time.
set -euo pipefail
. "$(dirname "$0")/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: qnx/guest.sh '<command>'"

guest_lock
require_guest_up

set +e
guest_ssh "$1"
rc=$?
set -e
echo "guest.sh: exit code $rc" >&2
exit "$rc"
