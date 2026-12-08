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
    [ -f "$QNX_ENV" ] || die "QNX SDP environment script not found: $QNX_ENV (set QNX_SDP)"
    # shellcheck disable=SC1090
    . "$QNX_ENV" >/dev/null
}

# Take the guest lock: wait until no other script holds it, then hold it until this script
# exits (the lock is on file descriptor 9, which closes when the script ends).
# A script that already holds the lock exports CLEARSWEEP_GUEST_LOCK_HELD, so the scripts it
# calls (for example qnx-test.sh calling deploy.sh) do not wait for themselves.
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

require_guest_up() {
    guest_pid >/dev/null || die "the guest is not running; start it with: make guest-start"
}
