---
name: new-plugin
description: Add a new plugin to this repository, start to finish (CMake, parameters, engine, editor, advice, tests, README, CLAUDE.md, workflow, root lists). Use when asked to create, add or scaffold a plugin.
argument-hint: "[name] [what it does in one line]"
allowed-tools: Bash(scripts/build.sh *)
---

Make plugin `$ARGUMENTS`. The seven newest plugins were all made this way; the rules are in the root CLAUDE.md, the steps are here.

1. **Name and codes.** A Greek name for the plugin and one word for what it is (Hera Bond, Nemesis Hush). The plugin code and the manufacturer code are four letters and must not repeat one
   already used: `grep -hE "PLUGIN_CODE|PLUGIN_MANUFACTURER_CODE|BUNDLE_ID" plugins/*/CMakeLists.txt`.
2. **Start from a copy, not from memory.** Copy `plugins/nemesis` (small: one detector, one gain) or `plugins/hera` (a sidechain, presets, a latency) to `plugins/<name>` without `build/`, then rename the
   namespace, the targets (`<Name>`, `<Name>Tests`, `<Name>UiCheck`, `<Name>Snapshot`), the parameter ids and the words. Read the copied plugin's CLAUDE.md first: it says why each piece is there.
3. **What the plugin has** (each one a file or a section of the base plugin): `Source/DSP/Engine.h` with no JUCE in it; `Parameters.h` (the single source of truth, every `ParameterID` version 1);
   `Presets.h` using `shared/ui/.../Presets.h`; `Advice.h` (notes under the controls and a GUIDE that says what it is for and what it is not for); `PluginProcessor.*`; `PluginEditor.*` and `UI/<Name>Ui.h`
   (only its words and colours: every pixel is `shared/ui`); `createEditor()` returns a `ui::ScaledEditor<Editor>`; `Tests/Tests.cpp` (DSP), `UiCheck.cpp`, `Snapshot.cpp`, `Check.h`; `pantheon_add_host_check` in `CMakeLists.txt` (`scripts/build.sh <name> vst3 host`); `Source/McpMain.cpp` and `pantheon_add_plugin_mcp` in `CMakeLists.txt` (the MCP server, `scripts/build.sh <name> mcp`).
4. **Rules that are easy to forget.** Every source file starts with the two SPDX lines (copy them). The JUCE switches come from `PANTHEON_JUCE_DEFINITIONS`, not retyped, and docs never name the JUCE
   version. `<NAME>_INSTALL_AFTER_BUILD` is an option that defaults to OFF. No other company's product is named in the UI or in source comments. The engine allocates nothing in `process()`, replaces NaN and
   infinity by 0, and is bit-exact when it does nothing. Every number in the README is measured by a test.
5. **Outside the folder.** Copy `.github/workflows/nemesis.yml` to `<name>.yml` and rename every `nemesis` in it (the steps are in `.github/actions/`); its job is named `linux (<name>)`, and the owner adds that check to the ones GitHub requires on `main` (`scripts/facts.sh checks` lists them; `scripts/merge.sh` refuses to merge until it is there). Add the plugin to the lists it belongs in: the root
   `README.md`, `NOTICE.md` where it lists plugins, `suiteNames()` in `apps/olympus/Source/Catalog.h` (Olympus' "suite only" scan setting narrows to the names there; its test fails until you add the product name), and `docs/MODULES.md`. `grep -rIl Nemesis --exclude-dir=build --exclude-dir=third_party .`
   shows every place a plugin is named.
6. **Check.** `scripts/build.sh <name> check snap`, then look at `docs/screenshot.png` (the plugin's CLAUDE.md says a UI change is not done until you have) and embed it in the README after "Name origin" with a caption that says what it shows (the root CLAUDE.md's "Documentation shows the plugin"). For the AU, VST3 and `auval`, use the
   `install-and-validate` skill.
7. Do not commit unless asked. When you do: by topic, with the Co-Authored-By trailer.
