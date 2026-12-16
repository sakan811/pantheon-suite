# CLAUDE.md

Dionysus Warmth: a JUCE saturator (VST3 / AU / Standalone): six curves, bias, tone, parallel mix, auto gain, half-band oversampling up to 8x. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP` has no JUCE in it (supports standalone `g++` DSP tests).

## Layout

```
Source/DSP/Shapes.h        the curves, saturate() (curve + bias), harmonicsDb() (what the editor shows), compensation() (AUTO GAIN), the antiderivatives and saturateAdaa() (ADAA, 1x)   <- one source for the engine, the display and the tests
Source/DSP/Oversampler.h   HalfbandStage (one doubling), Oversampler (the chain of one channel), oversamplingLatency()
Source/DSP/Engine.h        the signal path: drive, the oversampler around the curve, DC block, tone, the delayed dry sound, mix, output
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Latency is a whole number of samples
- The stages are half-bands, and the code uses it
- ADAA is the 1x path's, and it is off
- Gain 2 on the way up
- BIAS and the DC
- The display is the curve, not a measurement
- MIX
- LOW CUT is on the saturated path only
- DELTA is `Engine::delta`, an atomic the editor sets, not a parameter
- Bypass
- Setup
- Parameters

## DRY: where each thing lives

- the curves and their names for the user -> `Shapes.h` (`shape()`), `Parameters.h` (`shapeNames`); the harmonics and the AUTO GAIN factor -> `Shapes.h`
- the oversampling factors and latencies -> `Oversampler.h`

## Gotchas already paid for

- Test aliasing with a harmonic far above Nyquist (a 7 kHz sine's 5th, 35 kHz), not one just above (a 9 kHz sine's 3rd, 27 kHz, sits in the half-band's transition band and is only 38 dB down at 8x).
