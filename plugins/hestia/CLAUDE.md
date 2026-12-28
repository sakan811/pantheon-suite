# CLAUDE.md

Hestia Space: a JUCE stem spacer (VST3 / AU / Standalone). One instance sits on each stem; the instances of a session see each other's spectra
through a table in the plugin binary, and each cuts only its own stem, in thirty third-octave bands, where a stem with a bigger claim is playing, and
puts it back from the front with distance cues (no reverb). A sidechain input brings in a track that has no Hestia on it as one more stem.
See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Tests.cpp` has no JUCE in it (`Source/DSP` + `pantheon/dsp/Biquad.h`) and supports standalone `g++` DSP tests (including `-O3 -march=native` and `-ffast-math`, where tests [4], [5], [10], [13] pin FMA-sensitive zero cuts).

## Layout

```
Source/DSP/        no GUI dependencies, no JUCE; covered by Tests/Tests.cpp
  Roles.h            kBands (30), bandCentreHz(), the roles, their claims (anchors in Hz, claimAt(), claims())
  Bus.h              the table of 32 slots the instances publish to and read from; sharedBus() is the plugin binary's one
  Analysis.h         LevelBank: thirty fourth-order band-passes and their mean squares -> dB per band
  Carver.h           the cut: thirty peaking bells in series, and the inverse of their overlap
  Depth.h            the distance cues (cuesFor(): air, level, width, room) and EarlyReflections (eight taps up to 37 ms)
  Engine.h           the signal path and the rule (pressureOn()), SPREAD (spreadWeight, the banded table, spreadLevels), the tick, the sidechain stem, the monitor, the output gain
Source/RoleGuess.h   AUTO ROLE: the role a track name suggests (its keyword list and priorities), and `autoRoleOnName` (the rule the processor runs by itself); plain C++, the roles are `DSP/Roles.h`'s
Source/UI/SpaceView.h  the display (and `UI/HestiaUi.h` for stem colours and display scales)
../../shared/dsp/    Biquad.h (the bells and the band-passes are `pdsp::Biquad`)
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Setup & bus lifetime
- The bus is relaxed atomics, on purpose
- What is published is the input, never the output
- Decentralised
- The rule
- The tick
- The cut is bit-exact when it is none, because the bells that are none are not run
- SPREAD changes the levels the rule reads, not the claims or the bus
- Depth is cues, not a room
- The sidechain is one more stem
- The overlap is inverted
- The analysis is in the time domain on purpose
- Monitoring is not state
- HOLD
- AUTO ROLE by itself
- Track names and COPY TO MIX live on the bus
- UNDO and A / B
- Parameters

## DRY: where each thing lives

- the bands, the roles and their claims -> `Roles.h` (the engine, the display and the tests read them); the anchors are the only place a role is defined
- the rule and its constants -> `Engine.h` (`pressureOn`, `kDominanceSpan`, `kPresenceLoDb` / `kPresenceHiDb`); SPREAD's slopes, reach and weights -> `Engine.h` (`kSpreadDownDbPerBark`, `kSpreadUpDbPerBark`, `kSpreadBands`, `spreadWeight`); the depth's cues and constants -> `Depth.h` (`cuesFor`, `kAirHz`, `kAirMaxCutDb`, `kLevelMaxCutDb`, `kWidthMaxLoss`, `kReflectMax`, `kDistanceYield`)
- defaults -> `EngineParams`; stem colours and scales -> `UI/HestiaUi.h`

## Gotchas already paid for

- `kFloorDb` is -120 in `hestia::` (the bus's silence) and the display's -90 is `gui::kSpectraFloorDb`: do not shadow one with the other.
- All instances of one test process share `sharedBus()`; a UiCheck that makes processors puts the pair it measures in a mix of its own (H) and sets the
  rest to Off, or they would see each other. `HestiaTests` builds its own `Bus` for each scenario.
- A reader that gathers *every* live stem of a group also gets the ones other tests published: use a `Bus` of your own in DSP tests.
