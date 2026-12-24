# CLAUDE.md

Aether Hall: a JUCE algorithmic reverb (VST3 / AU / Standalone): four types, a calibrated decay per band, early reflections, pre-delay, ducking. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Engine.h  no GUI, no JUCE: kTypes, decayTimes() / lineMs() / tailSeconds() (what the settings ask for), Engine (early reflections, 16 lines and their matrix, duck, width, mix); covered by Tests/Tests.cpp
```

The tape, the ducker, the mix law and the width are [TimeEffects.h](../../shared/dsp/include/pantheon/dsp/TimeEffects.h), shared with Echo.

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- The matrix neither adds nor takes energy
- Each line loses what its length asks for
- The tail's level is divided by what the loop builds up
- Even lines are left, odd lines are right
- Lengths glide, everything else is smoothed
- Dry is whole up to MIX 50 %
- Parameters

## DRY: where each thing lives

- the decay times -> `decayTimes()` in `Engine.h` (the engine, the display, the tail, the tests); what makes a type -> `kTypes`

## Gotchas already paid for

- Level tests use noise with equal power per octave: a modulated line loses treble in its interpolation, so white noise reads too low.
- A band-pass on the test signal leaks other bands into a decay measurement; the tests use tones, with MOD at 0.
