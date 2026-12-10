#!/usr/bin/env bash
# httpd_test.sh <frames>: starts the demo, checks httpd from the host (tools/httpd_check.py), stops.
set -euo pipefail
. "$(dirname "$0")/../qnx/common.sh"

[ $# -eq 1 ] && [ -n "$1" ] || die "usage: tools/httpd_test.sh <frames folder>"
frames=$1

"$REPO_DIR/tools/demo.sh" start "$frames"
failed=0
python3 "$REPO_DIR/tools/httpd_check.py" --port "$GUEST_HTTP_PORT" \
    --guest "$QNX_SCRIPT_DIR/guest.sh" --dir "$GUEST_WORK_DIR/demo" || failed=$((failed + 1))
if ! "$REPO_DIR/tools/demo.sh" stop; then
    echo "tools/httpd_test.sh: the demo did not stop cleanly" >&2
    failed=$((failed + 1))
fi
if [ "$failed" -ne 0 ]; then
    echo "tools/httpd_test.sh: $failed failure(s)" >&2
    exit 1
fi
echo "tools/httpd_test.sh: all checks passed"
