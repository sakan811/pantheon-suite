# CLAUDE.md

Apollo Curve: a JUCE eight-band parametric equaliser (VST3 / AU / Standalone), minimum or linear phase, Stereo / Mid / Side per band, GAIN MATCH, DELTA, and PASTE from Themis. See `README.md` for what it
does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (the FFT is its own) and supports standalone `g++` DSP tests (see Gotchas for `-ffast-math`).

## Layout

```
Source/DSP/Bands.h         BandParams, Section (the filter of a band), isIdentity(), responseDb()  <- the curve the editor draws and the filter the engine runs
Source/DSP/LinearPhase.h   Fft, LinearSizes, Convolver (the kernel from the magnitude, FFT overlap-save, the exact delay for the idle case)
Source/DSP/Engine.h        the signal path, the tick, the smoothing, Mid/Side, the phase mode, latency, GAIN MATCH, DELTA
Source/Parameters.h        bandIds(), defaultBand(), readParams(), pasteBands() (PASTE)
Source/UI/CurveView.h      the display and its nodes
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- A band that does nothing is not run
- The tick
- The coefficients move, the states stay
- Mid and Side add the difference
- Linear phase: sizes in samples, resolution in hertz
- Linear phase runs on mid and side
- The display is the settings, not the engine
- The analyser is the display's, not the engine's
- GAIN MATCH and DELTA compare with the input as the output hears it
- PASTE takes free bands, never bands in use
- LISTEN is `Engine::listen`, an atomic like `delta`
- Bypass
- Linear-phase magnitudes are clamped at 0
- Setup
- Undo
- A / B and presets
- Parameters

## DRY: where each thing lives

- band types, targets, slopes and what a type has (`hasGain`, `hasSlope`) -> `Bands.h`; the names the user reads -> `Parameters.h`
- the response of the EQ -> `responseDb()` in `Bands.h` (the editor's curve, the tests)
- band helpers that change several bands (`clearBands`, `pasteBands`) -> `Parameters.h`; the CLEAR ALL button in `PluginEditor.cpp` only calls `clearBands`; Delete / Backspace is `CurveView::keyPressed` (it switches the selected band off through `setWithGesture`, moves the selection and ends LISTEN itself)

## Gotchas already paid for

- Every strip owns its `ui::Choice` / `ui::Toggle` controls (`ApolloEditor::Strip`); the strip shows the ones its type uses (`showTypes()`).
- Building the test with `-O3 -march=native -ffast-math` *together* breaks the linear-phase comparison (the NaN tests and the FFT's rounding do not survive fast-math); each flag on its own passes. Not a supported build.
