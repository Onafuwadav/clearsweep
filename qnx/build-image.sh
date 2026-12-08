#!/usr/bin/env bash
# qnx/build-image.sh: build the QNX 8.0 x86_64 guest disk image for QEMU.
#
# Uses the SDP's own image generator, mkqnximage. Documented in the SDP at
#   $QNX_TARGET/usr/help/eclipse/plugins/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html
#   (Utilities Reference, "mkqnximage"). That page says the options it does not list are
#   described by "mkqnximage --help=<option>"; --cpu, --ram, --data-size, --data-inodes,
#   --arch, --noprompt and --ssh-ident were looked up that way.
#
# What the image holds (from the same page, "Image filesystems"):
#   /system  binaries and read-only settings
#   /data    a read-write qnx6 partition on the disk image, so what is written there survives
#            a reboot of the guest. GUEST_DATA_MB (qnx/config.sh) sets its extra size.
#   sshd     started at boot; root may log in with the public key passed to --ssh-ident.
#
# Building again replaces the whole disk, /data included, so if the disk already exists this
# script refuses unless FORCE=1 is set (make image FORCE=1).
set -euo pipefail
. "$(dirname "$0")/common.sh"

guest_lock
if guest_pid >/dev/null; then
    die "the guest is running; stop it first with: make guest-stop"
fi
if [ -e "$GUEST_IMAGE_DIR/output/disk-qemu" ] && [ "${FORCE:-}" != 1 ]; then
    die "the guest disk already exists ($(show_path "$GUEST_IMAGE_DIR")/output/disk-qemu); rebuilding wipes /data. To rebuild anyway: make image FORCE=1"
fi
load_sdp_env
command -v mkqnximage >/dev/null || die "mkqnximage not found after sourcing $QNX_ENV"

# A key pair made for this guest only, so no personal key goes into the image.
if [ ! -f "$GUEST_SSH_KEY" ]; then
    mkdir -p "$(dirname "$GUEST_SSH_KEY")"
    ssh-keygen -q -t ed25519 -N '' -C clearsweep-guest -f "$GUEST_SSH_KEY"
fi

mkdir -p "$GUEST_IMAGE_DIR"
cd "$GUEST_IMAGE_DIR"   # mkqnximage works on the image in the current folder

echo "Building the QNX guest image in $(show_path "$GUEST_IMAGE_DIR") (this replaces the disk, /data included)"
# --type=qemu        an image for QEMU
# --arch=x86_64      64-bit x86 guest
# --cpu, --ram       stored with the image; start-guest.sh passes the same values to QEMU
# --data-size        extra MB for /data beyond what the image itself puts there
# --data-inodes      how many files and folders /data can hold
# --hostname         the guest's name
# --ssh-ident        public key that lets root log in over SSH without a password
# --noprompt         fail instead of asking a question
# --build            always rebuild, even if the options did not change
mkqnximage \
    --type=qemu \
    --arch=x86_64 \
    --cpu="$GUEST_VCPUS" \
    --ram="${GUEST_RAM_MB}M" \
    --data-size="$GUEST_DATA_MB" \
    --data-inodes="$GUEST_DATA_INODES" \
    --hostname=clearsweep \
    --ssh-ident="$GUEST_SSH_KEY.pub" \
    --noprompt \
    --build

for f in output/ifs.bin output/disk-qemu.vmdk; do
    [ -f "$f" ] || die "mkqnximage finished but $(show_path "$GUEST_IMAGE_DIR")/$f is missing"
done
echo "Image ready: $(show_path "$GUEST_IMAGE_DIR")/output"
