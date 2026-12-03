#!/usr/bin/env bash
# Optional automatic overseer. Every minute it looks for milestone branches (m01-..., m02-...)
# whose latest commit starts with "READY FOR REVIEW" and that have no finished review yet, and
# runs agents/scripts/review.sh on each. A review that failed is retried after 15 minutes.
# Leave it running in its own tmux window. Stop it with Ctrl+C.
set -uo pipefail
MAIN="$(cd "$(dirname "$0")/../.." && git rev-parse --show-toplevel)"
echo "Watching milestone branches in $MAIN. Ctrl+C to stop."
while true; do
  for REF in $(git -C "$MAIN" for-each-ref --format='%(refname:short)' 'refs/heads/m[0-9]*'); do
    SUBJ="$(git -C "$MAIN" log -1 --format=%s "$REF")"
    HASH="$(git -C "$MAIN" rev-parse --short "$REF")"
    OUT="$MAIN/agents/review/$REF-$HASH.md"
    case "$SUBJ" in
      "READY FOR REVIEW"*)
        [ -e "$OUT" ] && continue
        if [ -e "$OUT.partial" ] && [ -n "$(find "$OUT.partial" -mmin -15 2>/dev/null)" ]; then continue; fi
        echo "$(date +%H:%M) $REF is ready, starting a fresh Reviewer"
        "$MAIN/agents/scripts/review.sh" "$REF" || echo "$(date +%H:%M) Review of $REF did not finish" ;;
    esac
  done
  sleep 60
done
