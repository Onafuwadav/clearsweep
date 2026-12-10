#!/usr/bin/env bash
# Starts the QNX guest in QEMU, headless, and waits until SSH answers.
set -euo pipefail
. "$(dirname "$0")/common.sh"

guest_lock

if pid=$(guest_pid); then
    echo "The guest is already running (QEMU pid $pid, SSH on 127.0.0.1:$GUEST_SSH_PORT)."
    exit 0
fi

# Any other guest beside the measurement guest would take its CPU time and disturb its timings.
if [ "$GUEST_DIR" != "$MAIN_GUEST_DIR" ] && main_pid=$(guest_pid "$MAIN_GUEST_DIR/qemu.pid"); then
    die "the measurement guest ($(show_path "$MAIN_GUEST_DIR")) is running (QEMU pid $main_pid); stop it first with: make guest-stop"
fi

out=$GUEST_IMAGE_DIR/output
for f in "$out/ifs.bin" "$out/disk-qemu.vmdk" "$GUEST_IMAGE_DIR/local/options"; do
    [ -f "$f" ] || die "missing $(show_path "$f"); build the image first with: make image"
done
if ! problem=$(vmdk_check "$out/disk-qemu.vmdk"); then
    echo "$problem" >&2
    die "The data file is not touched; repair the descriptor with: make fix-vmdk"
fi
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
    -name "clearsweep-$(basename "$GUEST_DIR")"
    -smp "$GUEST_VCPUS" "${cpu_args[@]}"
    -m "${GUEST_RAM_MB}M"
    -drive "file=$out/disk-qemu.vmdk,if=ide,id=drv0"
    # User-mode networking needs no root on the host (bridging would); only SSH and httpd are
    # forwarded, to 127.0.0.1:$GUEST_SSH_PORT and 127.0.0.1:$GUEST_HTTP_PORT.
    -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:$GUEST_SSH_PORT-:22,hostfwd=tcp:127.0.0.1:$GUEST_HTTP_PORT-:8080"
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
    # The guest prints this when it cannot mount its disk; SSH would then never answer.
    if grep -q 'No system file system' "$GUEST_SERIAL_LOG" 2>/dev/null; then
        die "the guest's disk did not mount; the guest is still running (pid $pid); see $(show_path "$GUEST_SERIAL_LOG")"
    fi
    if (( SECONDS - start >= GUEST_BOOT_WAIT_S )); then
        die "SSH did not answer within ${GUEST_BOOT_WAIT_S} s; the guest is still running (pid $pid); see $(show_path "$GUEST_SERIAL_LOG")"
    fi
    sleep 1
done
echo "Guest up after $(( SECONDS - start )) s: QEMU pid $pid, SSH on 127.0.0.1:$GUEST_SSH_PORT, httpd's port on 127.0.0.1:$GUEST_HTTP_PORT, KVM $kvm"
