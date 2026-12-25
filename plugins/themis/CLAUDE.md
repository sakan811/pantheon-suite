# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

[README.md](README.md) owns the features, the build and test commands, the limits and the measured numbers; it is not loaded with this file, so open only the section you need (`scripts/facts.sh module themis` prints its outline with line numbers).

## Single sources of truth (read this first)

Every fact lives in exactly one place; everywhere else links to it or is generated from it. Before you write a sentence, number, constant or string, find its owner below. If it is already there, link or call it; if you catch a second copy, delete it and point to the owner.

| Fact | Owner | Everyone else |
|---|---|---|
| What Themis does for a user: features, how to use, build / develop commands, limits, what is verified | [README.md](README.md) | link to the section; never restate |
| Repository rules (`shared/ui`, `shared/dsp`, `scripts/build.sh`, licence, source-only policy) | [../../CLAUDE.md](../../CLAUDE.md) | link; never restate |
| Rules for changing the code, architecture invariants, threading, gotchas | this file | README links here, does not copy |
| A number, limit, threshold, range, choice table or colour | the named constant or table in code (the DRY list under "Core principles" says where) | docs may *quote* it; they never define it |
| The audio, the verdicts and the advice | `core/` (pure functions, tested without a UI) | the plugin layer formats results, it never recomputes them |
| Themis' own words and verdict colours | `plugin/Source/ThemisUi.h` | views call it alongside `shared/ui` |

Rules that keep it that way:

- **A change updates its docs in the same change.** Changing a constant, a limit, a default, a choice table, a UI label or what a check does means changing the README row that quotes it (features table, `### Limits`, `### Measured`, the screenshot caption) in the same commit. After editing a constant, `grep -rn` its value in `README.md` and `docs/`; a stale number in the docs is a second, wrong source.
- **Don't hand-write what a tool can print.** Counts (checks, tests, parameters, curves, bands) go in the docs only when they cannot drift; otherwise say "`make test` prints the count" or point at the table that holds them.
- **Generate derived strings, don't retype them.** A UI string that contains a value (a LUFS target, a frequency, a limit) is built from the constant (`ui::hzText`, `ui::signedDb`, `params::loudnessTargetNames()`), not typed next to it.
- **README = what and how for users; CLAUDE.md = what must stay true for contributors.** If a paragraph is for someone using the plugin, it belongs in the README; if it is a rule or an invariant that a change could break, it belongs here. Two sections that say the same thing, one for each audience, are a bug: keep the fact in one and make the other a link.
- **Links must resolve.** When you rename or move a README heading, file or symbol, `grep -rn` for the old name in `*.md` and the code comments (CONTRIBUTING.md and NOTICE.md link to README headings).

## What this is

**Themis Verdict**: a mastering check suite in one plugin (VST3 + AU, Standalone) built on JUCE, targeting macOS plugin hosts (universal arm64 + x86_64, macOS 11+). CMake targets, namespaces and plugin codes use the short name "Themis". The feature list, name origin and the "measured / limits" sections are in [README.md](README.md).

## Core principles (apply to every change)

The README's "Core philosophy" says these to the user; this section is what they mean for a change to the code.

- **Clean and transparent: monitoring and decisions only.** Themis never processes the audio: no EQ, dynamics, limiter, gain or dither, bit-exact pass-through, zero latency.
  - A feature belongs here if it helps the user *judge* a master (a measurement, a verdict, a graph, advice); it does not belong if it *processes* the signal.
  - The only output-altering exceptions are `Audition` ([Audition.h](core/include/themis/Audition.h)) and `ListenStage` ([Listen.h](core/include/themis/Listen.h)) — see `## Architecture` below; don't add other output-altering features, and keep the unused mastering chain left in `core/` untouched.
