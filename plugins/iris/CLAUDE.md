# CLAUDE.md

Iris Prism: a JUCE dynamic equaliser (VST3 / AU / Standalone, macOS). Eight bands, each on Stereo / Left / Right / Mid / Side,
optionally dynamic; a Clean and a Sat mode; a Phase mode (Zero Latency, Linear, Linear HQ); Delta, Gain Match; solo for a band, for what a band adds, and for six frequency
regions. See `README.md` for what it does and what has been measured; this file is what you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- After rebuilding the plugin, also run `IrisHostCheck` on `build/Iris_artefacts/Release/VST3/Iris Prism.vst3` and `auval -v aufx Irsp Irsa` (`pluginval` is not available).

## Layout

```
Source/DSP/        no GUI dependencies; everything here is covered by Tests/Cases/*.cpp
  Band.h             BandType, Placement, BandParams, BandFilter (biquad or Butterworth cascade), bandResponseDb(): the curve the display draws
  Dynamics.h         Detector (band-matched filter + smoothed mean square) and dynamicOffsetDb(): the gain computer; DynamicsUsage (the editor's "never moves / always at full range" check)
  ResonanceFinder.h  narrow, lasting peaks in a spectrum (the display's markers); GUI-free, fed by the display's timer
  Masking.h          MaskingMeter: where this track and the sidechain (or another instance) mask each other (the display's clash zones); GUI-free, fed by the display's timer
  Peers.h            PeerRing / Peer / PeerRegistry / PeerListener: other Iris instances in the host process, found by track name; GUI-free
  ReferenceMatch.h   SpectrumProfile (the display's spectrum averaged on a 1/6-octave grid), Shape (a profile with the level taken out), the reference as text, match::matchBands; GUI-free, fed by the display's timer
  LinearPhase.h      LinearFilter: the linear-phase modes (kernels from the bands' |H|^2, FFT overlap-save, the delay line, the solo curve); PhaseMode, LinearSpec, latencyFor()
  Saturator.h        Shaper: three curves, residual ADAA, DC block
  Crossover.h        RegionSplitter (the shared pdsp::BandSplitter: six regions, flat sum), regionName()
  Engine.h           the whole signal path, the tick, solo, delta, gain match, meters, analyzer taps
Source/Parameters.h  band helpers
Source/Presets.h  the factory presets
Source/UI/           `UI/IrisUi.h` (Iris' own words/colours), `UI/EqView.h` (the display: the class; its code is in EqViewPaint, EqViewInput, EqViewAnalyser, EqViewReference and EqViewMasking.cpp)
../../shared/dsp/    Biquad.h (with the EQ designs), AnalyzerTap.h, SpectrumAnalyzer.h, BandLink.h (PASTE), MusicBands.h (the six bands and their splitter): shared with Hephaestus and Themis; BandGrid.h (ReferenceMatch.h's grid): with Themis and Olympus, namespace `pdsp`
Tests/               Tests.cpp (the table of groups; `IrisTests masking` runs one), Cases/ (the DSP tests, one file per topic; Support.h is what they share), HostCheck.cpp (loads the VST3), TestSignals.h
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Parameters & buffers
- Phase modes and latency
- No allocation after `prepare()`
- Hops are counted in samples from the start
- The curve comes from `BandFilter::powerAt`
- Placements are a 2 x 2 matrix of kernels
- Without bands the filter is skipped
- SAT is ignored in the linear modes
- The FFT is JUCE's single-precision one: the floor is about -130 dB, …
- Bands add their difference
- The tick
- A bell or shelf at 0 dB is not run
- Dynamics
- Sat
- Low-frequency filters are `double`
- Solo and Delta are monitoring, not state
- Region solo sums flat
- The sidechain is never heard
- Other instances (`Peers.h`)
- The audio thread never takes the registry's mutex
- The ring is on the heap
- The choice is the project's, not the view's
- A peer that is not playing is fed as silence
- What is published is the output after the equaliser (and after a ban …
- Display analysis is not audio analysis
- Reference and match
- Paste
- Parameters

## DRY: where each thing lives (change it there only)

- crossover defaults -> `defaultCrossoverHz` in `DSP/Band.h` (`Parameters.h` and the engine use it)
- per-band parameter ids -> `bandIds()`; adding, removing and clearing bands -> `addBand`, `removeBand`, `clearBands` (the display's double-click, its menu, Delete and Backspace, and the ADD BAND / REMOVE / CLEAR ALL buttons all call them; a solo on a band that goes off ends with it: `EqView::keyPressed` ends it at once, every other way of removing a band — REMOVE, the menu, CLEAR ALL, UNDO — is caught by `EqView::timerCallback`)
- which channels a placement touches -> `touchesLeft` / `touchesRight` / `touchesMid` / `touchesSide` in `Band.h`
- the curve of a band -> `BandFilter` (the engine runs it, the display draws it through `magnitudeAt`, the linear modes sample it with `powerAt`, the tests measure it: all agree)
- the phase mode's latency and sizes -> `LinearSpec` / `latencyFor()` in `DSP/LinearPhase.h` (`phaseNames` in `Parameters.h`)
- placement colours -> `iris::gui::forPlacement()` in `UI/IrisUi.h`
- log-frequency axis -> `ui::FreqAxis` in `shared/ui`; biquad designs & analyzer -> `shared/dsp` (shared with Hephaestus: run `HephaestusTests` too; `Biquad::powerAt` was added for the linear modes)
- test signals and `check()` -> `Tests/TestSignals.h`, `Tests/Check.h`

## Gotchas already paid for

- `ui::Choice` and `ui::Toggle` are bound to one parameter for good, while `ui::Knob` can be re-bound: each band has its own type / placement / slope / dynamic-mode box and dynamic switch (only the selected band's is shown) while the knobs are shared and re-bound in `refreshBandPanel()`. The panel is driven by `bandSignature()` polled from the timer (selection, which bands exist, their types, whether they are dynamic): add state that changes what it shows to the signature.
- A hosted VST3's parameters are wrapper objects: find them by name, not `dynamic_cast<RangedAudioParameter*>`. Its editor is a native view, so editor screenshots instantiate `IrisProcessor` directly (`Snapshot.cpp`).
- In `HostCheck`, change the bus layout with `setBusesLayout` (and put it back), never with `setPlayConfigDetails` alone: the plugin's buses stay as they were, the host then sends the wrong number of channels, and JUCE's own wrapper overruns its scratch buffer. Symptom: a crash with a different backtrace every time, in whatever allocates next (the FFT setup, `Desktop::Desktop`, a `ValueTree` destructor). Apple's Guard Malloc (`DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib`) names the real site.
- `HostCheck` randomises every wrapper parameter, the host's own **Bypass** included; clear it before anything that measures audio. Its `test::failures` is global, so one early failure also fails the later "all of them" checks: read the first `[FAIL]`.
- `Component::hitTest (int, int)` is virtual: don't name a one-argument helper `hitTest`. The warning flags reject hiding it.
- The digital filters are the analogue ones with the frequency axis warped (bilinear transform): a test that expects the analogue attenuation near Nyquist is wrong; use the prewarped formula (test [3]).
- A bell's contribution `H - 1` is not small far from its centre: it has phase, so a +6 dB Q = 1 bell still adds about -12 dB of the signal two octaves away. Test the *curve solo* of a band with a narrow bell, or far away.
