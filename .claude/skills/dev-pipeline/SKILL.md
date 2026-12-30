---
name: dev-pipeline
description: Take one or more tasks from request to merged pull request with the repo's agents, in a loop like CI (build, check, review, fix, commit), then ship without waiting. Use when asked to run the pipeline, or to do a task "end to end", "all the way", "and merge it". Not for a plain fix or feature request that says nothing of shipping.
argument-hint: <task, or a list of tasks>
---

You orchestrate; agents do the work. Invoking this skill is the user's request to commit, push, open the pull request and merge it for the tasks given, so do not stop to ask between stages. It asks for nothing else: every rule in the root CLAUDE.md stands. Which agent and what a brief holds: skill `agent-routing`. This file owns only the loop.

## 1. Plan (once)

1. Split the request into tasks, each one topic that can merge alone. Tasks that need each other's code are one topic: one branch, one pull request.
2. For each, write the contract (`docs/agents.md`, `## The contract`); with several tasks, keep them in `docs/TODO.md` as that section says. Each is in hand (`scripts/todo.py start`) while you make it, its `note` kept up to date, and ticked by `prove`.
3. **Settle now what needs the user:** the approval gates in the root CLAUDE.md (dependencies, architecture, parameter IDs) and any choice only they can make. Ask all of it in one question; meanwhile start the tasks it does not block.
4. `git fetch origin main && git switch --no-track -c <topic> origin/main`. If there are uncommitted changes you did not make, stop and ask whose they are.

## 2. Loop (each task, until green)

| Task | Make | Review (`check diff`) |
|---|---|---|
| bug | `module-owner` `hunt` → `fixer`, with a test that failed before | the same `module-owner` |
| feature, new code | you design → `builder`, one slice at a time | `module-owner`; `visual-reviewer` if a picture changed |
| parameter, `shared/`, new plugin | its skill (`plugin-parameter-change`, `shared-change`, `new-plugin`) | the owners `route` names |
| docs, CI, agents, licence | `fixer`, or you | the `repo-*` agent `route` names |

1. **Make** the change. One editor at a time.
2. **Check**, yourself, in the foreground: `scripts/facts.sh repo` and `scripts/facts.sh suite` in parallel, and `scripts/build.sh <name> check` for each module changed, one after another (each build already uses every core).
3. **Review:** `scripts/facts.sh route`, then all owners it names in parallel, since they only read. Give them the contract. Run this beside the build when the code is no longer being edited. A change a script fully checks needs no reviewer.
4. **Green** = no `FAIL`, every check passed, every contract line met with proof, and no open finding that you confirmed at its line. Then do stage A of skill `land` (commit) and take the next slice.
5. **Red** = `fixer` with the exact failing line or finding, then from step 2 again. Re-run what failed first, then the whole gate once before green. **At most 2 rounds.** Still red: do not ship this task; keep its branch, tell the user what fails and what was tried, and go on with a task that does not depend on it.

Never reach green by weakening a test, a threshold or a contract line.

## 3. Ship and go on

1. Invoke skill `land` for the topic. It arms the merge and returns; do not wait for CI. **One pull request is armed at a time**, because two that pass apart can break `main` together: with one still pending, open the next and leave it unarmed until that one lands, then take the new `main` (`land`, B.1) and arm it.
2. Start the next topic from a fresh `origin/main`. If it turns out to need a pull request that has not landed, take another topic first; with none left, continue on that pull request's branch.
3. Before each new topic and once at the end, look at every pull request still open (`land`, stage D). A red one comes before new work.

## Report

First put what is left in `docs/TODO.md` (`scripts/todo.py add`). Then one line per task: merged, armed (waiting for CI), open behind another, or stopped and why; the pull request; the checks that ran with their result; what was not checked. Say "merged" only when GitHub says so.
