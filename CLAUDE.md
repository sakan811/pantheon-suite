# CLAUDE.md

Rules for the repository as a whole. Each plugin has its own CLAUDE.md in `plugins/<name>/`, and each app in `apps/<name>/` (Claude Code reads it when you
work in that folder); it owns that plugin's architecture, commands and invariants. This file owns only what crosses plugins.
The same rule as in the plugins applies here: every fact lives in one place, the others link to it.

## Start here (the map, top-down)

Read in this order and stop when you have what the task needs; each level owns only its own facts and links up, never copies.

1. **This file**: rules that cross modules (below). The product list, the 11-stage chain and the build commands are in [README.md](README.md); it is the one index of the plugins and apps, so this file does not repeat it.
2. **The suite's shared code**, read when the task touches it: [shared/ui/CLAUDE.md](shared/ui/CLAUDE.md) (interface kit), [shared/dsp/CLAUDE.md](shared/dsp/CLAUDE.md) (shared DSP). Build tooling: [scripts/build.sh](scripts/build.sh), [cmake/Juce.cmake](cmake/Juce.cmake). CI: [.github/](.github).
3. **One plugin or app**: `plugins/<name>/CLAUDE.md` or `apps/<name>/CLAUDE.md` (layout, invariants, where each fact lives), then its `README.md` (what it does, what was measured, `## Build & develop`). Every one of them has `Source/`, `Tests/`, `docs/` and `CMakeLists.txt`; Themis alone splits `core/` + `plugin/` and `tests/`.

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

Where the tools look: Claude Code reads `CLAUDE.md` in the folder you work in and its parents; other tools read [AGENTS.md](AGENTS.md), a link to this file. Skills are in [.claude/skills/](.claude/skills) (`.agents/skills.json` points at them; see `## Skills`) and agents in [.claude/agents/](.claude/agents) (mirrored in `.agents/`; see `## Sub-agents`).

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
  - Harmonia and Hephaestus, which set `COPY_PLUGIN_AFTER_BUILD TRUE` unconditionally (see `## Not yet in line`).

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

The procedures that are long and rarely needed live in [.claude/skills/](.claude/skills) (committed alongside [.claude/agents/](.claude/agents); the rest of `.claude/` is ignored, and `.agents/` mirrors them for Antigravity). **Use them without being asked:** when a task matches one, invoke it with the
Skill tool before you start, and follow its steps instead of improvising them. Do not wait for the user to type the name.

- `new-plugin`: a request to create, add or scaffold a plugin.
- `plugin-parameter-change`: any edit to a plugin's `Parameters.h`, or adding a control or a setting (a mode, a look-ahead, a preset-able value).
- `shared-change`: any edit under `shared/`, before the change is called done.
- `install-and-validate`: build, install for a DAW, `auval`. It **replaces the plugins installed in `~/Library/Audio/Plug-Ins`**; the user has allowed Claude to run it itself when a task asks to build and install (the skill says to name what will be replaced before it builds). It
  installs nothing else and never changes the `*_INSTALL_AFTER_BUILD` options.
- `agent-routing`: choose and brief the agents of the hierarchy for a task, and check their answers (use it before spawning any agent).
- `olympus-mix-master`: mix or master stems and tracks using the olympus MCP server and the 11-stage Pantheon mastering chain.
- `audio-qa`: quality-assurance check for mixed or mastered audio files and `.olympus` projects, verifying loudness, headroom, tonal balance, stereo phase, and absence of clipping or over-compression.

This file keeps only the rules; do not copy a skill's steps into it. A new skill is listed here with the request it answers, and its `description` says the same in its first sentence (that is what Claude chooses from).

## Sub-agents: the main session is the orchestrator

The agents in [.claude/agents/](.claude/agents) form a hierarchy by scope (mirrored for Antigravity in `.agents/plugins/pantheon/agents/`); `scripts/agents.sh gen` writes the module, repo and suite agents and the mirror, so edit `scripts/agents/`, not the generated files. The routing procedure, the agent roster and how to check an agent's answer are in the skill `agent-routing`: **invoke it before spawning any agent.**

- **Tier 1, the repository:** `repo-structure`, `repo-ci`, `repo-docs`, `repo-license`, `repo-agents` (read-only).
- **Tier 2, the suite:** `suite-shared` (`shared/ui`, `shared/dsp`, their consumers), `suite-consistency` (the modules against each other), `visual-reviewer`, `usability-reviewer`.
- **Tier 3, one plugin or app each:** `m-<name>` (`m-aegis`, ..., `m-olympus`, `m-orpheus`): `check diff|full`, `hunt <symptom>`, `feature <what>`; read-only, scoped to its folder.
- **Workers:** `builder` and `fixer` edit; `commit-writer` and `pr-writer` write to git and GitHub; `mix-engineer`, `mastering-engineer` change an Olympus session; `audio-qa-checker` reads audio. Each file owns its model, tools and report format.

**Standing rule (every task):** the main session is the **orchestrator**: it plans, routes (`scripts/facts.sh route` says who owns the changed files), writes short briefs (a mode, paths, one question), owns every decision, re-runs the checks itself and is the only one that talks to the user. Agents never call each other and never talk to the user. Work goes through Haiku agents (`model: haiku`; where a named agent is unavailable use a general-purpose agent with `model: haiku`) except the reviewers and engineers whose file sets another model; task size changes how many stages run, never whether the pipeline is used.

