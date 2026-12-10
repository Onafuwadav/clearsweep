#!/usr/bin/env bash
# run-info.sh <file>: the running guest's machine facts and HEAD -> run-info.txt for every stamp.
set -euo pipefail
. "$(dirname "$0")/common.sh"

[ $# -eq 1 ] || die "usage: qnx/run-info.sh <output file>"
outfile=$1

pid=$(guest_pid) || die "the guest is not running; start it with: make guest-start"

cd "$REPO_DIR"
[ -z "$(git status --porcelain)" ] || die "the worktree has uncommitted changes; commit them first"
commit=$(git rev-parse HEAD)
built_from=$(cat build/qnx/git-commit.txt 2>/dev/null) || die "build/qnx/git-commit.txt missing; run: make qnx"
[ "$built_from" = "$commit" ] || die "build/qnx/ was built from '$built_from', not HEAD $commit; run: make qnx"

qemu_version=$("/proc/$pid/exe" --version | head -n 1)

# QEMU's arguments, one per array entry (/proc/<pid>/cmdline separates them with NUL bytes).
mapfile -d '' qargs < "/proc/$pid/cmdline"
qemu_args="${qargs[*]}"
# The guest folder is written by its name in the main checkout ("qnx-guest", or
# "qnx-guest-secpol"), under either of its paths; anything else under the home folder as "~".
guest_name=$(basename "$GUEST_DIR")
qemu_args=${qemu_args//"$(cd "$GUEST_DIR" && pwd -P)"/$guest_name}
qemu_args=${qemu_args//"$GUEST_DIR"/$guest_name}
qemu_args=${qemu_args//"$HOME"/\~}

kvm=off
vcpus=
ram=
for (( i = 0; i < ${#qargs[@]}; i++ )); do
    case "${qargs[$i]}" in
        -enable-kvm) kvm=on ;;
        -smp) vcpus=${qargs[$((i + 1))]%%,*} ;;
        -m) ram=${qargs[$((i + 1))]} ;;
    esac
done
case "$ram" in
    *M) ram=${ram%M} ;;
    *G) ram=$(( ${ram%G} * 1024 )) ;;
    *) die "cannot read the guest RAM from QEMU's -m '$ram'" ;;
esac
[ -n "$vcpus" ] || die "QEMU's command line has no -smp"

host_cpu=$(sed -n 's/^model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -n 1)
[ -n "$host_cpu" ] || die "no 'model name' in /proc/cpuinfo"

mkdir -p "$(dirname "$outfile")"
tmp=$outfile.tmp
{
    echo "# Written by qnx/run-info.sh on $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "git_commit = $commit"
    echo "qemu_version = $qemu_version"
    echo "qemu_args = $qemu_args"
    echo "host_cpu = $host_cpu"
    echo "kvm = $kvm"
    echo "vcpus = $vcpus"
    echo "guest_ram_mb = $ram"
} > "$tmp"
mv -f "$tmp" "$outfile"
echo "Wrote $(show_path "$outfile")"
