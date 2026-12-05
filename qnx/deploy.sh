#!/usr/bin/env bash
# qnx/deploy.sh [-d <guest folder>] <files or folders...>: copy files into the QNX guest.
# The default guest folder is $GUEST_WORK_DIR (qnx/config.sh), on the persistent /data
# partition; it is created if missing. Folders are copied with everything in them; file modes
# (so "executable") are kept.
#
# Waits for, and holds, the guest lock while copying.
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
