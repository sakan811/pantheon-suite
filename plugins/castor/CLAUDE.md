# CLAUDE.md

Castor Pair: a JUCE stereo imager (VST3 / AU / Standalone): the width of the sides in the six bands of music, mid and side level, mono bass, balance, a goniometer and a correlation meter. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Engine.h  no GUI, no JUCE: the width of each band (pdsp::BandSplitter), the crossfade, mid / side / mono below / balance / output, the correlation; covered by Tests/Tests.cpp
Source/Parameters.h  readParams(), pasteFromThemis()
Source/Plugin*.{h,cpp}  feeds `tapOut` (`pdsp::StereoTap`) for the goniometer
../../shared/dsp/    MusicBands.h (the six bands and `pdsp::BandSplitter`)
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- The splitter's bands are in phase, and so they sum to an all-pass of the sound, not to the sound
- `engaged` is the crossfade between the sound as it is and the split
- The rest is differences and gains that are exactly neutral
- LISTEN is applied by the processor, after the goniometer's tap
- Goniometer
- PASTE
- Parameters

## DRY: where each thing lives

- the six bands, their names, edges and the splitter -> `shared/dsp` MusicBands.h (shared: run the other plugins' tests too); the width knobs take their names and tooltips from it
- `drawWidthGlass` -> reads the six widths through `readParams` (a picture of the knobs and nothing measured)

## Gotchas already paid for

- A snapshot has to call `tickDisplay()` for the goniometer to get samples.
