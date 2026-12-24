# CLAUDE.md

Harmonia Pitch: a JUCE pitch corrector for one solo vocal (VST3 / AU / Standalone): YIN detection, a corrector that decides the target note and smooths toward it, PSOLA re-synthesis that keeps the formants, key and scale
(or custom notes), key detection and Auto key. See `README.md` for what it does and what has been verified; this file is what you need to change it safely. It was imported as it was, so it differs from the newer plugins
in places that are listed below as such: do not "fix" them in passing.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- Harmonia has its own scripts (`scripts/build_tests.sh` for the JUCE-free offline DSP tools `dsp_test`, `tune_wav`, `pitch_track`, `stress_corrector` in `build-tools/`, and `scripts/build.sh` which builds, installs unconditionally via `COPY_PLUGIN_AFTER_BUILD TRUE` — see [docs/STATUS.md](../../docs/STATUS.md) — and ad-hoc signs); `scripts/build.sh` at the repo root also works on an existing build folder.
- `HarmoniaDevTool` runs headless checks (`selftest`, `snapshot docs/screenshot.png`, `process`). There is no CI workflow and no `UiCheck`; `dsp_test` (sections 1 to 9) and `HarmoniaDevTool selftest` are run by hand.

## Layout

```
Source/dsp/AutoTuneEngine.h   the engine: detect -> decide + smooth -> PSOLA; EngineParams, VoiceRange, HopInfo history for the display, key learning; fixed look-ahead
Source/dsp/PitchDetector.h    YIN on a low-passed copy of the voice, searched at about 24 kHz and refined at the full rate
Source/dsp/PitchCorrector.h   the target note, Speed / Strength / Natural / Note Hold (and its opt-in LEAP HOLD), in cents from C zero; called once per analysis hop
Source/dsp/KeyTracker.h       Auto key: a pitch-class histogram that forgets in seconds of singing, matched to major and minor profiles
Source/dsp/Scales.h           note masks (12 bits, bit 0 = C), the scale table, key names
Source/dsp/Kernels.h, Rings.h SIMD-friendly sums (kLanes independent partial sums), the mirror ring buffer
Source/Presets.h              the parameter ids (`ids::`), the factory preset and what every preset keeps
Source/PluginProcessor.*      parameters, host glue, the key-learn handshake with the editor
Source/ui/                    `PitchGraph` and `NoteKeyboard` are the plugin's own (on `ui::hw` glass)
Tests/                        `dsp_test`, `tune_wav`, `pitch_track`, `stress_corrector`, `DevTool` (selftest, snapshot, process a WAV), `TestSignals.h` (synthetic voice), `WavIO.h`
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- The engine has no JUCE in it
- The latency is fixed and reported
- One analysis hop is `fs / 250` samples (at least 32), 4 ms
- The output depends on the input only
- An inf or a NaN in the input is silence
- Formants stay because the grains are re-spaced, not resampled
- The note mask is the single truth for "which notes"
- Undo and A/B
- Presets leave the song alone
- Key detection is a handshake
- LEAP HOLD is opt-in and Off by default
- Voice range follows the tuning
- Real time
- Parameters

## DRY: where each thing lives

- the file map in [README.md](README.md) (`## Build & develop`): update it when a source file is added, renamed or removed

## Gotchas already paid for

- **Not a `ui::ScaledEditor`.** Harmonia's editor scales itself (`kDesignW` x `kDesignH` drawn in a `content` component and scaled by a transform, from 75% to 200%, 16:10 like every plugin and app, with the kit's four corner handles `ui::ResizeGrips` in `grips`), as `ScaledEditor` does for the other plugins; it is the one the kit's was modelled on. Do not wrap it in `ScaledEditor` and do not change its size without changing `kDesignW`/`kDesignH` and regenerating the screenshot (`kDesignH` is `ui::editorHeightFor (kDesignW)`; the layout is absolute, drawn for 880 px and widened by `kWide`).
- The default `/usr/bin/clang` can link against a broken Command Line Tools SDK: that is why the scripts source `scripts/toolchain.sh` and point everything at Xcode's SDK (`DEVELOPER_DIR`, `SDKROOT`). A plain `cmake` on a fresh folder may need the same.
- The build is a universal binary (arm64 and x86_64, deployment target 11.0) so the plug-in loads whether the host runs natively or under Rosetta.
- `Tests/` has the synthetic voice (`TestSignals.h`): vibrato, drift, formants. A test on a real voice is a listening test; `tune_wav` and `pitch_track` are the tools for it.
