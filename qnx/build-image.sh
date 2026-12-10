#!/usr/bin/env bash
# Builds the QNX 8.0 guest disk with the SDP's mkqnximage; refuses to wipe /data unless FORCE=1.
# SECPOL_MODE=open|secure with SECPOL_POLICY=<policy text> builds the security-policy guest.
set -euo pipefail
. "$(dirname "$0")/common.sh"

secpol_args=()
if [ -n "${SECPOL_MODE:-}" ]; then
    case "$SECPOL_MODE" in open|secure) ;; *) die "SECPOL_MODE must be open or secure" ;; esac
    [ "$GUEST_DIR" != "$MAIN_GUEST_DIR" ] ||
        die "the measurement guest ($(show_path "$MAIN_GUEST_DIR")) is never built with a policy"
    [ -f "${SECPOL_POLICY:-}" ] || die "SECPOL_MODE needs SECPOL_POLICY=<policy file>"
    # mkqnximage compiles the policy text into the image; open boots unconstrained and records
    # every rule a process needed, secure enforces the policy. The path is relative to the image
    # folder mkqnximage runs in, so its output names no machine folder.
    policy=$(realpath -m --relative-to="$GUEST_IMAGE_DIR" "$SECPOL_POLICY")
    secpol_args=(--secpol="$SECPOL_MODE" --policy="$policy")
    # mkqnximage orders its start-up snippets by sorted name, and "~30" must sort after "60" (byte
    # order) so the policy is loaded before any service starts; other locales ignore the "~".
    export LC_ALL=C
fi

guest_lock
if guest_pid >/dev/null; then
    die "the guest is running; stop it first with: make guest-stop"
fi
if [ -e "$GUEST_IMAGE_DIR/output/disk-qemu" ] && [ "${FORCE:-}" != 1 ]; then
    die "the guest disk already exists ($(show_path "$GUEST_IMAGE_DIR")/output/disk-qemu); rebuilding wipes /data. To rebuild anyway: make image FORCE=1"
fi
load_sdp_env
command -v mkqnximage >/dev/null || die "mkqnximage not found after sourcing $(show_path "$QNX_ENV")"

# A key pair made for this guest only, so no personal key goes into the image.
if [ ! -f "$GUEST_SSH_KEY" ]; then
    mkdir -p "$(dirname "$GUEST_SSH_KEY")"
    ssh-keygen -q -t ed25519 -N '' -C clearsweep-guest -f "$GUEST_SSH_KEY"
fi

mkdir -p "$GUEST_IMAGE_DIR"
cd "$GUEST_IMAGE_DIR"   # mkqnximage works on the image in the current folder

echo "Building the QNX guest image in $(show_path "$GUEST_IMAGE_DIR")${SECPOL_MODE:+, security policy $SECPOL_MODE} (this replaces the disk, /data included)"
# Options: a 64-bit QEMU image with start-guest.sh's CPU and RAM, extra /data space and inodes,
# root SSH login by key, no prompts, any security-policy options, always rebuilt.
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
    "${secpol_args[@]}" \
    --build

for f in output/ifs.bin output/disk-qemu.vmdk; do
    [ -f "$f" ] || die "mkqnximage finished but $(show_path "$GUEST_IMAGE_DIR")/$f is missing"
done
# mkqnximage's descriptor has no CID= line, so QEMU's update on each boot would grow it past
# its 512 bytes; replace it with one that stays valid.
vmdk_write output/disk-qemu.vmdk
echo "Image ready: $(show_path "$GUEST_IMAGE_DIR")/output"
