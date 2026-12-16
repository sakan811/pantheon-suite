# CLAUDE.md

Nemesis Hush: a JUCE de-esser (VST3 / AU / Standalone): a band detector, split-band or wideband, absolute or relative detection, listen. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Engine.h  no GUI, no JUCE: reductionDb() (the law), Engine (the band, the envelope, the follower, split-band / wideband / listen); covered by Tests/Tests.cpp
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Split-band is a subtraction, not a filter in the signal path
- Look-ahead delays the sound and its band, not the detector
- DELTA is the third output branch
- Bypass
- One gain for both channels
- The envelope has a 2 ms fall
- The ratio scales the law, it does not replace it
- At rest the gain is exactly 1
- RELATIVE
- The coefficients move, the states stay
- Parameters

## DRY: where each thing lives

- the law -> `reductionDb()` in `Engine.h` (the engine, the tests); the fixed times -> the constants at the top of `Engine.h`

## Gotchas already paid for

- A test of the absolute threshold needs a level well under it (-12 dB), not one just under: the 6 dB knee already takes 0.1 dB off at 2 dB under.
