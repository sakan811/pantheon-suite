---
name: agent-routing
description: Choose and brief the agents for a task in this repo (which tier, which agent, in what order, with what brief, and how to check their answers). Use at the start of any task that reads, reviews, fixes or builds more than one file, before spawning an agent.
---

The agents are in three tiers by scope, plus workers. An agent never calls another; you (the orchestrator) route. A tier is a scope: the narrower the agent, the less it reads and the less it can make up.

| Tier | Agents (read-only) | Scope |
|---|---|---|
| 1 repo | `repo-structure`, `repo-ci`, `repo-docs`, `repo-license`, `repo-agents` | the repository itself: layout, `.github`, root docs, licences, the agent files |
| 2 suite | `suite-shared`, `suite-consistency` (and the reviewers `visual-reviewer`, `usability-reviewer`) | `shared/` and how the 18 modules compare |
| 3 module | `module-owner`: one agent for every plugin and app, told in its brief which one | one folder, its own CLAUDE.md |
| workers | `builder`, `fixer` (edit); `commit-writer`, `pr-writer` (git, GitHub); `mix-engineer`, `mastering-engineer`, `audio-qa-checker` | one briefed job |

## Route

1. **Ask the shell, not yourself:** `scripts/facts.sh route` (against `origin/main`) prints which agent owns each changed file. `scripts/facts.sh repo|suite|module <name>` prints the facts (counts, lists, mechanical `FAIL`s). Mechanical `FAIL` lines need no agent: hand them to `fixer` as they are.
2. **Pick the narrowest owner.** A bug or feature in one module: `module-owner` with its name (`hunt`, `feature`). A diff: the owners from `route`, `check diff`, in parallel (they only read). `shared/` touched: `suite-shared`, then build every consumer it lists. More than one module changed: add `suite-consistency`. A doc, CI, licence or agent-file change: the tier-1 agent for it. "Is the repo in order": `repo-*` all, in parallel.
3. **Fix chain:** owner agent (finding) → `fixer` with the finding text (only what has evidence) → the owner again, `check diff` (at most 2 rounds). New work: you design and write the contract (`docs/agents.md`, `## The contract`), `builder` one slice at a time, owners check it in parallel, `fixer`, owner once more.
4. **Brief = a path and a mode, not the story.** Give: the agent's mode (`check diff`, `hunt <symptom>`, `feature <what>`), the paths, the one question. Do not paste the conversation or the CLAUDE.md: the agent reads its own. Never ask two agents the same question.

## Model

Each agent file sets its model (policy: `docs/agents.md`, `## Models`). Give `module-owner` `opus` for Olympus and Themis. Override it per call when the task calls for more or less than the default: `opus` for a hunt across threads, a design question or an audit the default got wrong; `haiku` for a mechanical read.

## Check what comes back (agents can be wrong)

- A finding is acted on only if it has `path:line` plus evidence. Open the line yourself for any finding that changes code or a number (the top 3 at least, all for `BUG`); drop what the line does not show, and say so.
- A count or name in a report that is not in a `facts.sh` output or a command it lists under `Checked:` is a guess; re-run the command.
- `OUT OF SCOPE` lines are routing information: send that question to the owner named by `route`, not to the same agent again.
- Only you talk to the user; relay findings as `path:line - problem`, with what you verified and what you did not.

## Token rules

Run `facts.sh` once and pass its result in the brief when several agents need it. Prefer one owner over a fan-out; fan out only for independent reads. Do not read an agent's whole target files yourself to second-guess it; open the cited lines.
