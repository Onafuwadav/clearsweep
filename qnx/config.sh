# Every setting the guest scripts share, sourced by each; any value can be overridden from the env.

# The QNX SDP 8.0 install folder and its environment script. Sourcing the script sets
# QNX_HOST, QNX_TARGET and PATH so that qcc and mkqnximage can be found.
QNX_SDP=${QNX_SDP:-$HOME/qnx800}
QNX_ENV=${QNX_ENV:-$QNX_SDP/qnxsdp-env.sh}

# The main checkout: the parent of git's common folder, the same from every worktree. Outside
# git (an unpacked copy), the repo folder itself.
_cs_cfg_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
if _cs_common=$(git -C "$_cs_cfg_dir" rev-parse --path-format=absolute --git-common-dir 2>/dev/null); then
    MAIN_DIR=${MAIN_DIR:-$(dirname "$_cs_common")}
else
    MAIN_DIR=${MAIN_DIR:-$(cd "$_cs_cfg_dir/.." && pwd)}
fi
unset _cs_cfg_dir _cs_common

# The dataset folder (raw/ and frames/) and the guest's folder: links named data and qnx-guest
# in the main checkout. Neither is ever committed.
DATA_DIR=${DATA_DIR:-$MAIN_DIR/data}
# The measurement guest's folder, and the security-policy guest's, which never runs beside it.
# Both and GUEST_DIR are made absolute without following links, so each compares as text.
MAIN_GUEST_DIR=$(realpath -s -m "$MAIN_DIR/qnx-guest")
SECPOL_GUEST_DIR=$(realpath -s -m "$MAIN_DIR/qnx-guest-secpol")
GUEST_DIR=$(realpath -s -m "${GUEST_DIR:-$MAIN_GUEST_DIR}")
GUEST_IMAGE_DIR=$GUEST_DIR/image          # mkqnximage's own folder (local/ and output/)
GUEST_SSH_KEY=$GUEST_DIR/ssh/id_ed25519   # key made for this guest only; root logs in with it
GUEST_PIDFILE=$GUEST_DIR/qemu.pid         # QEMU writes its process ID here, and removes it on exit
GUEST_SERIAL_LOG=$GUEST_DIR/serial.log    # the guest's serial console, written by QEMU
GUEST_LOCK=$GUEST_DIR/guest.lock          # only one script at a time may use the guest

# The guest's hardware, the same for every run.
GUEST_RAM_MB=${GUEST_RAM_MB:-2048}
GUEST_VCPUS=${GUEST_VCPUS:-2}
# KVM: auto = use it if /dev/kvm exists and this user can open it; on = require it; off = never.
GUEST_KVM=${GUEST_KVM:-auto}

# Extra space for the writable /data partition, in MB, on top of what the image puts there.
# It must hold the frame store's input files and scand's progress file (at least 1.5 GB).
GUEST_DATA_MB=${GUEST_DATA_MB:-1800}
# Number of files and folders /data can hold (mkqnximage's default is 3000).
GUEST_DATA_INODES=${GUEST_DATA_INODES:-20000}

# The guest's SSH port is forwarded to this port on the host, on 127.0.0.1 only; httpd's port in
# the guest (8080) to GUEST_HTTP_PORT. The secpol guest has its own pair, so the two never clash.
if [ "$(basename "$GUEST_DIR")" = "$(basename "$SECPOL_GUEST_DIR")" ]; then
    GUEST_SSH_PORT=${GUEST_SSH_PORT:-10023}
    GUEST_HTTP_PORT=${GUEST_HTTP_PORT:-8081}
fi
GUEST_SSH_PORT=${GUEST_SSH_PORT:-10022}
GUEST_HTTP_PORT=${GUEST_HTTP_PORT:-8080}
# How long start-guest.sh waits for SSH to answer before it gives up, in seconds.
GUEST_BOOT_WAIT_S=${GUEST_BOOT_WAIT_S:-180}

# Folder inside the guest, on the persistent /data partition, that deploy.sh copies into.
GUEST_WORK_DIR=${GUEST_WORK_DIR:-/data/clearsweep}

QEMU_BIN=${QEMU_BIN:-qemu-system-x86_64}
