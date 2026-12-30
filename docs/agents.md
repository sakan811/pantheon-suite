# Sub-agents: roster, standing rule, chains

Moved out of the root `CLAUDE.md`. Read it before spawning any agent (the skill `agent-routing` is the short procedure).


The agents in [.claude/agents/](../.claude/agents) form a hierarchy by scope (mirrored for Antigravity in `.agents/plugins/pantheon/agents/`); `scripts/agents.sh gen` writes the module-owner, repo and suite agents and the mirror, so edit `scripts/agents/`, not the generated files. The routing procedure, the agent roster and how to check an agent's answer are in the skill `agent-routing`: **invoke it before spawning any agent.**

- **Tier 1, the repository:** `repo-structure`, `repo-ci`, `repo-docs`, `repo-license`, `repo-agents` (read-only).
- **Tier 2, the suite:** `suite-shared` (`shared/ui`, `shared/dsp`, their consumers), `suite-consistency` (the modules against each other), `visual-reviewer`, `usability-reviewer`.
- **Tier 3, one plugin or app:** `module-owner`, started once per module with its name in the brief: `check diff|full`, `hunt <symptom>`, `feature <what>`; read-only, scoped to its folder.
- **Workers:** `builder` and `fixer` edit; `commit-writer` and `pr-writer` write to git and GitHub; `mix-engineer`, `mastering-engineer` change an Olympus session; `audio-qa-checker` reads audio. Each file owns its model, tools and report format.

**Standing rule (every task):** the main session is the **orchestrator**: it plans, routes (`scripts/facts.sh route` says who owns the changed files), writes short briefs (a mode, paths, one question), owns every decision, re-runs the checks itself and is the only one that talks to the user. Agents never call each other and never talk to the user. Each agent runs on the model its file sets (`## Models`); task size decides how many stages run (`## The contract`, Proportion).

