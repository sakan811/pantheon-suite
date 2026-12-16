# CLAUDE.md

Hera Bond: a JUCE compressor (VST3 / AU / Standalone): peak or RMS detector, soft knee, auto release and makeup, parallel mix, stereo link, sidechain with a detector high-pass. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Engine.h  no GUI, no JUCE: reductionDb() (the gain computer), autoMakeupDb(), Engine (the detector, the followers, makeup, mix); covered by Tests/Tests.cpp
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- The gain follows the reduction in dB
- At rest the gain is exactly 1
- AUTO release
- HOLD
- LINK
- The sidechain
- Look-ahead delays the sound, not the detector
- TOPOLOGY
- LEVEL MATCH, DELTA and SC LISTEN
- Bypass
- Presets & Undo
- AUTO SETUP
- Smoothing
- Parameters

## DRY: where each thing lives

- the law -> `reductionDb()` in `Engine.h` (the engine, the editor's transfer curve, the tests); feedback's steady state -> `steadyFeedbackReductionDb()`, and the choice between them -> `topologyReductionDb()`; what AUTO makeup adds -> `autoMakeupDb()`; what AUTO THRESH answers -> `autoThresholdFor()` and `reductionAverageDb()` in `Engine.h`; the crest factor -> `crestFactorDb()`; what AUTO SETUP sets -> `autoSetupFor()` (all in `Engine.h`)

## Gotchas already paid for

- Measuring a reduction on a tone: read the peak over a whole period (1 ms for 1 kHz), not one sample; and measure the release on a quiet tone that follows (under the threshold), because the output of silence says nothing about the gain.
