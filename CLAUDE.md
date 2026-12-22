# CLAUDE.md

Rules for the repository as a whole. Each plugin has its own CLAUDE.md in `plugins/<name>/`, and each app in `apps/<name>/` (Claude Code reads it when you
work in that folder); it owns that plugin's architecture, commands and invariants. This file owns only what crosses plugins.
The same rule as in the plugins applies here: every fact lives in one place, the others link to it.

## Quick commands (verify & prove a change works)

```bash
scripts/facts.sh repo && scripts/facts.sh suite   # single check for repo rules, links, licences, CI, agent mirror & shared deps
scripts/build.sh <name> check                     # build & test one plugin or app (*Tests + *UiCheck)
scripts/agents.sh check                           # verify .claude/agents and .agents/plugins/pantheon/agents match scripts/agents/
```

## Start here (the map, top-down)

Bigger picture: [docs/MODULES.md](docs/MODULES.md) (every plugin and app: role, chain stage, how they connect, where its detail is). Other reference: [docs/STATUS.md](docs/STATUS.md) (what is not yet in line, CI coverage), [docs/agents.md](docs/agents.md) (agent roster and chains), [docs/crud-audit.md](docs/crud-audit.md) (open findings of the CRUD audit).

Read in this order and stop when you have what the task needs; each level owns only its own facts and links up, never copies.

1. **This file**: rules that cross modules (below). The product list, the 11-stage chain and the build commands are in [README.md](README.md); it is the one index of the plugins and apps, so this file does not repeat it.
2. **The suite's shared code**, read when the task touches it: [shared/ui/CLAUDE.md](shared/ui/CLAUDE.md) (interface kit), [shared/dsp/CLAUDE.md](shared/dsp/CLAUDE.md) (shared DSP). Build tooling: [scripts/build.sh](scripts/build.sh), [cmake/Juce.cmake](cmake/Juce.cmake). CI: [.github/](.github).
3. **One plugin or app**: `plugins/<name>/CLAUDE.md` or `apps/<name>/CLAUDE.md` (short: layout, one line per rule, where each fact lives; the full rule text is in its `docs/RULES.md`, `ARCHITECTURE.md` or `INVARIANTS.md`: search the title there), then its `README.md` (what it does, what was measured, `## Build & develop`). Every one of them has `Source/`, `Tests/`, `docs/` and `CMakeLists.txt`; Themis alone splits `core/` + `plugin/` and `tests/`.

| The task is | Start with | Then |
|---|---|---|
| a bug in one module | that module's `CLAUDE.md` | `bug-hunter` → `fixer` → `code-checker` (`## Sub-agents`) |
| a feature in one module | that module's `CLAUDE.md`; a parameter or setting → skill `plugin-parameter-change` | `builder` → checkers (`## Sub-agents`) |
| a new plugin | skill `new-plugin` | |
| anything under `shared/` | the folder's `CLAUDE.md`, skill `shared-change` | build every consumer |
| build, install, `auval` | `scripts/build.sh`; skill `install-and-validate` to install | |
| mixing, mastering, QA of audio | skills `olympus-mix-master`, `audio-qa` | `mix-engineer`, `mastering-engineer`, `audio-qa-checker` |
| docs, counts, captions | `## Documentation shows the plugin` | `doc-checker` |
| commit, push, PR | only when asked: `## Sub-agents` (ship chain) | |

Where the tools look: **Claude Code** reads `CLAUDE.md` in the folder you work in and its parents, `.claude/skills/`, and `.claude/agents/`; **Antigravity** (and other tools) read [AGENTS.md](AGENTS.md) (a symlink to this file), `.agents/skills.json` (points at `.claude/skills`), and `.agents/plugins/pantheon/agents/` (mirrored by `scripts/agents.sh gen`).

## Harness & governance rules

