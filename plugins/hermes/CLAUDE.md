# CLAUDE.md

Hermes Level: a JUCE gain-staging and loudness tool (VST3 / AU / Standalone): trim, polarity, listening checks, BS.1770 / R128 loudness and true-peak meters, a level-matched reference A/B. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Loudness.h  no GUI, no JUCE: LoudnessMeter (momentary, short-term, integrated, range from fixed histograms)
Source/DSP/Engine.h    the trim, the listening modes, the meters, the reference (Reference, the A/B crossfade, the level match); covered by Tests/Tests.cpp
../../shared/dsp/      KWeighting.h (the BS.1770 filter; also Olympus', Themis' and the stem check's), TruePeak.h (`pdsp::TruePeakReader`: the 8x, 64-tap reader; shared with Aegis, so run AegisTests too when you change it)
Source/Plugin*.{h,cpp} decodes the reference file
Tests/UiCheck.cpp      writes WAV files and loads them
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- The meters are the standard's, and a test says so
- Fixed memory
- Meters read the sound after the trim and before what is listened to
- The reference crosses to the audio thread by a pointer
- The match is read at ticks
- A to B is a crossfade
- Idle is the input
- State
- Parameters

## DRY: where each thing lives

- loudness -> `Loudness.h`; the K-weighting and the true peak -> `shared/dsp` KWeighting.h, TruePeak.h

## Gotchas already paid for

- A test helper that takes the signal by value and returns it processed has to have its result used (`auto out = run (...)`): two tests of the reference measured the input and passed for the wrong reason until they were made to fail.
- Loading a reference from a test needs a `juce::AudioFormatManager` with `registerBasicFormats()` (the processor has one); the audio formats module is in the plugin's and the checks' link lines.