- **The plugin tells the user what to do, from measurements only.** [MasterAdvisor.h](core/include/themis/MasterAdvisor.h) is the one place that turns measurements into advice (`advise()`, a pure function on `MasterInputs`, tested without a UI).
  - A new check adds its own item there, with the amount and place computed from a measurement, a tooltip-length *why*, a `hear` audition hint where there is something to listen to, and a test; it reuses the verdict functions that already own the limits (`translation::`, `history::`, `lowcrest::`) instead of redefining thresholds.
  - Never invent a number: if a recommended amount is not derived from a measurement, leave it out of the text.
- **Two kinds of advice, kept apart.** `MasterAdvisor.h` advises on the *audio* (the master plan).
  - How the plugin is *used* (audition or COMPARE left on, no signal, PRESS RESET TO START, a Custom target without a curve, too little audio measured, the first-run checklist and its Next line) and what the GUIDE says (with its glossary) are [UsageNotes.h](plugin/Source/UsageNotes.h): plain C++ on `usage::Input`, produced by the processor (`ThemisProcessor::usageState()`), drawn in the status window between messages (`showIdleStatus()`), tested in [tests/cases/usage_notes.cpp](tests/cases/usage_notes.cpp) and pinned by [tests/smoke/editor.cpp](tests/smoke/editor.cpp).
  - The notes are `ui::Note` from [Note.h](../../shared/ui/include/pantheon/ui/Note.h); keep them to `usage::kMaxChars`, and never put a measurement-based verdict in them.
