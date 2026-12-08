#!/usr/bin/env bash
# qnx/start-guest.sh: start the QNX guest in QEMU, headless, in the background, and wait until
# SSH answers. The serial console goes to $GUEST_SERIAL_LOG (the previous one is kept as .prev).
#
# The QEMU command line follows the one the SDP's own run script builds for mkqnximage images
# ($QNX_SDP/host/common/mkqnximage/qemu/runimage): same disk, kernel (the image's IFS),
# CPU, memory and random-number device. One difference: that script uses bridge networking,
# which needs root to set up on the host (a setuid helper and /etc/qemu/bridge.conf). Here
# QEMU's user-mode networking is used instead, which needs no root: the guest gets its address
# from QEMU's built-in DHCP server, and only the guest's SSH port is reachable from the host,
# forwarded to 127.0.0.1:$GUEST_SSH_PORT.
set -euo pipefail
. "$(dirname "$0")/common.sh"

guest_lock

if pid=$(guest_pid); then
    echo "The guest is already running (QEMU pid $pid, SSH on 127.0.0.1:$GUEST_SSH_PORT)."
    exit 0
fi

out=$GUEST_IMAGE_DIR/output
for f in "$out/ifs.bin" "$out/disk-qemu.vmdk" "$GUEST_IMAGE_DIR/local/options"; do
    [ -f "$f" ] || die "missing $(show_path "$f"); build the image first with: make image"
done
command -v "$QEMU_BIN" >/dev/null || die "$QEMU_BIN not found"

# The network card's MAC address that mkqnximage chose for this image.
mac=$(sed -n "s/^OPT_MACADDR='\(.*\)'$/\1/p" "$GUEST_IMAGE_DIR/local/options")
[ -n "$mac" ] || die "no OPT_MACADDR in $(show_path "$GUEST_IMAGE_DIR")/local/options"

# KVM lets the guest run on the host CPU directly instead of being emulated.
case "$GUEST_KVM" in
    auto) if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then kvm=on; else kvm=off; fi ;;
    on)   [ -r /dev/kvm ] && [ -w /dev/kvm ] || die "GUEST_KVM=on but /dev/kvm cannot be opened"
          kvm=on ;;
    off)  kvm=off ;;
    *)    die "GUEST_KVM must be auto, on or off, not '$GUEST_KVM'" ;;
esac
if [ "$kvm" = on ]; then
    cpu_args=(-enable-kvm -cpu host)
else
    cpu_args=(-cpu max)
fi

args=(
    "$QEMU_BIN"
    -name clearsweep
    -smp "$GUEST_VCPUS" "${cpu_args[@]}"
    -m "${GUEST_RAM_MB}M"
    -drive "file=$out/disk-qemu.vmdk,if=ide,id=drv0"
    -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:$GUEST_SSH_PORT-:22"
    -device "virtio-net-pci,netdev=net0,mac=$mac"
    -object rng-random,filename=/dev/urandom,id=rng0
    -device virtio-rng-pci,rng=rng0
    -kernel "$out/ifs.bin"
    -display none
    -monitor none
    -serial "file:$GUEST_SERIAL_LOG"
    -pidfile "$GUEST_PIDFILE"
    -daemonize
)

[ -f "$GUEST_SERIAL_LOG" ] && mv -f "$GUEST_SERIAL_LOG" "$GUEST_SERIAL_LOG.prev"
echo "Starting the guest: KVM $kvm, $GUEST_VCPUS vCPUs, ${GUEST_RAM_MB} MB RAM"
echo "Serial console log: $(show_path "$GUEST_SERIAL_LOG")"
# -daemonize makes QEMU go to the background once the VM is set up. "9>&-" closes the lock's
# file descriptor for QEMU, so the running guest does not keep the lock held.
"${args[@]}" 9>&-

pid=$(guest_pid) || die "QEMU did not start; see $(show_path "$GUEST_SERIAL_LOG")"

# Wait until the guest has booted far enough for SSH to run a command.
start=$SECONDS
until guest_ssh true 2>/dev/null; do
    guest_pid >/dev/null || die "QEMU exited while the guest was booting; see $(show_path "$GUEST_SERIAL_LOG")"
    if (( SECONDS - start >= GUEST_BOOT_WAIT_S )); then
        die "SSH did not answer within ${GUEST_BOOT_WAIT_S} s; the guest is still running (pid $pid); see $(show_path "$GUEST_SERIAL_LOG")"
    fi
    sleep 1
done
echo "Guest up after $(( SECONDS - start )) s: QEMU pid $pid, SSH on 127.0.0.1:$GUEST_SSH_PORT, KVM $kvm"
