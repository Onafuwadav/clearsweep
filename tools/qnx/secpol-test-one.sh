#!/bin/sh
# secpol-test-one.sh <frames>, in the guest: staged as staged_t, then each probe case as its type.
frames=$1
if [ -z "$frames" ]; then
    echo "usage: secpol-test-one.sh <frames folder>" >&2
    exit 2
fi
if [ ! -e /proc/boot/secpol.bin ]; then
    echo "secpol-test-one.sh: this guest runs no security policy" >&2
    exit 1
fi
# secpolgenerate serves its record here only in open mode, where nothing is refused.
open_mode=0
[ -e /dev/secpolgenerate/policy ] && open_mode=1
fail=0
pass=0

for p in /dev/focus /dev/cam0; do
    if [ -e "$p" ]; then
        echo "secpol-test-one.sh: $p already exists; is another ClearSweep process running?" >&2
        exit 1
    fi
done
on -T staged_t ./staged -c demo.conf -f "$frames" > staged.out 2>&1 < /dev/null &
staged=$!
n=0
while [ ! -e /dev/focus_sim ]; do
    n=$((n + 1))
    if [ "$n" -gt 100 ] || ! kill -0 "$staged" 2>/dev/null; then
        echo "secpol-test-one.sh: staged did not start" >&2
        cat staged.out >&2
        kill "$staged" 2>/dev/null
        exit 1
    fi
    sleep 0.1
done

# probe <type> <open|attach> <path> <allowed|error name>: one case; in secure mode the outcome
# must match, in open mode it is only printed.
probe() {
    line=$(on -T "${1}_t" ./secpol_probe "$2" "$3" 2>&1)
    echo "$line"
    if [ "$open_mode" -eq 1 ]; then
        return
    fi
    case "$4" in
        allowed) want="as ${1}_t: allowed" ;;
        *)       want="as ${1}_t: refused, $4 " ;;
    esac
    case "$line" in
        *"$want"*) pass=$((pass + 1)) ;;
        *) echo "  FAIL: expected $4" >&2; fail=$((fail + 1)) ;;
    esac
}

echo "== controls: what the policy allows"
probe focusd open /dev/focus allowed
probe camd open /dev/focus_sim allowed
probe camd attach /dev/cam0 allowed
echo "== refusals"
probe inspectd open /dev/focus EPERM
probe httpd open /dev/focus EPERM
probe focusd open /dev/focus_sim EPERM
probe camd open /dev/focus EPERM
probe staged attach /dev/cam0 EACCES

kill "$staged" 2>/dev/null
wait "$staged" 2>/dev/null
if [ "$open_mode" -eq 1 ]; then
    echo "secpol-test-one.sh: open mode, so nothing is refused; outcomes printed only"
    exit 0
fi
echo "secpol-test-one.sh: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
