#!/usr/bin/env bash
# Put the Builder's own folder at the latest main, ready for the next milestone.
# Run it once before each new Builder session. Creates the folder the first time.
# Usage: agents/scripts/new-build.sh
set -euo pipefail
MAIN="$(cd "$(dirname "$0")/../.." && git rev-parse --show-toplevel)"
BUILD="${CLEARSWEEP_BUILD_WT:-$HOME/Documents/clearsweep-build}"
if [ ! -d "$BUILD" ]; then
  git -C "$MAIN" worktree add --detach "$BUILD" main
else
  [ -z "$(git -C "$BUILD" status --porcelain)" ] || { echo "The Builder's folder has uncommitted changes. Ask the Builder to commit them, or discard them, first."; exit 1; }
  git -C "$BUILD" checkout --quiet --detach main
fi
echo "Builder folder $BUILD is ready at main ($(git -C "$BUILD" rev-parse --short HEAD))."
