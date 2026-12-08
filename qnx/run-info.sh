#!/usr/bin/env bash
# qnx/run-info.sh <output file>: write run-info.txt, the machine facts every stamped CSV copies
# (docs/results-format.md, "run-info.txt"). The facts are read from the guest's running QEMU,
# not from qnx/config.sh, so they describe the guest as it actually runs:
#   git_commit    HEAD of this repo. Refused if the worktree has changes, or if build/qnx/ was
#                 built from another commit (make qnx writes build/qnx/git-commit.txt).
#   qemu_version  first line of "<running QEMU binary> --version"
#   qemu_args     the running QEMU's full command line; the guest folder as "qnx-guest"
#   host_cpu      "model name" from /proc/cpuinfo
#   kvm           on if QEMU was started with -enable-kvm, otherwise off
#   vcpus         the number after QEMU's -smp
#   guest_ram_mb  the number after QEMU's -m, in MB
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
# The guest folder is written as "qnx-guest" (its link's name in the main checkout), under
# either of its names; anything else under the home folder as "~".
qemu_args=${qemu_args//"$(cd "$GUEST_DIR" && pwd -P)"/qnx-guest}
qemu_args=${qemu_args//"$GUEST_DIR"/qnx-guest}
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
