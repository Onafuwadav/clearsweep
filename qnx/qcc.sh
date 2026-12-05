#!/usr/bin/env bash
# qnx/qcc.sh: run the SDP's qcc with the SDP environment loaded, so the Makefile (whose recipes
# run in /bin/sh, which cannot source the SDP's bash-only script) can call it like a compiler.
# All arguments go to qcc unchanged.
#
# qcc is documented in the SDP at
#   com.qnx.doc.neutrino.utilities/topic/q/qcc.html (Utilities Reference, "q++, qcc").
set -euo pipefail
. "$(dirname "$0")/common.sh"
load_sdp_env
exec qcc "$@"
