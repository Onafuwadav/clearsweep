#!/usr/bin/env bash
# tools/matrix.sh: run tools/run_matrix in the QNX guest from the host (task 14).
#
#   tools/matrix.sh deploy
#       Copy into the guest's $GUEST_WORK_DIR/matrix/: the QNX programs (build/qnx/bin/ and
#       af_client), build/qnx/run-info.txt, configs/*.conf, tools/run_matrix, and the list of
#       known config keys (tools/config_keys.py, from the programs' own code). Also the frames
#       and stacks.conf (qnx/deploy-frames.sh copies the frames only once). Refused while a
#       run_matrix is running in the guest, so a run never has its programs swapped under it.
#   tools/matrix.sh launch <batch> [-n <sweeps>] [-R] [<config name>...]
#       Start run_matrix in the guest in the background (nohup), output in
#       $GUEST_WORK_DIR/matrix/out/<batch>/, and return at once. No names: every deployed
#       config, in name order. qnx/watchdog.sh calls this again after it restarts the guest;
#       run_matrix then skips the configs that already finished.
#   tools/matrix.sh run <batch> [-n <sweeps>] [-R] [-m <minutes>] [<config name>...]
#       deploy, then qnx/watchdog.sh with "launch" as its start command: it holds the guest
#       lock, starts the batch, and restarts the guest (and the batch) if the serial console
#       shows no new line for <minutes> (default 10) or QEMU has died. Returns when run_matrix
#       prints its "finished" line. Run it under nohup for a night's runs.
#   tools/matrix.sh collect <batch> <host folder>
#       Copy the batch's runs/ folder (finished configs only) and its logs to <host folder>
#       (never under results/), check every CSV with tools/check_results.py, and print the
#       time each config took (tools/matrix_summary.py).
#   tools/matrix.sh status <batch>
#       The last lines of the batch's run_matrix.log in the guest.
#
# Before deploy: make qnx && make run-info (clean worktree) && make configs.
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

# True if a run_matrix is running in the guest (any batch): a pid file whose process is alive
# and is a run_matrix (its /proc/<pid>/cmdline names it). A pid file left by a run cut off by a
# guest restart may hold a pid that now belongs to another process; it does not count.
guest_busy() {
    guest_ssh "for f in $GDIR/out/*/run_matrix.pid; do [ -f \"\$f\" ] || continue; p=\$(cat \"\$f\"); kill -0 \"\$p\" 2>/dev/null && tr '\\000' '\\n' < /proc/\$p/cmdline 2>/dev/null | grep -q -e '^run_matrix\$' -e '/run_matrix\$' && exit 0; done; exit 1"
}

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
    # The ( ... & ) puts only run_matrix in the background, with every output redirected, and
    # the subshell itself exits at once; so nothing keeps SSH's connection open and this
    # returns. (With "a && b && nohup c &" the shell backgrounds the whole && list, whose output
    # is SSH's: SSH then stayed connected for the whole run, and the watchdog, waiting for this
    # command, could not watch. Found in the dry run.) timeout: SSH gets at most 60 s.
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
FRAMES=${FRAMES:-~/clearsweep-data/frames}
case $cmd in
    deploy) [ $# -eq 0 ] || usage; deploy ;;
    launch) [ $# -ge 1 ] || usage; launch "$@" ;;
    run) [ $# -ge 1 ] || usage; run "$@" ;;
    collect) [ $# -eq 2 ] || usage; collect "$1" "$2" ;;
    status) [ $# -eq 1 ] || usage; check_batch "$1"; guest_lock; require_guest_up
            guest_ssh "tail -20 '$GDIR/out/$1/run_matrix.log'" ;;
    *) usage ;;
esac
