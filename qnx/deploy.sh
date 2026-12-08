#!/usr/bin/env bash
# deploy.sh [-d <guest folder>] <files...>: copies files into the guest, keeping modes.
set -euo pipefail
. "$(dirname "$0")/common.sh"

dest=$GUEST_WORK_DIR
if [ "${1:-}" = -d ]; then
    [ $# -ge 2 ] || die "usage: qnx/deploy.sh [-d <guest folder>] <files...>"
    dest=$2
    shift 2
fi
[ $# -ge 1 ] || die "usage: qnx/deploy.sh [-d <guest folder>] <files...>"
case "$dest" in
    /*) ;;
    *) die "the guest folder must be an absolute path, not '$dest'" ;;
esac
for f in "$@"; do
    [ -e "$f" ] || die "no such file: $f"
done

guest_lock
require_guest_up

guest_ssh "mkdir -p '$dest'" || die "could not create $dest in the guest"
guest_scp_to "$dest/" "$@" || die "copy into the guest failed"
echo "Copied $# item(s) to the guest's $dest"
