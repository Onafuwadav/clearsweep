#!/usr/bin/env bash
# Overseer: review one milestone branch with a fresh, headless Reviewer, in a clean copy of
# exactly what the Builder committed. The Reviewer gets a fixed prompt from main and nothing
# from the Builder's conversation.
# Usage: agents/scripts/review.sh m01-skeleton
set -euo pipefail
BRANCH="${1:?usage: agents/scripts/review.sh <branch, for example m01-skeleton>}"
MAIN="$(cd "$(dirname "$0")/../.." && git rev-parse --show-toplevel)"
REVIEW_WT="${CLEARSWEEP_REVIEW_WT:-$HOME/Documents/clearsweep-review}"
N="$(printf '%s' "$BRANCH" | sed -n 's/^m\([0-9][0-9]*\)-.*/\1/p')"
[ -n "$N" ] || { echo "Branch name must look like m01-name"; exit 1; }
git -C "$MAIN" rev-parse --verify --quiet "refs/heads/$BRANCH" >/dev/null || { echo "No branch called $BRANCH"; exit 1; }
TASK="$(ls "$MAIN"/agents/tasks/"$N"-*.md 2>/dev/null | head -n1 || true)"
[ -n "$TASK" ] || { echo "No agents/tasks/$N-*.md in $MAIN"; exit 1; }
# Only one review at a time: they all share the Reviewer's copy, and a second review would
# switch it to a different commit under the first one.
exec 9>"$MAIN/.git/clearsweep-review.lock"
if ! flock -n 9; then echo "Another review is running. Waiting for it to finish..."; flock 9; fi

HASH="$(git -C "$MAIN" rev-parse --short "$BRANCH")"

# A separate worktree for the Reviewer, set to the Builder's last commit.
if [ ! -d "$REVIEW_WT" ]; then
  git -C "$MAIN" worktree add --detach "$REVIEW_WT" "$BRANCH" >/dev/null
else
  git -C "$REVIEW_WT" checkout --quiet --detach --force "$BRANCH"
  git -C "$REVIEW_WT" clean -fdxq
fi

# The overseer prepares the branch's changes, so the Reviewer needs no git permissions.
IN="$REVIEW_WT/.review-input"
mkdir -p "$IN"
git -C "$REVIEW_WT" log --oneline main..HEAD > "$IN/commits.txt"
git -C "$REVIEW_WT" diff --stat main...HEAD > "$IN/diffstat.txt"
git -C "$REVIEW_WT" diff main...HEAD > "$IN/full.diff"
git -C "$REVIEW_WT" diff --stat main...HEAD -- docs agents CLAUDE.md .claude include/clearsweep.h > "$IN/protected-changes.txt"

mkdir -p "$MAIN/agents/review"
OUT="$MAIN/agents/review/$BRANCH-$HASH.md"
PARTIAL="$OUT.partial"
PROMPT_FILE="$(mktemp)"
{
  cat "$MAIN/agents/prompts/reviewer.md"
  printf '\n## This review\n'
  printf -- '- Trusted task file: %s\n' "$TASK"
  printf -- '- Trusted plan: %s/docs/plan.md\n' "$MAIN"
  printf -- '- Trusted rules: %s/CLAUDE.md\n' "$MAIN"
  printf -- '- Code under review: the current folder, commit %s of branch %s.\n' "$HASH" "$BRANCH"
  printf -- '- Prepared by the overseer in .review-input/: commits.txt, diffstat.txt, full.diff and protected-changes.txt (all compared with main).\n'
} > "$PROMPT_FILE"

echo "Reviewing $BRANCH at $HASH. This takes a few minutes..."
STATUS=0
( cd "$REVIEW_WT" && claude -p --settings "$MAIN/.claude/reviewer.json" --add-dir "$MAIN" < "$PROMPT_FILE" ) > "$PARTIAL" || STATUS=$?
rm -f "$PROMPT_FILE"

# Keep the review only if the Reviewer finished and wrote a verdict line. Claude Code may print
# warnings (such as the Edit(*) notice) before the review, so look for the verdict anywhere.
FIRST="$(grep -m1 'Verdict:' "$PARTIAL" 2>/dev/null || true)"
case "$STATUS:$FIRST" in
  0:*Verdict:*)
    mv "$PARTIAL" "$OUT"
    echo "Review saved: $OUT"
    echo "$FIRST" ;;
  *)
    echo "The review did not finish (exit code $STATUS). What it wrote is in $PARTIAL."
    echo "The watcher will try again in about 15 minutes, or run this script again yourself."
    exit 1 ;;
esac
