# CLAUDE.md

Aegis Ceiling: a JUCE true-peak look-ahead limiter (VST3 / AU / Standalone). See `README.md` for what it does and what has been measured; this file is
what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP/Engine.h` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Engine.h  no GUI, no JUCE: SlidingMin, Engine (the whole signal path); covered by Tests/Tests.cpp
../../shared/dsp/    TruePeak.h (`pdsp::TruePeakReader`: the 8x, 64-tap reader; shared with Hermes, so run HermesTests too when you change it)
../../shared/dsp/    BandLink.h too: `decodeLimiter` reads what Themis' COPY wrote (PASTE); run Themis' `make test` and `ThemisSmoke` when you change the `limiter` line
Source/Parameters.h  readParams(), pasteLimiter()
Source/TipArea.h     the transparent strips that carry the tooltips of the painted display; a click on one goes to the editor
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- The ceiling is a chain of inequalities; each link is tested
- The reader needs its taps
- Gain smoothing is what keeps the peaks from coming back
- AUTO RELEASE only changes the release step
- OUT PEAK reads the output with its own `TruePeakReader`s
- DELTA and MATCH LEVEL are listening aids after the limiter
- Bypass
- MAX REDUCTION
- PASTE
- Configuration
- Bit exact when idle
- The final clamp
- Presets, Undo and A/B
- Tooltips over the display
- AUTO GAIN only sets GAIN, once
- Parameters

## DRY: where each thing lives

- what A/B keeps -> `keepsParameter` in `Presets.h`
- the look-ahead times -> `kLookaheadMs` in `Engine.h` (the parameter's names, the engine and the editor read it)

## Gotchas already paid for

- A test of the reader's accuracy must use a different interpolator than the reader (test: 8x, 64-point Hann sinc, over the whole signal).