- **Approval gates:** require explicit user approval before adding or removing dependencies (including `cmake/Juce.cmake` or third-party code), altering the dependency direction or shared architecture, or changing/removing parameter IDs.
- **Rules → scripts:** any convention corrected twice becomes a deterministic check in `scripts/facts.sh` or a test, not more prose.
- **Context engineering:** read outlines and line ranges narrowly (progressive disclosure), pull live facts from `scripts/facts.sh` or MCP instead of dumping whole files, and summarize/prune state between major phases.
- **Bounded retries:** cap autonomous fix and CI retry loops at **2 rounds** before escalating to the user.
- **Separate write from review:** run an independent owner `check diff` (plus `scripts/facts.sh repo`) before commit or PR; never treat the writer's own summary as verification.

## Layout and dependency direction

```
shared/ui/       the hardware-style interface kit (JUCE GUI only, header-only), target `pantheon_ui`
shared/dsp/      DSP that more than one plugin uses (header-only, namespace `pdsp`), target `pantheon_dsp`
plugins/<name>/  one self-contained plugin each: its own CMakeLists.txt, Source/ (Themis: core/ and plugin/), Tests/ (Themis: tests/), README, CLAUDE.md
apps/<name>/     one self-contained standalone application each (no plugin formats of its own): the same files as a plugin; today Orpheus, the pitch editor, and Olympus, the studio (a DAW)
.github/         CI for the whole repository (workflows run per plugin with `working-directory`)
```

