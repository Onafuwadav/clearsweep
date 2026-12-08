#!/usr/bin/env bash
# matrix.sh deploy | launch | run | collect | status: runs run_matrix batches in the guest.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

GDIR=$GUEST_WORK_DIR/matrix
QBUILD=$REPO_DIR/build/qnx

usage() {
    die "usage: tools/matrix.sh deploy | launch <batch> [-n N] [-R] [config...] | run <batch> [-n N] [-R] [-m min] [config...] | collect <batch> <host folder> | status <batch>"
}

check_batch() {
    [[ $1 =~ ^[A-Za-z0-9_-]+$ ]] || die "batch name '$1': letters, digits, - and _ only"
}

# True if a live run_matrix (by /proc/<pid>/cmdline) owns any batch's pid file; a stale pid
# file from a run cut off by a guest restart may name another process and does not count.
guest_busy() {
    guest_ssh "for f in $GDIR/out/*/run_matrix.pid; do [ -f \"\$f\" ] || continue; p=\$(cat \"\$f\"); kill -0 \"\$p\" 2>/dev/null && tr '\\000' '\\n' < /proc/\$p/cmdline 2>/dev/null | grep -q -e '^run_matrix\$' -e '/run_matrix\$' && exit 0; done; exit 1"
}

# Refused while a run_matrix runs in the guest, so a run never has its programs swapped.
deploy() {
    for p in staged superd camd focusd scand csctl inspectd; do
        [ -x "$QBUILD/bin/$p" ] || die "not built: build/qnx/bin/$p (run: make qnx)"
    done
    [ -x "$QBUILD/tools/qnx/af_client" ] || die "not built: build/qnx/tools/qnx/af_client (run: make qnx)"
    [ -f "$QBUILD/run-info.txt" ] || die "no build/qnx/run-info.txt (run: make run-info)"
    compgen -G "$REPO_DIR/configs/*.conf" >/dev/null || die "no configs/*.conf (run: make configs)"
    guest_lock
    require_guest_up
    if guest_busy; then
        die "a run_matrix is running in the guest; not deploying over it"
    fi
    local keys
    keys=$(mktemp)
    python3 "$REPO_DIR/tools/config_keys.py" --out "$keys"
    "$QNX_SCRIPT_DIR/deploy-frames.sh" "$FRAMES" "$REPO_DIR/src/superd/stacks.conf"
    guest_ssh "rm -rf '$GDIR/bin' '$GDIR/configs' && mkdir -p '$GDIR/bin' '$GDIR/configs' '$GDIR/out'"
    guest_scp_to "$GDIR/bin/" "$QBUILD"/bin/{staged,superd,camd,focusd,scand,csctl,inspectd} \
        "$QBUILD/tools/qnx/af_client" >/dev/null
    guest_scp_to "$GDIR/configs/" "$REPO_DIR"/configs/*.conf >/dev/null
    guest_scp_to "$GDIR/" "$REPO_DIR/tools/run_matrix" "$QBUILD/run-info.txt" >/dev/null
    guest_scp_to "$GDIR/config-keys.txt" "$keys" >/dev/null
    rm -f "$keys"
    echo "tools/matrix.sh: deployed to $GDIR ($(ls "$REPO_DIR"/configs/*.conf | wc -l) configs; $(sed -n 's/^git_commit = //p' "$QBUILD/run-info.txt"))"
}

# launch <batch> [-n N] [-R] [config...]
launch() {
    local batch=$1
    shift
    check_batch "$batch"
    local opts="" names=()
    while [ $# -gt 0 ]; do
        case $1 in
            -n) [[ ${2:-} =~ ^[0-9]+$ ]] || die "-n takes a whole number"; opts+=" -n $2"; shift 2 ;;
            -R) opts+=" -R"; shift ;;
            -*) usage ;;
            *) [[ $1 =~ ^[A-Za-z0-9_.-]+$ ]] || die "config name '$1'"; names+=("${1%.conf}"); shift ;;
        esac
    done
    local list
    if [ ${#names[@]} -eq 0 ]; then
        list='configs/*.conf'
    else
        list=$(printf 'configs/%s.conf ' "${names[@]}")
    fi
    guest_lock
    require_guest_up
    # ( ... & ) backgrounds only run_matrix with every output redirected, so SSH returns at once
    # and the watchdog can watch; "a && nohup c &" kept SSH connected for the whole run.
    guest_ssh_within 60 "cd '$GDIR' && mkdir -p 'out/$batch' && ( nohup sh run_matrix$opts -b bin \
-f '$GUEST_WORK_DIR/frames' -l '$GUEST_WORK_DIR/stacks.conf' -k config-keys.txt \
-r run-info.txt -o 'out/$batch' $list >> 'out/$batch/console.out' 2>&1 < /dev/null & )"
    echo "tools/matrix.sh: started run_matrix for batch $batch in the guest ($GDIR/out/$batch)"
}

run() {
    local batch=$1
    shift
    check_batch "$batch"
    local minutes=10 args=()
    while [ $# -gt 0 ]; do
        case $1 in
            -m) [[ ${2:-} =~ ^[0-9]+$ ]] || die "-m takes whole minutes"; minutes=$2; shift 2 ;;
            *) args+=("$1"); shift ;;
        esac
    done
    guest_lock
    deploy
    exec "$QNX_SCRIPT_DIR/watchdog.sh" -m "$minutes" -d "run_matrix: finished:" -- \
        "$REPO_DIR/tools/matrix.sh" launch "$batch" "${args[@]}"
}

# Copies finished configs only, never under results/, then checks every CSV and prints times.
collect() {
    local batch=$1 dest=$2
    check_batch "$batch"
    case "$dest" in
        results|results/*|*/results|*/results/*) die "collect never writes under results/" ;;
    esac
    guest_lock
    require_guest_up
    rm -rf "$dest"
    mkdir -p "$dest"
    scp -rpq "${SSH_COMMON_OPTS[@]}" -P "$GUEST_SSH_PORT" "root@127.0.0.1:$GDIR/out/$batch/runs" "$dest/"
    for f in run_matrix.log failed.txt console.out; do
        guest_scp_from "$GDIR/out/$batch/$f" "$dest/" >/dev/null 2>&1 || true
    done
    echo "tools/matrix.sh: batch $batch copied to $dest"
    local rc=0
    python3 "$REPO_DIR/tools/check_results.py" "$dest/runs" || rc=1
    python3 "$REPO_DIR/tools/matrix_summary.py" "$dest" || rc=1
    return $rc
}

[ $# -ge 1 ] || usage
cmd=$1
shift
FRAMES=${FRAMES:-$DATA_DIR/frames}
case $cmd in
    deploy) [ $# -eq 0 ] || usage; deploy ;;
    launch) [ $# -ge 1 ] || usage; launch "$@" ;;
    run) [ $# -ge 1 ] || usage; run "$@" ;;
    collect) [ $# -eq 2 ] || usage; collect "$1" "$2" ;;
    status) [ $# -eq 1 ] || usage; check_batch "$1"; guest_lock; require_guest_up
            guest_ssh "tail -20 '$GDIR/out/$1/run_matrix.log'" ;;
    *) usage ;;
esac