- **No invention:** counts, names and lists come from `scripts/facts.sh`, never from memory ([facts in prose](conventions.md#facts-in-prose)); a finding carries `path:line` plus the text that proves it, and the orchestrator opens the cited line before acting on a finding that changes code or a number. Mechanical `FAIL` lines from `facts.sh` need no agent.
- **Chains:** fix = owner finds → `fixer` → owner `check diff` (at most 2 rounds); feature = you design and write the contract → `builder` (one at a time, never two editors on the same files) → owners in parallel → `fixer`; ship (only when the user asks to commit, push or open a PR) = checks pass → `commit-writer` → `pr-writer open` → `scripts/merge.sh` by the orchestrator, only when the user asked for the merge (by the method they named, else rebase) → on a red CI `pr-writer status` → fix chain. The skill `land` holds the ship chain's steps, and `dev-pipeline` runs all the chains for a list of tasks up to the merge; asking for either is asking to commit, push and merge. Fan out only for independent reads.
- **What a brief has** (workers; readers need less): goal and purpose; the contract (`## The contract`; for a small slice, one named check); the files to read first (the module's `CLAUDE.md`); boundaries (what it may not touch, e.g. `shared/`, commits); exact foreground `scripts/build.sh ...` commands with a timeout (no background jobs); definition of done; a test for every defect or feature; concrete numbers; the report format.
- **The orchestrator itself (never delegated alone):** design, `shared/` design and verification, multi-plugin changes, the skills above, regenerating and looking at screenshots, `install-and-validate`. Re-run `scripts/build.sh` yourself, read risky code yourself (audio thread, locks, file and device I/O), scrutinize changed test expectations. Never claim "done" on an agent's word or with a background or unrun build.
- **Branches:** every new change gets its own branch (a plain `git switch -c`, never a git worktree), created before its first edit from an up-to-date `main`; nothing is created, edited, committed or pushed on `main`; it changes only through a merged PR. Commits and pushes happen only when the user asks; `commit-writer` commits by topic, never to `main`, pushes only when told. End a chain with a short report: what was found, what changed (`git diff --stat`), the check that ran and its result, and what is left.

## The to-do list

[TODO.md](TODO.md) is the only place for what is left, what is in hand and where that stands; `scripts/todo.py` writes it (its header lists the verbs). An item goes `add` → `start` (this branch, its proof named) → `note` (as often as something would be lost) → `prove`, or `park` with what it waits for. The skill `work-the-list` goes from item to item by itself. These hold every agent to it:

- `scripts/facts.sh repo` (the `todo` line; also in CI and before an agent ends its turn with uncommitted changes) fails on a checkbox, a to-do heading or file, or a marker in the source anywhere else, on an item without the one form, and on a branch that changes code but no item.
- `scripts/hooks/guard.py` refuses an edit of code (Edit and Write; not of documents) on a branch with no item in hand. A change after the tick needs `start <id>` again, and so its proof again.
- `scripts/hooks/start.sh` tells a session that begins, resumes or was compacted the item in hand, its proof and its note.
- `scripts/hooks/finish.sh` asks for a note when files changed after the last one, and in a run gives the session that began it the next item instead of ending the turn. It lets an agent wait for its background tasks, and ends the run when nothing moved since it last asked, or after `MOST_ASKS` times without a commit, a tick or an item set aside.
- `scripts/todo.py done` refuses a `fix` or `work`: only a proof that ran ticks one, and `check` finds one ticked by hand. After two failures only `again`, with what the user decided, starts it. Whether the proof covers the item is the reviewer's to judge.
- `scripts/hooks/guard.py` refuses a commit with the same faults (for an agent that runs this repository's hooks; the others meet the check in CI).

**What a program can test, a person is not asked to.** Before you leave a `hand` item, look for a proof: a group of a check program, or a script in `scripts/proofs/` that measures what one would listen for. `scripts/todo.py proof <id> "<proof>"` names it, and `scripts/todo.py prove` runs what is named and ticks only what passes. A proof covers the whole sentence of its item: what it leaves out becomes an item of its own. Like a test, it is seen to fail first. How a sound pleases, a real device, a native dialog and a DAW stay with a person.

A sub-agent does not edit the list. What its report names as unfixed, unverified or out of scope, the orchestrator adds, or says why not.

No script can tell that a gap was left out: a reviewer who finds one unlisted reports it.

## The contract

Agents judge their own work kindly and stop early; a list agreed before the code is what a reviewer can hold them to. So a feature starts with numbered lines, each one thing a user can do or see afterwards and the check that proves it:

`3. Removing the reference frees its memory and turns REF off; undo is not offered. - ThemisSmoke: "the reference is gone"`

- The same lines go, word for word, to `builder` (builds to them, reports each) and to the owner's `check diff` (judges each: met with proof, or NOT MET). A line changes only by the orchestrator's decision, never to fit what was built.
- Work of several slices, or longer than one session, keeps its contract lines in [TODO.md](TODO.md) as `work` items (`scripts/todo.py add <module> work "..."`), ticked by `prove` only when the check has run and passed. A new session is told the item in hand; it reads `git log` too, then does one item at a time and commits it when asked. A ticked item lands with its branch, and a later branch removes it (`scripts/todo.py clear`); what is left undone stays in the list.
- Proportion: a change one script or test fully checks needs no contract and no reviewer (a typo, a link, a comment); the audio thread, locks, files and saved sessions always get both.
- Every stage here stands for something a model could not do reliably alone. When one stops finding anything, drop it, one at a time, and see whether faults come through.

Sources: Anthropic, [Effective harnesses for long-running agents](https://www.anthropic.com/engineering/effective-harnesses-for-long-running-agents) and [Harness design for long-running apps](https://www.anthropic.com/engineering/harness-design-long-running-apps); [Claude Code best practices](https://code.claude.com/docs/en/best-practices).

## Models

No model is off limits, Opus included. Pick by what a wrong answer costs, not by habit; the `model:` line of each agent file is the default and the orchestrator may override it per call.

| Model | For | Agents |
|---|---|---|
| `opus` | writing new code, shared code, the two modules with the most size and threading, and judgement no script can check | `builder`, `suite-shared`, `module-owner` for Olympus and Themis (override per call), `usability-reviewer`, `mastering-engineer` |
| `sonnet` | reading or fixing code within one module, comparing modules, splitting commits, looking at pictures, mixing | `module-owner` for every other module, `suite-consistency`, `fixer`, `commit-writer`, `visual-reviewer`, `mix-engineer` |
| `haiku` | mechanical checks where a script or a tool gives the facts | `repo-*`, `pr-writer`, `audio-qa-checker` |

Skills set no `model:`: they run in the main session, and a pin would change the orchestrator's own model.
