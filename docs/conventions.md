# Conventions in full

What the root [CLAUDE.md](../CLAUDE.md) states in one line, for when a task touches it.

## Documentation shows the plugin

- **Every plugin's and app's README embeds its visuals**, with `docs/showcase.gif` at the top and `docs/screenshot*.png` under `## See it`, each followed by an italic caption that says what the picture is (a headless render of the
  editor), which settings and programme it shows, and what to look at in it. A `docs/` image that no README shows does not count: the README is where it is read. Atlas, Iris, Themis and Apollo have several
  (a mode, a feature, a state): each is embedded with its own caption and the command that made it is in `## Build & develop` of the module's `README.md`.
- The images are the output of the plugin's `Snapshot` target (arguments in the file's header), never edited by hand, and a caption states only what the picture shows. **A change to the interface, a parameter or a feature that
  appears in a picture is not done until the pictures are regenerated, looked at, and the caption still says what they show** (`## Build & develop` in the module's `README.md` has the command). A new feature gets a picture of its own when one
  screenshot cannot show it.
- A new plugin or app starts with its screenshot in the README (the `new-plugin` skill's step 6).

## Facts in prose

The code owns every number and name; a document repeats one only where a script compares it. [scripts/claims.py](../scripts/claims.py) does that from the source in `scripts/facts.sh repo`, and against the running program each time `scripts/build.sh` builds an MCP server.

- **A numeral before tools, presets, parameters, plugins, effects, instruments, apps or modules is the total** and must equal the code's (only the running plugin knows its parameters, so their number stands in the module's own documents alone). A part of them is written as a word ("two presets"). A module's document counts its own; to count another's, link to that module before the number. When the reader does not need the number, leave it out.
- **A name in backticks exists:** a function, a constant, a file (by the path its `#include` uses, `pantheon/dsp/BandLink.h`), a test group, a heading behind a link. Only what looks like code is looked up (`suiteNames`, `load_preset`, `ui::PresetBox`, `presets()`), not a single plain word. Write a name whole: a shortened one (`add/remove_plugin`) is skipped, not checked. Mathematics that reads like a call, such as erf (x), stands without backticks.
- **Every tool of an app's server is named** in its `docs/MCP.md`, or in its README when it has none. A README that names at least half of the factory presets names every one, `Init` and `Default` aside. [MODULES.md](MODULES.md) repeats the root README's role of each module.
- Not checked by it: whether a sentence is true, and measured numbers. A README claim about sound or speed is backed by a test of the module.

## Installing on build

A build folder made by `scripts/build.sh` does not install into `~/Library/Audio/Plug-Ins`, except:

- Themis on macOS (`THEMIS_INSTALL_AFTER_BUILD` defaults to `ON` there and the script does not change it; other `*_INSTALL_AFTER_BUILD` options stay `OFF`).
- Any build folder previously configured with `*_INSTALL_AFTER_BUILD=ON` (check `grep INSTALL_AFTER_BUILD build/CMakeCache.txt` before building a `vst3` or `au` target).

## Module conventions & defaults

The defaults of all the plugins and apps; a module's `CLAUDE.md` says only what differs.

- **Build & verify defaults:** `scripts/build.sh <name>` is the standard entry point (`check` = `*Tests` + `*UiCheck`; `vst3 host` = `*HostCheck`, which loads the built VST3 as a host does; `mcp` = the server and its self-test; `snap` = `*Snapshot`; `tests=<group>` or `ui=<group>` = one group, refused for a program whose `main` reads none); it prints failures, warnings and summaries, and keeps the whole output in `<module>/build/logs/` (`-v` or CI prints it all); `*Tests`, `*UiCheck`, and `*Snapshot` are `EXCLUDE_FROM_ALL`; manual CMake commands and the macOS CLT `SDKROOT` note live in [README.md](../README.md#build--develop) and each module's `README.md` (`## Build & develop`), not in `CLAUDE.md`. Definition of done: DSP change → `*Tests` passes and README numbers match; UI/parameter change → `*UiCheck` passes and `docs/screenshot*.png` is regenerated and inspected.
- **Standalone DSP tests:** Modules with JUCE-free `Source/DSP` compile `Tests/Tests.cpp` directly with `g++ -std=c++20 -O2 -I../../shared/dsp/include -ISource -ITests Tests/Tests.cpp` (also test with `-O3 -march=native` and `-O3 -ffast-math` separately).
- **Real-time & NaN/Inf:** `Engine::process` allocates and locks nothing and replaces non-finite (`NaN`/`Inf`) samples with `0` on input; latency changes are reported on the message thread via `handleAsyncUpdate`.
- **UI test gotchas:** `JUCE_MODAL_LOOPS_PERMITTED=1` is required for `runDispatchLoopUntil`; `Button::triggerClick()` is asynchronous (dispatch the message loop or use `press()`).
- **UI & wiring defaults:** Editors use `shared/ui` (`ui::ScaledEditor<...>` / `ui::innerOf<...>`, `ui::Choice` & `ui::Toggle` bound to one parameter for good, `setSize()` called **last** in constructor). `Source/Presets.h` uses `pantheon/ui/Presets.h` (`ui::Preset`, `ui::Programs`, `ui::PresetBox`; `Undo` before `apvts`, `AbCompare` after `apvts`, active `abSlot` saved, slots unsaved). `Source/Advice.h` owns `adviceFor()` & `guideText()` (`ui::kMaxNoteChars`), restating README `### Limits`. `<NAME>_PLUGIN_NAME` in `CMakeLists.txt` matches `UI/<Name>Ui.h` (`UiCheck` pins it).
- **Parameters & bypass:** Parameter IDs (`<name>::id`) are permanent (never rename or remove; bump `ParameterID` version for additions). Latency-reporting plugins use `pdsp::BypassDelay` in `processBlockBypassed` (except Harmonia).
- **Code & commit conventions:** Allman braces, space before call parentheses, `juce::` qualified in headers; comments explain *why*; README claims backed by a test; commit by topic and end commit messages with `Co-Authored-By`.

## Licence and CI in detail

- [LICENSE](../LICENSE), [NOTICE.md](../NOTICE.md) (third-party software, trademarks, the source-only policy), [CONTRIBUTING.md](../CONTRIBUTING.md) and [SECURITY.md](../SECURITY.md) live once, at the root, for every plugin; a plugin's README links to them and does not restate them.
- JUCE: one version for the repository, set in [cmake/Juce.cmake](../cmake/Juce.cmake) (with the offline `third_party/JUCE` override). Docs say "see cmake/Juce.cmake" and never name the version, not even the major one. The compile switches every target sets are `PANTHEON_JUCE_DEFINITIONS` in the same file; a CMakeLists adds them, it does not retype them.
- Third-party code needs a compatible licence and an entry in NOTICE.md. A README may mention another company's product where it is factual and neutral; NOTICE.md carries the trademark note. A README that names VST writes `VST®` the first time and links `NOTICE.md#trademarks`; the VST Compatible Logo is not used, by decision (`facts.sh repo` checks the first two).
- Each module has one short workflow; its steps are shared in [.github/actions](../.github/actions) (`checks` builds and runs with `scripts/build.sh`, `relevant` is the path filter). Actions are SHA-pinned, tokens read-only, and nothing is uploaded or released.
- **CI is Linux only, by choice.** It runs every module's checks, loads each plugin's VST3 in a host, runs the plugins' MCP servers through their self-test, and builds both apps and their servers ([checks](../.github/actions/checks/action.yml); Themis has [build.yml](../.github/workflows/build.yml)). A fault that only macOS or the AU shows is found by hand: `scripts/build.sh <name> au app`, then `auval`. Last done for Atlas, Hestia, Aegis, Apollo, Hera, Castor, Nemesis, Dionysus and Hermes on 2026-11-13 (`auval -v` passes); what is still to be run is in [TODO.md](TODO.md).
- A workflow never filters by `paths:` on its `on:` triggers: a required check would then wait for ever. It starts with a `changes` job instead.

## Private details

The repository is public, and so is all that is pushed to it. Nothing in it says who works on it or on which machine: no home folder, private address, token, real name or machine name, in a file, a picture, a file's or a branch's name, a commit message, a pull request or a search on the web.

- **Write it so that it fits everyone:** paths from the repository's root or `~`, made-up names and `example.com` in tests and examples, and what a machine needs read from it (`$HOME`, an argument), never written down.
- [scripts/private.py](../scripts/private.py) looks for them. It asks the machine for its own names each time, so no list of them stands in the repository, and prints what it finds masked. `scripts/facts.sh repo` runs it over every file, here and in CI; [scripts/hooks/guard.py](../scripts/hooks/guard.py) runs it over what an agent commits, pushes, sends with `gh`, `curl` or `wget`, searches for on the web or publishes as a page.
- **Once in each clone:** `scripts/private.py install` puts it into git's own `pre-commit`, `commit-msg` and `pre-push`, for people and for tools that do not run the agent hooks. git has no way to do that by itself.
- What is meant to be public is the owner's to say, for their clone alone: `git config --add private.allow "<name or address>"` (your user name, not the path of your home folder). More to look for, such as a client or a street: `git config --add private.word "<words>"`. Both stay in `.git/config`. An agent never adds to either without being told.
- **What it cannot see:** text in the pixels of a picture (look at each one before it is committed), archives, submodules, commands inside a script, and what a program sends by itself. CI knows only the general kinds, not your machine's names, and it runs after the push. What was pushed stays in the history: change a leaked token at once.
