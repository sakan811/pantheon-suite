# CLAUDE.md

Rules for the whole repository. A module's own rules are in `plugins/<name>/CLAUDE.md` or `apps/<name>/CLAUDE.md` (read when you work there). Every fact lives in one place, the code first; the others link to it, and `scripts/claims.py` compares what prose repeats ([rule](docs/conventions.md#facts-in-prose)). Every session loads this file, so it holds only what every task needs.

## Find your way: ask the scripts before opening files

```bash
scripts/map.sh                       # the whole repository: modules with sizes, shared headers with their purpose
scripts/map.sh <name> [text]         # one module's files, each with its size and purpose (`tests` for its test files)
scripts/map.sh find <word> [name]    # where a function, class or constant is defined
scripts/facts.sh module <name>       # its targets, tests, shared headers, and its docs by line number
scripts/build.sh <name> [check]      # build and run its checks: prints the failures and the log paths (-v: everything)
scripts/build.sh <name> ui=<group>   # one group of a check program that takes one (also tests=<group>)
scripts/facts.sh repo && scripts/facts.sh suite   # every rule a script can check
```

- **A task in one module:** its `CLAUDE.md`, then the map narrowed to the topic, then only the files the map names. Read a rule's full text (`docs/RULES.md`, `ARCHITECTURE.md` or `INVARIANTS.md`: search its title) before editing the code it names.
- **A broad task** (compare modules, change something everywhere, "how does the suite do X"): `scripts/map.sh`, [docs/MODULES.md](docs/MODULES.md) (roles and how modules connect), then `scripts/map.sh find <word>` or one Grep across `plugins apps shared`. Open one module as the example and check the rest by search, not by reading each. If many files must be read, have read-only agents each return a short answer with `path:line`.
- Never read a file over 400 lines whole, and search a log instead of printing it.

| The task | Start with |
|---|---|
| a new parameter, control or setting | skill `plugin-parameter-change` |
| anything under `shared/` | that folder's `CLAUDE.md`, skill `shared-change` |
| a new plugin | skill `new-plugin` |
| build, install, `auval` | skill `install-and-validate` |
| arranging, sound design; mixing, mastering; audio QA | skills `olympus-arrange-sound`, `olympus-mix-master`, `audio-qa` |
| commit, push, PR, merge | only when asked: skill `land`; from task to merge: `dev-pipeline` |
| what is left; go on by yourself, long | `scripts/todo.py [module]`; skill `work-the-list` |

Invoke a matching skill before you start, unprompted. Skills live in [.claude/skills/](.claude/skills), and a new one gets a line above and a `description` that starts with the request it answers; [AGENTS.md](AGENTS.md) is a link to this file, for other tools.

## Rules that always hold

- **Ask first** before adding or removing a dependency (`cmake/Juce.cmake` and third-party code included), changing the dependency direction or shared architecture, or changing or removing a parameter ID.
- **Branches:** every change on its own branch from an up-to-date `main` (`git switch -c`, no worktree), created before the first edit. Never edit, commit or push on `main`. Commit and push only when asked, by topic.
- **A feature starts with its contract:** numbered lines of what a user can then do, and the check that proves each ([docs/agents.md](docs/agents.md#the-contract)).
- **One to-do list, [docs/TODO.md](docs/TODO.md):** work on code starts as an item in hand (`scripts/todo.py start`), keeps where it stands there (`note`) and ends ticked by its proof (`prove`); what you leave unfinished or unchecked becomes an item (`add`), not a comment, a file or a line in your answer alone. Hooks hold you to it.
- **A new test is seen to fail** without the change it is for.
- **At most 2 rounds** of autonomous fixing or CI retries, then ask the user.
- **The writer does not review:** an independent `check diff` and `scripts/facts.sh repo` before a commit or PR. A change a script checks fully (a typo, a link) needs no agent. Never say "done" on an agent's word or an unrun build.
- **Split by topic:** a source file has at most 1500 lines; put code in a `.cpp` per topic, and start every file with one comment saying what it is for (the map prints its first sentence). `facts.sh repo` checks both.
- A convention corrected twice becomes a check in `scripts/facts.sh`, a hook or a test, not more prose. Hooks ([scripts/hooks/](scripts/hooks)) and CI refuse what breaks the rules above.

## Layout and dependency direction

```
shared/ui/       the interface kit (JUCE GUI, header-only)       plugins/<name>/  one self-contained plugin each
shared/dsp/      DSP more than one module uses (namespace pdsp)  apps/<name>/     Orpheus (pitch editor), Olympus (studio)
shared/mcp/      the MCP servers' shared part (namespace pmcp): every module has `<Name>Mcp`; `scripts/mcp.sh` registers them
```

- `plugins/*` and `apps/*` depend on `shared/*`, never the reverse, and never on each other; code two of them need moves to `shared/`, which knows nothing about any plugin. Themis alone splits `core/`, `plugin/` and `tests/`.
- There is no root CMake project: each module builds from its own folder and fetches JUCE at the one version in [cmake/Juce.cmake](cmake/Juce.cmake). The order of the mixing and mastering chains is in [README.md](README.md#mix-and-master-with-the-suite).
- **An app may host plugins, at run time only.** Olympus hosts any VST3 (and any Audio Unit on macOS) its scan finds and links none of their code. `suiteNames()` in `apps/olympus/Source/Catalog.h` lists the suite's product names; a new plugin is added there (a test compares).

## Building and checking

[scripts/build.sh](scripts/build.sh) is the one way to configure, build and check; its header says what it takes. After a change in `shared/`, run it for every consumer. It installs nothing into `~/Library/Audio/Plug-Ins`, with two exceptions on macOS: [docs/conventions.md](docs/conventions.md#installing-on-build).

## Module conventions & defaults

In full in [docs/conventions.md](docs/conventions.md#module-conventions--defaults); read it before editing a plugin's code. Always:

- **Audio thread:** allocates nothing, takes no lock, replaces NaN and infinity with 0 on input. Parameter IDs are permanent.
- **Code:** Allman braces, a space before call parentheses, `juce::` qualified in headers; comments say *why*. A README claim is backed by a test.
- **Done:** a DSP change passes `*Tests` and the README's numbers match; a UI or parameter change passes `*UiCheck`.

## Documentation shows the plugin

A README's pictures are made by the module's `Snapshot` target, never by hand. **A change that appears in a picture is not done until the pictures are regenerated, looked at, and the captions still hold** ([docs/conventions.md](docs/conventions.md#documentation-shows-the-plugin)).

## Sub-agents: the main session is the orchestrator

Invoke the skill `agent-routing` before spawning any agent ([docs/agents.md](docs/agents.md) has the roster and chains). One agent, `module-owner`, reviews any plugin or app its brief names; `scripts/facts.sh route` says who owns the changed files. Counts, names and lists come from `scripts/facts.sh`; a finding carries `path:line`, and you open it before changing code. Agent files are generated: edit `scripts/agents/`, run `scripts/agents.sh gen`.

## Licence and CI

- AGPL-3.0-or-later, source only: no binaries, releases or artifact uploads. Every source file starts with `SPDX-License-Identifier: AGPL-3.0-or-later` and `Copyright (C) 2026 The Pantheon authors`.
- Never name another company's product in a UI, a source comment or a test. Docs never name the JUCE version.
- Nothing private leaves: [the rule](docs/conventions.md#private-details). CI details: [there too](docs/conventions.md#licence-and-ci-in-detail).
