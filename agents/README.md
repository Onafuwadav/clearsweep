# How ClearSweep is built

Two Claude roles and one person:

- **Builder**: implements one milestone at a time from `agents/tasks/`, in its own git worktree,
  and hands off with a commit whose message starts `READY FOR REVIEW`.
- **Reviewer**: a fresh, headless Claude session started by `agents/scripts/review.sh`. It sees only
  the plan, the task, the rules and the committed code, never the Builder's conversation. It
  cannot edit anything; its findings are saved in `agents/review/`.
- **David**: picks the milestone, decides which findings get fixed, merges and pushes.

## Start a Builder

Start a new Remote Control session (spawn mode: worktree) and send:

> You are the Builder. Read agents/prompts/builder.md and follow it exactly. Your milestone is agents/tasks/01-skeleton.md.

## Reviews

- Automatic: keep `agents/scripts/watch-review.sh` running in its own terminal window.
- By hand: `agents/scripts/review.sh m01-skeleton`.
- A review that did not finish is kept as `*.partial` and retried after 15 minutes.

## Finish a milestone

1. Read the review in `agents/review/`. If it says FIX FIRST, paste the findings you agree with
   into the Builder's session.
2. When it says ACCEPT: `agents/scripts/accept.sh m01-skeleton`, then follow the steps it prints.

## Folders

- `agents/prompts/`: the two role prompts
- `agents/tasks/`: one task per milestone, with its "Done when"
- `agents/handoff/`: the Builder's factual handoff per milestone
- `agents/review/`: the Reviewer's findings
- `agents/scripts/`: the overseer and helper scripts
