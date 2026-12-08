#!/usr/bin/env bash
# Rewrites the guest disk's descriptor so QEMU can boot it; the data file is never opened.
set -euo pipefail
. "$(dirname "$0")/common.sh"

guest_lock
if guest_pid >/dev/null; then
    die "the guest is running; stop it first with: make guest-stop"
fi
vmdk_write "$GUEST_IMAGE_DIR/output/disk-qemu.vmdk"
