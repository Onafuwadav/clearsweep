#!/usr/bin/env bash
# Runs the SDP's qcc with its environment loaded, as make's /bin/sh cannot source the bash script.
set -euo pipefail
. "$(dirname "$0")/common.sh"
load_sdp_env
exec qcc "$@"