- **No invention:** counts, names and lists come from `scripts/facts.sh`, never from memory; a finding carries `path:line` plus the text that proves it, and the orchestrator opens the cited line before acting on a finding that changes code or a number. Mechanical `FAIL` lines from `facts.sh` need no agent.
- **Chains:** fix = owner finds → `fixer` → owner `check diff` (at most 2 rounds); feature = you design → `builder` (one at a time, never two editors on the same files) → owners in parallel → `fixer`; ship (only when the user asks to commit, push or open a PR) = checks pass → `commit-writer` → `pr-writer open` (auto-merge only with the method the user named) → on a red CI `pr-writer status` → fix chain. Fan out only for independent reads.
- **What a brief has** (workers; readers need less): goal and purpose; the files to read first (the module's `CLAUDE.md`); boundaries (what it may not touch, e.g. `shared/`, commits); exact foreground `scripts/build.sh ...` commands with a timeout (no background jobs); definition of done; a test for every defect or feature; concrete numbers; the report format.
- **The orchestrator itself (never delegated alone):** design, `shared/` design and verification, multi-plugin changes, the skills above, regenerating and looking at screenshots, `install-and-validate`. Re-run `scripts/build.sh` yourself, read risky code yourself (audio thread, locks, file and device I/O), scrutinize changed test expectations. Never claim "done" on an agent's word or with a background or unrun build.
- **Branches:** every new change gets its own branch (a plain `git switch -c`, never a git worktree), created before its first edit from an up-to-date `main`; nothing is created, edited, committed or pushed on `main`; it changes only through a merged PR. Commits and pushes happen only when the user asks; `commit-writer` commits by topic, never to `main`, pushes only when told. End a chain with a short report: what was found, what changed (`git diff --stat`), the check that ran and its result, and what is left.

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

## Not yet in line (Hephaestus and Harmonia were imported as they were)

Delete an item here when it is done; this list is the only place that says what is left.

- **Installing on build:** Harmonia and Hephaestus still set `COPY_PLUGIN_AFTER_BUILD TRUE` unconditionally instead of an option like `THEMIS_INSTALL_AFTER_BUILD` (see `## Building and checking`).
- **CI** builds and tests Themis (macOS and Linux), runs Iris' `IrisTests`, `IrisUiCheck` and `IrisHostCheck` on Linux ([iris.yml](.github/workflows/iris.yml)), and the tests, the editor check and the VST3 build on Linux for Atlas ([atlas.yml](.github/workflows/atlas.yml)), Hestia ([hestia.yml](.github/workflows/hestia.yml)), Aegis, Apollo, Hera, Castor, Nemesis, Dionysus, Hermes and Selene ([selene.yml](.github/workflows/selene.yml); one workflow each, named after the plugin), Orpheus ([orpheus.yml](.github/workflows/orpheus.yml)) and Olympus ([olympus.yml](.github/workflows/olympus.yml); tests, window check, the app and the MCP server, no real plugin). Iris, Atlas, Hestia, the seven newest plugins, Selene, Orpheus and Olympus have no macOS job yet (universal binary, AU and `auval` for the plugins); only Iris and Hephaestus have a `HostCheck` (Hephaestus' is in no workflow); Atlas, Hestia and the seven newest were built on macOS by hand on 2026-11-13 (VST3 and AU) and `auval -v` passes for the nine AUs, which no workflow repeats; the workflows of Atlas, Hestia, Orpheus, Olympus and the seven newest have run and passed on main (checked 2026-11-20 with the GitHub run list; the same checks were first run by hand on Linux: tests, editor check, VST3 build and screenshot); and Hephaestus and Harmonia are in no workflow.
- **Presets in Atlas, Hephaestus and Iris are their own code** (a list, `applyPreset`, the program methods and a combo box each, written before `shared/ui/.../Presets.h` existed); the eight plugins that came after use the kit's. Move them onto it when one of the three is next touched.
- **The spectrogram and its finder in Iris and Themis.** `ui::Spectrogram` and `pdsp::IssueFinder` are in `shared/` for all three, but only Atlas uses them. Iris still has its own
  `ResonanceFinder` (the same idea as the finder's peaks, on its own grid) and no spectrogram or JUMPS markers; Themis has its own spectrogram (`core/include/themis/Spectrogram.h`, `plugin/Source/HistoryViews.h`, on its `BandGrid`) with no markers.
- **Shared DSP.** Only what a second plugin actually needed has been extracted (see shared/dsp). Themis' FFT, band grid and target
  curves, and Harmonia's pitch tracking, are used by one plugin each and stay there; so are Orpheus' offline pitch tracker and PSOLA ([apps/orpheus/Source/Dsp](apps/orpheus/Source/Dsp)), which are whole-file and share no code with Harmonia's real-time ones (if a second consumer needs either, extract then); Themis' `TonalAnalyzer` is not the same code as
  the shared spectrum analyser (it differs in precision and JUCE dependence). Extract when a second plugin needs the same code. `pdsp` `Stretch.h` has a radix-2 FFT and a Hann window of its own, and so do Apollo (`Source/DSP/LinearPhase.h`), Hephaestus (`Source/DSP/OctaveGenerator.h`) and Themis (`core/include/themis/FFT.h`): one of them should become the shared one when any is next touched.
