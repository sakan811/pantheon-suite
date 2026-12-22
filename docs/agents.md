# Sub-agents: roster, standing rule, chains

Moved out of the root `CLAUDE.md`. Read it before spawning any agent (the skill `agent-routing` is the short procedure).


The agents in [.claude/agents/](../.claude/agents) form a hierarchy by scope (mirrored for Antigravity in `.agents/plugins/pantheon/agents/`); `scripts/agents.sh gen` writes the module, repo and suite agents and the mirror, so edit `scripts/agents/`, not the generated files. The routing procedure, the agent roster and how to check an agent's answer are in the skill `agent-routing`: **invoke it before spawning any agent.**

- **Tier 1, the repository:** `repo-structure`, `repo-ci`, `repo-docs`, `repo-license`, `repo-agents` (read-only).
- **Tier 2, the suite:** `suite-shared` (`shared/ui`, `shared/dsp`, their consumers), `suite-consistency` (the modules against each other), `visual-reviewer`, `usability-reviewer`.
- **Tier 3, one plugin or app each:** `m-<name>` (`m-aegis`, ..., `m-olympus`, `m-orpheus`): `check diff|full`, `hunt <symptom>`, `feature <what>`; read-only, scoped to its folder.
- **Workers:** `builder` and `fixer` edit; `commit-writer` and `pr-writer` write to git and GitHub; `mix-engineer`, `mastering-engineer` change an Olympus session; `audio-qa-checker` reads audio. Each file owns its model, tools and report format.

**Standing rule (every task):** the main session is the **orchestrator**: it plans, routes (`scripts/facts.sh route` says who owns the changed files), writes short briefs (a mode, paths, one question), owns every decision, re-runs the checks itself and is the only one that talks to the user. Agents never call each other and never talk to the user. Each agent runs on the model its file sets (`## Models`); task size changes how many stages run, never whether the pipeline is used.

- **No invention:** counts, names and lists come from `scripts/facts.sh`, never from memory; a finding carries `path:line` plus the text that proves it, and the orchestrator opens the cited line before acting on a finding that changes code or a number. Mechanical `FAIL` lines from `facts.sh` need no agent.
- **Chains:** fix = owner finds → `fixer` → owner `check diff` (at most 2 rounds); feature = you design → `builder` (one at a time, never two editors on the same files) → owners in parallel → `fixer`; ship (only when the user asks to commit, push or open a PR) = checks pass → `commit-writer` → `pr-writer open` (auto-merge only with the method the user named) → on a red CI `pr-writer status` → fix chain. Fan out only for independent reads.
- **What a brief has** (workers; readers need less): goal and purpose; the files to read first (the module's `CLAUDE.md`); boundaries (what it may not touch, e.g. `shared/`, commits); exact foreground `scripts/build.sh ...` commands with a timeout (no background jobs); definition of done; a test for every defect or feature; concrete numbers; the report format.
- **The orchestrator itself (never delegated alone):** design, `shared/` design and verification, multi-plugin changes, the skills above, regenerating and looking at screenshots, `install-and-validate`. Re-run `scripts/build.sh` yourself, read risky code yourself (audio thread, locks, file and device I/O), scrutinize changed test expectations. Never claim "done" on an agent's word or with a background or unrun build.
- **Branches:** every new change gets its own branch (a plain `git switch -c`, never a git worktree), created before its first edit from an up-to-date `main`; nothing is created, edited, committed or pushed on `main`; it changes only through a merged PR. Commits and pushes happen only when the user asks; `commit-writer` commits by topic, never to `main`, pushes only when told. End a chain with a short report: what was found, what changed (`git diff --stat`), the check that ran and its result, and what is left.

## Models

No model is off limits, Opus included. Pick by what a wrong answer costs, not by habit; the `model:` line of each agent file is the default and the orchestrator may override it per call.

| Model | For | Agents |
|---|---|---|
| `opus` | writing new code, shared code, the two modules with the most size and threading, and judgement no script can check | `builder`, `suite-shared`, `m-olympus`, `m-themis`, `usability-reviewer`, `mastering-engineer` |
| `sonnet` | reading or fixing code within one module, comparing modules, splitting commits, looking at pictures, mixing | every other `m-<name>`, `suite-consistency`, `fixer`, `commit-writer`, `visual-reviewer`, `mix-engineer` |
| `haiku` | mechanical checks where a script or a tool gives the facts | `repo-*`, `pr-writer`, `audio-qa-checker` |

Module owners get their model from `models` in `scripts/agents.sh`. Skills set no `model:`: they run in the main session, and a pin would change the orchestrator's own model.
