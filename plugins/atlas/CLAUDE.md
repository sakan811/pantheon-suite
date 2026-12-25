# CLAUDE.md

Atlas Span: a JUCE multiband compressor (VST3 / AU / Standalone) with one to six bands made on a spectrogram (they start as
the six main bands of music, `shared/dsp` MusicBands.h); the display marks peaks and regions that jump; each band has a compressor on Stereo / L/R / M/S / Left / Right / Mid / Side, a solo, a delta and a gain match; the
split is Zero Latency or Linear; the compressors can be oversampled. See `README.md` for what it does and what has been
measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

## Layout

```
Source/DSP/        no GUI dependencies; covered by Tests/Tests.cpp
  Compressor.h       Channels, BandParams, reductionDb() (the gain computer), Level (the detector), GainFollower (attack / release on the gain)
  LinearSplit.h      the linear-phase split: kernels from the crossovers, FFT overlap-save, the top band as the complement
  Learn.h            BandProfile: what LEARN makes of a band's level over time (THRESH, RATIO, ATTACK, RELEASE); LoudnessMatch: the OUTPUT that LEARN ALL sets; plain C++
  Engine.h           the whole signal path, the tick, oversampling, makeup and gain match, solo and delta, meters, latency
Source/Target.h      TARGET: the shifts of THRESH from a curve and the bands' typical levels; plain C++
Source/Parameters.h  readParams(), layoutOf(), addSplit() / removeSplit()
Source/Presets.h  the factory presets
Source/UI/BandView.h the display (spectrogram, band edges, PEAK / JUMPS)
../../shared/dsp/    SpectrumIssues.h (`pdsp::SpectrumGrid`, `pdsp::IssueFinder`: plain C++, tested by AtlasTests [9]), SpectrumAnalyzer.h, AnalyzerTap.h
../../shared/ui/     Spectrogram.h (`ui::Spectrogram`: the ring of rows the display draws)
../../shared/dsp/    MusicBands.h (the six bands, `pdsp::BandSplitter`: the zero-latency split), Biquad.h
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Setup & parameters
- The tick
- A band adds its difference
- The detector
- A band that is off is not run
- The two splits have the same bands
- Upward compression
- The knee
- Look-ahead
- The sidechain
- MIX
- Bypass
- Learn and TO ALL
- Latency
- The beginner's note
- One to six bands
- The display is not audio analysis
- Solo and delta are monitoring, not state
- Gain match
- AUTO T and AUTO R
- Parameters

## DRY: where each thing lives

- the six bands, their names, default edges and the zero-latency splitter -> `shared/dsp` MusicBands.h (shared: run the other plugins' tests too)
- the defaults of a band -> `BandParams`
- which signals a channel mode runs -> `usesMidSide` / `runsFirst` / `runsSecond` / `isLinked` in `Compressor.h`
- the look-ahead choices -> `kLookaheadMs` / `lookaheadSamples()` in `Engine.h` (the parameter's names, the engine and the editor read them); the presets and what each is for -> `presets()` in `Presets.h` (`ui::Preset::purpose` is the tooltip; `isGlobalParameter()` says what a preset keeps)
- the order of the crossovers -> `orderedCrossovers()` in `Engine.h` (the engine and the editor's labels use it)

## Gotchas already paid for

- A single tone's reduction measured on the whole output is less than the band's (its neighbours carry part of it): tests that check the law solo the band (`runSolo`).
- A tone inside a band is lower than on the whole signal (100 Hz is 3 dB down in a 70 to 160 Hz band): anything that sets a threshold has to read the band, not the input.
- Every strip owns its `ui::Choice` / `ui::Toggle` controls (`AtlasEditor::Strip`).
