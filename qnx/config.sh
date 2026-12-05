# qnx/config.sh: every setting the QNX guest scripts share, in one place.
# Sourced (not run) by every script in qnx/. Each value can be overridden from the
# environment, for example: GUEST_RAM_MB=4096 make guest-start.

# The QNX SDP 8.0 install folder and its environment script. Sourcing the script sets
# QNX_HOST, QNX_TARGET and PATH so that qcc and mkqnximage can be found.
QNX_SDP=${QNX_SDP:-$HOME/qnx800}
QNX_ENV=${QNX_ENV:-$QNX_SDP/qnxsdp-env.sh}

# Where the guest lives, outside the repo. Nothing here is ever committed.
GUEST_DIR=${GUEST_DIR:-$HOME/clearsweep-qnx}
GUEST_IMAGE_DIR=$GUEST_DIR/image          # mkqnximage's own folder (local/ and output/)
GUEST_SSH_KEY=$GUEST_DIR/ssh/id_ed25519   # key made for this guest only; root logs in with it
GUEST_PIDFILE=$GUEST_DIR/qemu.pid         # QEMU writes its process ID here, and removes it on exit
GUEST_SERIAL_LOG=$GUEST_DIR/serial.log    # the guest's serial console, written by QEMU
GUEST_LOCK=$GUEST_DIR/guest.lock          # only one script at a time may use the guest

# The guest's hardware ("Guest setup for every run" in docs/plan.md).
GUEST_RAM_MB=${GUEST_RAM_MB:-2048}
GUEST_VCPUS=${GUEST_VCPUS:-2}
# KVM: auto = use it if /dev/kvm exists and this user can open it; on = require it; off = never.
GUEST_KVM=${GUEST_KVM:-auto}

# Extra space for the writable /data partition, in MB, on top of what the image puts there.
# It must hold the frame store's input files and scand's progress file (at least 1.5 GB).
GUEST_DATA_MB=${GUEST_DATA_MB:-1800}
# Number of files and folders /data can hold (mkqnximage's default is 3000).
GUEST_DATA_INODES=${GUEST_DATA_INODES:-20000}

# The guest's SSH port is forwarded to this port on the host, on 127.0.0.1 only.
GUEST_SSH_PORT=${GUEST_SSH_PORT:-10022}
# How long start-guest.sh waits for SSH to answer before it gives up, in seconds.
GUEST_BOOT_WAIT_S=${GUEST_BOOT_WAIT_S:-180}

# Folder inside the guest, on the persistent /data partition, that deploy.sh copies into.
GUEST_WORK_DIR=${GUEST_WORK_DIR:-/data/clearsweep}

QEMU_BIN=${QEMU_BIN:-qemu-system-x86_64}