- **Everything a mastering check needs, in one place.** New checks should read from the shared analysis (one FFT, one grid) and surface as a readout, a graph or an overlay in the existing editor, with a tooltip explaining the numbers. Say plainly in the UI/README when a limit is a rule of thumb rather than measured data.
- **Screenshots (`ThemisSmoke`).** Regenerate [docs/screenshot.png](docs/screenshot.png), [docs/graphs.png](docs/graphs.png), and [docs/hold.png](docs/hold.png) with `ThemisSmoke` (all three paths; see [README.md](README.md) `## Build & develop`); if a feature has no visible trace in `runDemoProgramme` ([tests/smoke/support.h](tests/smoke/support.h)), extend the demo programme so it does.
- **Colour-blindness rule.** A level is never shown by colour alone: every lamp, bar or readout that shows one also carries its word (`themis::plan::levelWord`, drawn through `gui::levelMark`), because about 8 % of men cannot tell red from green.
- **DRY, in code.** Look for the existing helper before writing logic: [Common.h](core/include/themis/Common.h), `translation::classify`, `kEnergyRanges`, `FrameStats::forEachField`, the `history::` verdicts ([HistoryChecks.h](core/include/themis/HistoryChecks.h), the one place that decides what a graph's verdict line says), `gui::signedDb`/`gui::hzText`, `ui::MeterCell`, `gui::HistoryPanel`, `colours::forLevel`, the test helpers (`analyseWhole`, `runBlocks`).
  - If a second copy of a constant, threshold, formula, label or drawing routine appears, move it to the one place that owns it and use it from both.

## Commands

Build, install, test and screenshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`). Themis-specific options and tools:

- **JUCE-free DSP tests:** `CXX=clang++ make test` (no JUCE or network; compiles with `-Wall -Wextra -Wpedantic -Wconversion`, whereas the plugin target uses JUCE's recommended warning flags and is kept warning-free in Themis' own sources).
- **CMake options:** `THEMIS_INSTALL_AFTER_BUILD` (default `${APPLE}`; pass `-DTHEMIS_INSTALL_AFTER_BUILD=OFF` to avoid touching `~/Library/Audio/Plug-Ins`), `THEMIS_BUILD_PLUGIN`, `THEMIS_BUILD_TESTS` (default `ON`), `THEMIS_BUILD_SMOKE` (`OFF`).
- **Running a single test:** `build/themis_tests <topic or test name>` (a topic is a file of [tests/cases/](tests/cases); `TEST`, `CHECK` and `CHECK_NEAR` are in [tests/support.h](tests/support.h)), and `ThemisSmoke --group <number or name> [images]` for one group of [tests/smoke/](tests/smoke). A name that matches nothing prints the list and exits 2.
- **A new test file:** `TEST_FILE (topic)` at its top, a row in the table of [tests/test_main.cpp](tests/test_main.cpp) (its order is the run order) and a line in [CMakeLists.txt](CMakeLists.txt); a file missing from the table fails `make test`.

## Architecture (index; full text in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): search it for the item before editing the file it names)

Two layers with a hard dependency direction: `plugin/` → `core/`, never the reverse. `core/` (`core/include/themis/`) holds the dependency-free C++17 DSP, analysis, and advice logic (plus an unused mastering chain — Engine, compressor, limiter, and EQ only underneath EqFit's Copy EQ — kept with its tests), while `plugin/` (`plugin/Source/`) is the JUCE wrapper, APVTS parameters, editor, and views.


`core/include/themis/` — header-only, dependency-free C++17 DSP:
- One place for shared logic (keep it DRY)
- Master plan ([MasterAdvisor.h](core/include/themis/MasterAdvisor.h))
- Loudness ([LoudnessMonitor.h](core/include/themis/LoudnessMonitor.h))
- Audition ([Audition.h](core/include/themis/Audition.h))
- Listening aids ([Listen.h](core/include/themis/Listen.h))
- Band hand-off ([EqMove.h](core/include/themis/EqMove.h))
- Phase, energy and fundamental (all fed by the same analyser frames, no extra FFT)
- Spectrogram ([Spectrogram.h](core/include/themis/Spectrogram.h))
- Clipping ([ClipMeter.h](core/include/themis/ClipMeter.h))
- Sound edges ([FrameHistory.h](core/include/themis/FrameHistory.h), `SoundEdges`)
- Rings and harshness ([Resonance.h](core/include/themis/Resonance.h), [Harshness.h](core/include/themis/Harshness.h))
- Spectral tilt ([BandGrid.h](core/include/themis/BandGrid.h), `tilt::`)
- History verdicts ([HistoryChecks.h](core/include/themis/HistoryChecks.h))
- Level independence (TonalAnalyzer)
- Mono fold (TonalAnalyzer)
- Stereo scope ([StereoScope.h](core/include/themis/StereoScope.h))
- Per-band crest ([BandCrestMeter.h](core/include/themis/BandCrestMeter.h))
- Shared analysis grid
- Cross-thread: audio thread only pushes into a lock-free ring

`plugin/Source/` — JUCE layer:
- Parameters.cpp/.h (the APVTS parameters)
- PluginProcessor.cpp (`processBlock` reads the buffer into the analyser)
- Editor (PluginEditor and its panels)
- Held curve and auto reset (processor, not saved)
- Undo and A/B (processor)
- Presets (processor)
- Built-in target names and the `target` choice (Custom last)

Tests:
- tests/test_main.cpp (no JUCE; the core library): the table of topics, one file each in tests/cases/, helpers in tests/support.h
- tests/plugin_smoke.cpp (the plugin through `processBlock`): the table of groups, in tests/smoke/, helpers in tests/smoke/support.h

## Gotchas

- The README `### Limits` (and `### Measured` on Nyquist white noise) document the limiter's behaviour near Nyquist (the reader under-reads there, and the figures are only good to ~0.1 dB); don't "fix" core tests by loosening ceilings without checking that note.
- Stereo in/stereo out only; `isBusesLayoutSupported` rejects everything else (no test calls it yet).
- The README `### Limits` were probed against the code on 2026-10-29 and hold. The probes are not in the repo (scratch programs that included the tests with `main` renamed), so add a `TEST` before relying on their numbers. One probe found a bug (a mix of sources with different offsets was named as one `delay`), fixed by `phasecheck::kMinRunCoherence` and guarded by `phase_check_does_not_name_one_delay_for_sources_with_different_offsets`; the README states the resulting limit.
