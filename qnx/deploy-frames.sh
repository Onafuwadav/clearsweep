#!/usr/bin/env bash
# qnx/deploy-frames.sh <frames folder> <stacks.conf>: copy the converted frames folder and the
# stack list into the QNX guest's data area, for superd to load into the frame store.
#
#   <frames folder>  the folder tools/convert.py wrote (index.txt and one folder per stack)
#   <stacks.conf>    the list of stacks superd loads (src/superd/stacks.conf)
#
# In the guest they become $GUEST_WORK_DIR/frames/ and $GUEST_WORK_DIR/stacks.conf
# ($GUEST_WORK_DIR is in qnx/config.sh, on the persistent /data partition).
#
# The frames are copied once. After a copy the script leaves a marker file,
# frames/.deployed, holding a fingerprint of the host folder: a SHA-256 of index.txt and of the
# list of every file's size and path. When the guest's marker matches the host folder, nothing
# is copied again. A changed folder is copied in full into frames.new/, checked (same number
# of files and bytes as the host), and only then put in place of the old frames/, so a copy
# that stops half way never looks complete. stacks.conf is small and is copied every time.
#
# Waits for, and holds, the guest lock while it works.
set -euo pipefail
. "$(dirname "$0")/common.sh"

[ $# -eq 2 ] || die "usage: qnx/deploy-frames.sh <frames folder> <stacks.conf>"
frames=$1
stacks=$2
[ -f "$frames/index.txt" ] || die "no index.txt in '$frames' (run tools/convert.py first)"
[ -f "$stacks" ] || die "no such file: $stacks"

dest=$GUEST_WORK_DIR
case "$dest" in
    /*) ;;
    *) die "GUEST_WORK_DIR must be an absolute path, not '$dest'" ;;
esac

# The host folder's file count and byte count, and its fingerprint. The marker file itself
# (if a host folder ever has one) is left out, so it cannot change its own fingerprint.
listing=$(cd "$frames" && find . -type f ! -name .deployed -printf '%s %p\n' | LC_ALL=C sort -k2)
nfiles=$(printf '%s\n' "$listing" | wc -l)
nbytes=$(printf '%s\n' "$listing" | awk '{s += $1} END {printf "%d", s}')
hash=$( { cat "$frames/index.txt"; printf '\nfiles\n%s\n' "$listing"; } | sha256sum | cut -d' ' -f1)
marker="clearsweep frames $hash files $nfiles bytes $nbytes"

guest_lock
require_guest_up

guest_ssh "mkdir -p '$dest'" || die "could not create $dest in the guest"

# Copy stacks.conf first: it is small, and superd needs it even when the frames are current.
guest_scp_to "$dest/stacks.conf" "$stacks" || die "copying stacks.conf into the guest failed"
echo "Copied $(show_path "$stacks") to the guest's $dest/stacks.conf"

have=$(guest_ssh "cat '$dest/frames/.deployed' 2>/dev/null" || true)
if [ "$have" = "$marker" ]; then
    echo "The guest's $dest/frames already holds this frames folder ($nfiles files," \
         "$nbytes bytes); nothing copied"
    exit 0
fi

echo "Copying $(show_path "$frames") ($nfiles files, $nbytes bytes) to the guest's $dest/frames ..."
start=$(date +%s)
# tar packs the folder into one stream on the host; SSH carries it; tar in the guest unpacks
# it into frames.new/. One stream is much faster than one SCP transfer per file.
guest_ssh "rm -rf '$dest/frames.new' && mkdir '$dest/frames.new'" \
    || die "could not make $dest/frames.new in the guest"
tar -C "$frames" --exclude=./.deployed -cf - . \
    | guest_ssh "tar -C '$dest/frames.new' -xf -" \
    || die "copying the frames into the guest failed; $dest/frames.new is incomplete"

# Count what arrived: the same number of files and of bytes as on the host.
got=$(guest_ssh "find '$dest/frames.new' -type f -exec ls -ln {} + | awk '{n++; s += \$5} END {printf \"%d %d\", n, s}'") \
    || die "could not count the copied files in the guest"
[ "$got" = "$nfiles $nbytes" ] \
    || die "the guest's copy has $got (files bytes), expected $nfiles $nbytes; left in $dest/frames.new"

# Put the checked copy in place, then write the marker last.
guest_ssh "rm -rf '$dest/frames' && mv '$dest/frames.new' '$dest/frames' \
           && echo '$marker' > '$dest/frames/.deployed'" \
    || die "could not move $dest/frames.new to $dest/frames in the guest"
echo "Copied and checked: $nfiles files, $nbytes bytes, in $(( $(date +%s) - start )) s;" \
     "marker $dest/frames/.deployed written"
