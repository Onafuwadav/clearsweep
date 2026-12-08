#!/usr/bin/env bash
# guest.sh '<command>': runs one command line in the guest as root over SSH; exits with its code.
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
