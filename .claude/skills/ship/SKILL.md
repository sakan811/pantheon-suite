---
name: ship
description: Commit the finished work on this branch, push it, open the pull request and merge it at once, without waiting for CI in the session. Use only when the user asks to ship, land or merge the work (or from skill dev-pipeline). Asked only to commit, or only to open a PR, do that stage alone.
argument-hint: "[rebase|squash|merge]"
---

Merge method: the one the user named, else `rebase` (it keeps the commits by topic). "At once" means the merge is armed as soon as the pull request exists: GitHub lands it the moment the required checks pass, and nobody sits waiting. The checks themselves are not skipped.

## A. Commit

1. Gate, on exactly what will be committed: `scripts/facts.sh repo`, `scripts/facts.sh suite`, and `scripts/build.sh <name> check` for each module changed. Reuse a result only if nothing changed since. Any `FAIL` or red check: stop, fix it first (`docs/agents.md`, fix chain). This matters more here than elsewhere: not every CI job is a required check, so a merge can land past a red one.
2. Not on `main`, and the branch's last pull request is not already merged (then branch again from `origin/main`).
3. `commit-writer` with the paths, the attribution lines of this session and, if stage B follows, "push". One small topic: commit it yourself.

## B. Pull request

1. `git fetch origin main`. If `main` moved and touches the same files, run `git merge origin/main` on the branch, then the gate again. Never force-push.
2. `git push -u origin <branch>`.
3. `pr-writer` `open <branch> into main`, auto-merge with the method, and the checks you ran with their results.

## C. Merge

`pr-writer` arms auto-merge, or merges at once when nothing is left to wait for. Check it yourself: `gh api repos/{owner}/{repo}/pulls/<n> --jq '[.state, .merged, .mergeable_state, .auto_merge.merge_method]'`.

- `merged` true: done. Armed: done here; go on with other work.
- Neither: report the reason GitHub gave. Never merge past a required check that is pending or red by using admin rights, never change branch protection, and never merge a pull request this work did not open. If the user wants a merge before CI, they say so for that pull request.

## D. Afterwards

Never sleep or poll. If `subscribe_pr_activity` is available, subscribe, and events wake the session; otherwise look once before the next topic and once before the final report.

- **Red CI:** `pr-writer status <n>` → reproduce it here → `fixer` → the gate → commit and push to the same branch (the merge stays armed; check that). At most 2 rounds, then turn auto-merge off, and tell the user.
- **Conflict:** B.1, then push.
- **Red on `main` after the merge:** a new branch and a new pull request that fixes it, or a revert if the cause is not clear within one round. Tell the user either way.
- **Merged:** `git fetch --prune origin`; the next change starts from `origin/main`.