- Dependencies point one way: `plugins/*` and `apps/*` → `shared/*`, never the reverse, and never from one plugin or app to another. If two of them need the same code, it moves to `shared/` first and both use it from there.
- `shared/` knows nothing about any plugin (no plugin types, parameters, verdicts, words, or GUI in `shared/dsp`). What a plugin adds on top (its name, number formats, verdict or mode colours) lives in that plugin; Themis' is `plugin/Source/ThemisUi.h`.
- **An app may host plugins, at run time only.** Olympus hosts any VST3 (and any Audio Unit on macOS) its scan finds, loads them at run time and links none of their code, so the compile-time rule above stands (no CMake dependency on a plugin). Third-party plugins are scanned at run time: the user decided this. `suiteNames()` (in `apps/olympus/Source/Catalog.h`, the suite's product names) still exists and a test still compares it with the plugins' product names, so a new plugin must be added there; the "suite only" setting narrows the scan to them. See [apps/olympus/README.md](apps/olympus/README.md#controls--capabilities) (`### Controls & capabilities`).
- There is no root CMake project: each plugin or app builds from its own folder, pulls `shared/` in by relative path, and fetches its own JUCE at the one version in [cmake/Juce.cmake](cmake/Juce.cmake).
- The 11-stage mastering chain order lives in [README.md](README.md#theme).

## Building and checking: use scripts/build.sh

[scripts/build.sh](scripts/build.sh) is the one way to configure, build and check a plugin or app (`scripts/build.sh hestia`, `scripts/build.sh aegis ui snap`, `scripts/build.sh orpheus app`); its header says what it takes. Use it instead of typing `cmake` by hand: it builds every target asked for in one `cmake --build` on all cores, configures only when the build folder has no `CMakeCache.txt`, and uses Ninja and ccache when installed (each target compiles its own copy of JUCE, so ccache is the biggest saving; `brew install ninja ccache`). If the script's behaviour changes, update its header, not a copy here.

- **After changing anything in `shared/`**, run `scripts/build.sh` for every consumer (for `shared/ui`, build every consumer and regenerate/inspect screenshots where not byte-identical; for `shared/dsp`, run the consumer tests and checks listed in [shared/dsp/CLAUDE.md](shared/dsp/CLAUDE.md)).
- **Installing on build (`*_INSTALL_AFTER_BUILD` / `COPY_PLUGIN_AFTER_BUILD`):** A build folder made by `scripts/build.sh` does not install into `~/Library/Audio/Plug-Ins`, except:
  - Themis on macOS (`THEMIS_INSTALL_AFTER_BUILD` defaults to `ON` there and the script does not change it; other `*_INSTALL_AFTER_BUILD` options stay `OFF`).
  - Any build folder previously configured with `*_INSTALL_AFTER_BUILD=ON` (check `grep INSTALL_AFTER_BUILD build/CMakeCache.txt` before building a `vst3` or `au` target).
  - Harmonia and Hephaestus, which set `COPY_PLUGIN_AFTER_BUILD TRUE` unconditionally (see [docs/STATUS.md](docs/STATUS.md)).

## Module conventions & defaults

Shared defaults across all 14 plugins and 2 apps (module `CLAUDE.md` files only document what is specific to that module):

- **Build & verify defaults:** `scripts/build.sh <name>` is the standard entry point (`check` = `*Tests` + `*UiCheck`; `snap` = `*Snapshot`); `*Tests`, `*UiCheck`, and `*Snapshot` are `EXCLUDE_FROM_ALL`; manual CMake commands and the macOS CLT `SDKROOT` note live in [README.md](README.md#build--develop) and each module's `README.md` (`## Build & develop`), not in `CLAUDE.md`. Definition of done: DSP change → `*Tests` passes and README numbers match; UI/parameter change → `*UiCheck` passes and `docs/screenshot*.png` is regenerated and inspected.
- **Standalone DSP tests:** Modules with JUCE-free `Source/DSP` compile `Tests/Tests.cpp` directly with `g++ -std=c++20 -O2 -I../../shared/dsp/include -ISource -ITests Tests/Tests.cpp` (also test with `-O3 -march=native` and `-O3 -ffast-math` separately).
- **Real-time & NaN/Inf:** `Engine::process` allocates and locks nothing and replaces non-finite (`NaN`/`Inf`) samples with `0` on input; latency changes are reported on the message thread via `handleAsyncUpdate`.
- **UI test gotchas:** `JUCE_MODAL_LOOPS_PERMITTED=1` is required for `runDispatchLoopUntil`; `Button::triggerClick()` is asynchronous (dispatch the message loop or use `press()`).
- **UI & wiring defaults:** Editors use `shared/ui` (`ui::ScaledEditor<...>` / `ui::innerOf<...>`, `ui::Choice` & `ui::Toggle` bound to one parameter for good, `setSize()` called **last** in constructor). `Source/Presets.h` uses `shared/ui/Presets.h` (`ui::Preset`, `ui::Programs`, `ui::PresetBox`; `Undo` before `apvts`, `AbCompare` after `apvts`, active `abSlot` saved, slots unsaved). `Source/Advice.h` owns `adviceFor()` & `guideText()` (`ui::kMaxNoteChars`), restating README `### Limits`. `<NAME>_PLUGIN_NAME` in `CMakeLists.txt` matches `UI/<Name>Ui.h` (`UiCheck` pins it).
- **Parameters & bypass:** Parameter IDs (`<name>::id`) are permanent (never rename or remove; bump `ParameterID` version for additions). Latency-reporting plugins use `pdsp::BypassDelay` in `processBlockBypassed` (except Harmonia).
- **Code & commit conventions:** Allman braces, space before call parentheses, `juce::` qualified in headers; comments explain *why*; README claims backed by a test; commit by topic and end commit messages with `Co-Authored-By`.

## Skills

Long, rarely needed procedures live in [.claude/skills/](.claude/skills) (`.agents/skills.json` points other tools at them). **Invoke a matching skill with the Skill tool before you start, unprompted, and follow its steps**; each skill's `description` says when. Names: `new-plugin`, `plugin-parameter-change` (any `Parameters.h` edit, new control or setting), `shared-change` (any edit under `shared/`), `install-and-validate` (replaces plugins in `~/Library/Audio/Plug-Ins`; allowed when a task asks to build and install, name what is replaced first; never changes `*_INSTALL_AFTER_BUILD`), `agent-routing`, `olympus-mix-master`, `audio-qa`. A new skill is listed here and its `description` starts with the request it answers. Do not copy a skill's steps into this file.

## Sub-agents: the main session is the orchestrator

Full roster, standing rule, chains and briefs: [docs/agents.md](docs/agents.md); procedure: skill `agent-routing` (**invoke it before spawning any agent**). Agents live in [.claude/agents/](.claude/agents), mirrored in `.agents/plugins/pantheon/agents/`; `scripts/agents.sh gen` writes them, so edit `scripts/agents/`, not the generated files.

Rules that always hold:
- The main session plans, routes (`scripts/facts.sh route`), briefs, decides, re-runs the checks itself and is the only one that talks to the user. Agents never call each other. Each agent runs on the model that fits its task, Opus included ([docs/agents.md](docs/agents.md#models)).
- Counts, names and lists come from `scripts/facts.sh`, never memory; a finding carries `path:line` plus proof, opened by the orchestrator before it changes code.
- Chains: fix = owner finds → `fixer` → owner `check diff` (max 2 rounds); feature = design → `builder` → owners in parallel → `fixer`; ship (only when asked) = checks → `commit-writer` → `pr-writer open`.
- **Branches:** every change gets its own branch (plain `git switch -c`, never a worktree) from an up-to-date `main`, created before the first edit; never edit, commit or push on `main`. Commit and push only when asked. Never claim "done" on an agent's word or an unrun or background build.

## shared/ui and shared/dsp

- The interface kit and the shared DSP each own their rules in their own folder, read when you work there: [shared/ui/CLAUDE.md](shared/ui/CLAUDE.md) (every pixel, the controls, presets, undo, A/B, window shape, the plugins that use it) and [shared/dsp/CLAUDE.md](shared/dsp/CLAUDE.md) (what is shared, which tests pin each file, `pdsp::link`).
- What both folders keep in common stays here: the dependency direction (`## Layout and dependency direction`) and the check after any change (`## Building and checking`).

## Documentation shows the plugin

- **Every plugin's and app's README embeds its visuals**, with `docs/showcase.gif` at the top and `docs/screenshot*.png` under `## See it`, each followed by an italic caption that says what the picture is (a headless render of the
  editor), which settings and programme it shows, and what to look at in it. A `docs/` image that no README shows does not count: the README is where it is read. Atlas, Iris, Themis and Apollo have several
  (a mode, a feature, a state): each is embedded with its own caption and the command that made it is in `## Build & develop` of the module's `README.md`.
- The images are the output of the plugin's `Snapshot` target (arguments in the file's header), never edited by hand, and a caption states only what the picture shows. **A change to the interface, a parameter or a feature that
  appears in a picture is not done until the pictures are regenerated, looked at, and the caption still says what they show** (`## Build & develop` in the module's `README.md` has the command). A new feature gets a picture of its own when one
  screenshot cannot show it.
- A new plugin or app starts with its screenshot in the README (the `new-plugin` skill's step 6).

## Licence and CI

- AGPL-3.0-or-later throughout, source only, no binaries or releases of compiled plugins. [LICENSE](LICENSE), [NOTICE.md](NOTICE.md)
  (third-party software, trademarks, the source-only policy), [CONTRIBUTING.md](CONTRIBUTING.md) and [SECURITY.md](SECURITY.md) live
  once, at the root, for every plugin; a plugin's README links to them and does not restate them.
- Every source file starts with `SPDX-License-Identifier: AGPL-3.0-or-later` and `Copyright (C) 2026 The Pantheon authors`
  (the same name everywhere; a new file copies the two lines).
- JUCE: one version for the repository, set in [cmake/Juce.cmake](cmake/Juce.cmake) (with the offline `third_party/JUCE`
  override). Docs say "see cmake/Juce.cmake" and never name the version, not even the major one. The JUCE compile switches
  every target sets are `PANTHEON_JUCE_DEFINITIONS` in the same file; a CMakeLists adds them, it does not retype them.
- Third-party code needs a compatible licence and an entry in [NOTICE.md](NOTICE.md). Do not name other companies' products in
  a UI or in source comments; a README may mention one where it is factual and neutral, and NOTICE.md carries the trademark note.
- CI runs per plugin; workflows are SHA-pinned with read-only tokens. Do not add a release or artifact upload.
- **A workflow never filters by `paths:` on its `on:` triggers.** A workflow skipped that way reports no checks at all, so a required check (the per-plugin jobs are named `linux`) waits for ever on a pull request that touches none of its paths. The
  per-plugin workflows start with a `changes` job that diffs against the base commit and passes `relevant` to the real job (`needs: changes`, `if:`): a job skipped by `if:` reports success. A new plugin's workflow copies that job, with its own paths.
