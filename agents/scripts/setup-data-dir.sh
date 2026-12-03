#!/usr/bin/env bash
# Write the data folder's path into the project settings, CLAUDE.md and the task files.
# First time:  agents/scripts/setup-data-dir.sh /absolute/path/to/clearsweep-data
# To move it:  agents/scripts/setup-data-dir.sh /new/path /old/path
set -euo pipefail
DIR="${1:?usage: agents/scripts/setup-data-dir.sh /absolute/new/path [/absolute/old/path]}"
OLD="${2:-__DATA_DIR__}"
case "$DIR" in /*) ;; *) echo "Give an absolute path starting with /"; exit 1 ;; esac
[ -d "$DIR" ] || { echo "No such folder: $DIR"; exit 1; }
DIR="${DIR%/}"; OLD="${OLD%/}"
cd "$(dirname "$0")/../.."
FILES=".claude/settings.json CLAUDE.md agents/tasks/*.md"
grep -q -- "$OLD" $FILES || { echo "Nothing to change: '$OLD' is not in $FILES"; exit 0; }
sed -i "s#${OLD}#${DIR}#g" $FILES
python3 -c "import json; json.load(open('.claude/settings.json'))" && echo "Data folder set to $DIR"
