#!/usr/bin/env bash
# secpol_record.sh <out>: copies secpolgenerate's record (missing rules, errors, unused rules) from
# the open-mode secpol guest into <out>/ and says whether any rule is missing.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: tools/secpol_record.sh <output folder>"
out=$1
[ "$GUEST_DIR" != "$MAIN_GUEST_DIR" ] || die "the measurement guest records nothing"

guest_lock
require_guest_up
mkdir -p "$out"
# The files are made as they are read, so their size is unknown and scp would copy nothing; cat
# reads them to the end.
for f in policy errors unused; do
    guest_ssh "cat /dev/secpolgenerate/$f" > "$out/$f" ||
        die "could not read /dev/secpolgenerate/$f; is the guest built with MODE=open?"
done

# Lines that are neither blank nor a comment: rules (policy, unused) or refused calls (errors).
count() {
    grep -cv -e '^[[:space:]]*$' -e '^[[:space:]]*#' "$1" || true
}
missing=$(count "$out/policy")
errors=$(count "$out/errors")
# Errors that name a ClearSweep process type; the rest come from the guest's own services.
ours=$(grep -cE 'type:(staged|camd|focusd|scand|superd|inspectd|httpd|csctl)_t' "$out/errors" || true)
echo "secpolgenerate's record copied to $(show_path "$out"): $missing line(s) of missing rules," \
     "$errors line(s) of errors ($ours naming a ClearSweep type), $(count "$out/unused") line(s)" \
     "of unused rules"
if [ "$errors" -ne 0 ]; then
    echo "== errors"
    grep -v -e '^[[:space:]]*$' -e '^[[:space:]]*#' "$out/errors"
fi
if [ "$missing" -ne 0 ] || [ "$ours" -ne 0 ]; then
    echo "== missing rules (policy)"
    cat "$out/policy"
    exit 1
fi
echo "secpol_record.sh: nothing missing"
