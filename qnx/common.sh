# qnx/common.sh: small helpers shared by the scripts in qnx/. Sourced, never run.

QNX_SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO_DIR=$(cd "$QNX_SCRIPT_DIR/.." && pwd)
# shellcheck source=qnx/config.sh
. "$QNX_SCRIPT_DIR/config.sh"

# Print a path for people: relative to the repo or the main checkout, or under "~", so no
# output carries the machine's folder names.
show_path() {
    local p=$1
    case "$p" in
        "$REPO_DIR"/*) p=${p#"$REPO_DIR"/} ;;
        "$MAIN_DIR"/*) p=${p#"$MAIN_DIR"/} ;;
        "$HOME"/*) p="~/${p#"$HOME"/}" ;;
    esac
    printf '%s' "$p"
}

die() {
    echo "$(basename "$0"): $*" >&2
    exit 1
}

# Load the QNX SDP's environment (QNX_HOST, QNX_TARGET, PATH for qcc and mkqnximage).
# The SDP's script only works when sourced from bash, which these scripts are.
load_sdp_env() {
    [ -f "$QNX_ENV" ] || die "QNX SDP environment script not found: $(show_path "$QNX_ENV") (set QNX_SDP)"
    # shellcheck disable=SC1090
    . "$QNX_ENV" >/dev/null
}

# Waits for the guest lock and holds it on fd 9 until the script exits; one that holds it exports
# CLEARSWEEP_GUEST_LOCK_HELD, so the scripts it calls do not wait for themselves.
guest_lock() {
    if [ -n "${CLEARSWEEP_GUEST_LOCK_HELD:-}" ]; then
        return 0
    fi
    mkdir -p "$GUEST_DIR"
    exec 9>>"$GUEST_LOCK"
    if ! flock -n 9; then
        echo "$(basename "$0"): the guest is in use; waiting for the lock $(show_path "$GUEST_LOCK")" >&2
        flock 9
    fi
    export CLEARSWEEP_GUEST_LOCK_HELD=$$
}

# Print QEMU's process ID if the guest's QEMU is running; return 1 if not.
guest_pid() {
    local pid
    [ -f "$GUEST_PIDFILE" ] || return 1
    pid=$(cat "$GUEST_PIDFILE" 2>/dev/null) || return 1
    [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null || return 1
    # Make sure the process ID still belongs to QEMU, not to a later process that reused it.
    case "$(cat "/proc/$pid/comm" 2>/dev/null)" in
        qemu*) echo "$pid" ;;
        *) return 1 ;;
    esac
}

# SSH options for the guest. The guest is a local VM reached on 127.0.0.1 only, and a rebuilt
# image may carry new host keys, so host keys are neither checked nor remembered.
SSH_COMMON_OPTS=(
    -i "$GUEST_SSH_KEY"
    -o BatchMode=yes
    -o IdentitiesOnly=yes
    -o StrictHostKeyChecking=no
    -o UserKnownHostsFile=/dev/null
    -o LogLevel=ERROR
    -o ConnectTimeout=5
    # Send a keep-alive every 5 s; give up after 3 unanswered (about 15 s), so a guest that
    # stops answering mid-command cannot leave SSH waiting forever.
    -o ServerAliveInterval=5
    -o ServerAliveCountMax=3
)

# Run a command line in the guest as root, through SSH. Prints the command's output; returns
# its exit code, or 255 if SSH itself failed.
guest_ssh() {
    ssh "${SSH_COMMON_OPTS[@]}" -p "$GUEST_SSH_PORT" root@127.0.0.1 "$@"
}

# Same as guest_ssh, but give up after $1 seconds (timeout ends SSH; exit code 124).
guest_ssh_within() {
    local seconds=$1
    shift
    timeout "$seconds" ssh "${SSH_COMMON_OPTS[@]}" -p "$GUEST_SSH_PORT" root@127.0.0.1 "$@"
}

# Copy host files or folders into a guest folder.
guest_scp_to() {
    local dest=$1
    shift
    scp -r -p "${SSH_COMMON_OPTS[@]}" -P "$GUEST_SSH_PORT" "$@" "root@127.0.0.1:$dest"
}

# Copy one file from the guest to a host file or folder: guest_scp_from <guest path> <host path>.
guest_scp_from() {
    scp -p "${SSH_COMMON_OPTS[@]}" -P "$GUEST_SSH_PORT" "root@127.0.0.1:$1" "$2"
}

# The guest disk's text descriptor may hold at most this many bytes; QEMU cuts off anything after.
VMDK_MAX_BYTES=512
# Size of one disk sector, in bytes; the descriptor counts the data file's size in sectors.
VMDK_SECTOR_BYTES=512

# vmdk_check <descriptor>: returns 0 if the descriptor is one QEMU can boot from many times.
# On a problem prints one line naming it and returns 1; never changes the file.
vmdk_check() {
    local desc=$1 name text size data data_bytes extent sectors cid_line parent_line
    name=$(show_path "$desc")
    [ -f "$desc" ] || { echo "$name: no such file"; return 1; }
    size=$(stat -c %s "$desc")
    if (( size > VMDK_MAX_BYTES )); then
        echo "$name: $size bytes, more than $VMDK_MAX_BYTES; QEMU ignores the rest"
        return 1
    fi
    # QEMU pads the descriptor with NUL bytes when it rewrites it and reads only up to the first.
    IFS= read -r -d '' text < "$desc" || true
    case "$(grep -c '^CID=' <<< "$text")" in
        0) echo "$name: no CID= line"; return 1 ;;
        1) ;;
        *) echo "$name: more than one CID= line"; return 1 ;;
    esac
    case "$(grep -c '^parentCID=' <<< "$text")" in
        0) echo "$name: no parentCID= line"; return 1 ;;
        1) ;;
        *) echo "$name: more than one parentCID= line"; return 1 ;;
    esac
    # QEMU finds the CID by searching for the first "CID", so CID= must come first or QEMU
    # rewrites the parentCID line instead.
    cid_line=$(grep -n '^CID=' <<< "$text" | cut -d: -f1)
    parent_line=$(grep -n '^parentCID=' <<< "$text" | cut -d: -f1)
    if (( cid_line > parent_line )); then
        echo "$name: the CID= line comes after the parentCID= line"
        return 1
    fi
    if ! grep -qx 'createType="monolithicFlat"' <<< "$text"; then
        echo "$name: no createType=\"monolithicFlat\" line"
        return 1
    fi
    extent=$(grep -E '^RW( |$)' <<< "$text" || true)
    if [ -z "$extent" ]; then
        echo "$name: no extent line"
        return 1
    fi
    if [ "$(grep -c '' <<< "$extent")" -ne 1 ]; then
        echo "$name: more than one extent line"
        return 1
    fi
    if ! [[ $extent =~ ^RW\ ([0-9]+)\ FLAT\ \"disk-qemu\"\ 0$ ]]; then
        echo "$name: the extent line is cut off or malformed: $extent"
        return 1
    fi
    # 10#: a count with leading zeros is still decimal, never octal
    sectors=$(( 10#${BASH_REMATCH[1]} ))
    data=$(dirname "$desc")/disk-qemu
    [ -f "$data" ] || { echo "$name: its data file $(show_path "$data") is missing"; return 1; }
    data_bytes=$(stat -c %s "$data")
    if (( sectors * VMDK_SECTOR_BYTES != data_bytes )); then
        echo "$name: the extent line says $sectors sectors but the data file holds $data_bytes bytes"
        return 1
    fi
    return 0
}

# vmdk_write <descriptor>: replaces the descriptor with a known-good one sized from disk-qemu
# beside it, keeping the old one as <descriptor>.bak. Reads only the data file's size.
# Dies if that size is not whole sectors or the written descriptor fails vmdk_check.
vmdk_write() {
    local desc=$1 data data_bytes problem kept=""
    data=$(dirname "$desc")/disk-qemu
    [ -f "$data" ] || die "no data file $(show_path "$data")"
    data_bytes=$(stat -c %s "$data")
    (( data_bytes > 0 && data_bytes % VMDK_SECTOR_BYTES == 0 )) ||
        die "$(show_path "$data") holds $data_bytes bytes, not a whole number of $VMDK_SECTOR_BYTES-byte sectors; the descriptor is not changed"
    if [ -f "$desc.bak" ]; then
        kept="; $(show_path "$desc.bak") already exists and is kept, so the replaced one is not saved"
    elif [ -f "$desc" ]; then
        cp -p "$desc" "$desc.bak"
        kept="; the old one is kept as $(show_path "$desc.bak")"
    fi
    # CID= before parentCID=, so QEMU's update of the CID on each boot stays on its own line.
    printf '%s\n' \
        '# Disk DescriptorFile' \
        'version=1' \
        'CID=fffffffe' \
        'parentCID=ffffffff' \
        'createType="monolithicFlat"' \
        '' \
        '# Extent description' \
        "RW $(( data_bytes / VMDK_SECTOR_BYTES )) FLAT \"disk-qemu\" 0" > "$desc.tmp"
    mv -f "$desc.tmp" "$desc"
    problem=$(vmdk_check "$desc") || die "the new descriptor fails its check: $problem"
    echo "Descriptor written: $(show_path "$desc"), $(( data_bytes / VMDK_SECTOR_BYTES )) sectors$kept"
}

require_guest_up() {
    guest_pid >/dev/null || die "the guest is not running; start it with: make guest-start"
}
