#!/usr/bin/env bash
# Run this yourself, after reading the review and deciding the milestone is done.
# It saves the review record and merges the milestone branch into main. It does not push.
# Usage: agents/scripts/accept.sh m01-skeleton
set -euo pipefail
BRANCH="${1:?usage: agents/scripts/accept.sh <branch>}"
MAIN="$(cd "$(dirname "$0")/../.." && git rev-parse --show-toplevel)"
cd "$MAIN"
[ "$(git branch --show-current)" = "main" ] || { echo "This folder is not on main. Run: git switch main"; exit 1; }
rm -f agents/review/*.partial
git add agents/review
git diff --cached --quiet || git commit -q -m "Review record for $BRANCH"
git merge --no-ff "$BRANCH" -m "Merge $BRANCH"
echo "Merged $BRANCH into main."
echo "Next:"
echo "  1. git push"
echo "  2. End the Builder's session in the app."
echo "  3. git worktree list    (if the Builder's folder under .claude/worktrees is still listed:"
echo "     git worktree remove <that folder>)"
echo "  4. git branch -d $BRANCH, and git branch -D any leftover worktree-bridge-... branch"
