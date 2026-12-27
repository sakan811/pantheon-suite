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
- **UI & wiring defaults:** Editors use `shared/ui` (`ui::ScaledEditor<...>` / `ui::innerOf<...>`, `ui::Choice` & `ui::Toggle` bound to one parameter for good, `setSize()` called **last** in constructor). `Source/Presets.h` uses `shared/ui/Presets.h` (`ui::Preset`, `ui::Programs`, `ui::PresetBox`; `Undo` before `apvts`, `AbCompare` after `apvts`, active `abSlot` saved, slots unsaved). `Source/Advice.h` owns `adviceFor()` & `guideText()` (`ui::kMaxNoteChars`), restating README `### Limits`. `<NAME>_PLUGIN_NAME` in `CMakeLists.txt` matches `UI/<Name>Ui.h` (`UiCheck` pins it).
- **Parameters & bypass:** Parameter IDs (`<name>::id`) are permanent (never rename or remove; bump `ParameterID` version for additions). Latency-reporting plugins use `pdsp::BypassDelay` in `processBlockBypassed` (except Harmonia).
- **Code & commit conventions:** Allman braces, space before call parentheses, `juce::` qualified in headers; comments explain *why*; README claims backed by a test; commit by topic and end commit messages with `Co-Authored-By`.

## Licence and CI in detail

- [LICENSE](../LICENSE), [NOTICE.md](../NOTICE.md) (third-party software, trademarks, the source-only policy), [CONTRIBUTING.md](../CONTRIBUTING.md) and [SECURITY.md](../SECURITY.md) live once, at the root, for every plugin; a plugin's README links to them and does not restate them.
- JUCE: one version for the repository, set in [cmake/Juce.cmake](../cmake/Juce.cmake) (with the offline `third_party/JUCE` override). Docs say "see cmake/Juce.cmake" and never name the version, not even the major one. The compile switches every target sets are `PANTHEON_JUCE_DEFINITIONS` in the same file; a CMakeLists adds them, it does not retype them.
- Third-party code needs a compatible licence and an entry in NOTICE.md. A README may mention another company's product where it is factual and neutral; NOTICE.md carries the trademark note.
- Each module has one short workflow; its steps are shared in [.github/actions](../.github/actions) (`checks` builds and runs with `scripts/build.sh`, `relevant` is the path filter). Actions are SHA-pinned, tokens read-only, and nothing is uploaded or released.
- A workflow never filters by `paths:` on its `on:` triggers: a required check would then wait for ever. It starts with a `changes` job instead.
