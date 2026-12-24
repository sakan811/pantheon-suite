# CLAUDE.md

Echo Repeat: a JUCE stereo delay (VST3 / AU / Standalone): tempo sync, ping-pong, filters and drive in the loop, modulation, ducking. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Engine.h  no GUI, no JUCE: repeatMs() / rightMs() / repeatAt() / tailSeconds() (when an echo comes and how loud), Engine (two tapes, the loop, duck, width, mix); covered by Tests/Tests.cpp
```

The tape, the ducker, the mix law and the width are [TimeEffects.h](../../shared/dsp/include/pantheon/dsp/TimeEffects.h), shared with Aether.

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Nothing in the loop may gain
- What is heard is what goes back
- A new time is a crossfade, never a glide
- The display draws what the engine plays
- Dry is whole up to MIX 50 %
- No latency
- Parameters

## DRY: where each thing lives

- the time of an echo -> `repeatMs()` and `rightMs()` in `Engine.h` (the engine, the display, the advice, the tail, the tests); the notes' lengths -> `kDivisionBeats`, named in the same order by `divisionNames`

## Gotchas already paid for

- The tape is read before the sample is written, so a time of `t` samples reads at `t - 1`.
- The text round trip of the `UiCheck` skips discrete parameters: a switch has no text of its own.
