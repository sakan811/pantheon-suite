# CLAUDE.md

Hephaestus Forge: a JUCE mastering saturator (VST3 / AU / Standalone, macOS). The user draws up to six
bands over the spectrum; each is either **Saturate** or **Harmonic Fill** (an adaptive, missing-fundamental
style harmonic generator). See `README.md` for what it does and the research behind it; this file is what
you need to change it safely.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- After rebuilding the plugin, also run `HephaestusHostCheck` on the installed VST3 bundle and `auval -v aufx Hphs Hpha` (`pluginval` is not available in the sandbox).
- Note: `COPY_PLUGIN_AFTER_BUILD TRUE` is unconditional (see [docs/STATUS.md](../../docs/STATUS.md)).

## Layout

```
Source/DSP/        no GUI dependencies; everything here is covered by Tests/Tests.cpp
  Band.h             BandMode, maxBands, effectiveRange(), harmonicReach(), harmonicSpan(): where a band really sits and where its harmonics land
  Waveshaper.h       curves + residual-ADAA shaper
  Saturator.h        user-placed saturate bands: band-pass, per-band oversample + shape, outputs only the distortion
  FundamentalEngine.h  Chebyshev "extend" (+ adaptive gain) + difference-tone "rebuild", GapDetector, harmonicsForTone()
  PartialTracker.h   the Clean fill's note follower: pitch bank + one integrator per channel + confidence gate (see "Clean fill" below)
  OctaveGenerator.h  the Octave fill: STFT peak synthesis, N - 1 samples of latency (see "Octave fill" below)
  Engine.h           BandParams, latency alignment, band mixing, M/S, gain match, delta, meters, analyzer taps
../../shared/dsp/  Biquad.h, AnalyzerTap.h, SpectrumAnalyzer.h (calibration pinned by test [10]), MusicBands.h (band solo strip; test [12b]), namespace `pdsp`, shared with Iris (and Themis)
Source/Parameters.h  presets, band helpers, legacy migration
Source/UserPresets.h the user's own presets: one XML file each (0..1 values by id, all but the session-wide ones) in `UserPresets::defaultFolder()`; the processor owns one, tests point it at a temp folder
Source/UI/HephaestusUi.h  words and mode colours
Tests/               HostCheck.cpp (loads the VST3), TestSignals.h
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- Setup
- Latency
- Saturate bands add their distortion; they never replace the signal
- ADAA maths
- Low-frequency filters are `double`
- Bands start and stop cleanly
- Band solo is monitoring, not state
- Bad samples
- Fundamental engine
- Clean fill
- Octave fill
- Adaptive fill
- Clean fill and a moving edge
- Undo, A/B and presets
- Parameters

## DRY: where each thing lives (change it there only)

- "off" thresholds -> `Parameters.h`
- how a fill band makes its harmonics (Warm / Clean / Octave) -> its `bN_character` parameter (`BandIds::character`, a choice, version 3), read into `Params::character` by `readParams()`; whether it asks for the octave latency -> `usesOctave()` in `Engine.h` (the processor passes it to `Engine::prepare`); the editor's selector is re-bound to the selected fill band in `refreshBandPanel()` and is not a knob slot (the six slots are full)
- per-band parameter ids -> `bandIds()`; adding / removing a band and switching its mode -> `addBand`, `removeBand`, `setBandMode`
  (the spectrum menu, the double-click menu and the band panel buttons all call these; Delete / Backspace in the spectrum calls
  `SpectrumView::keyPressed`, and removing a soloed band ends the solo there, `removeBandAndSolo`); CLEAR ALL -> `clearBands` (one undo step, none when no band is on; the editor ends the solo); bands pasted from another plugin
  (`pdsp::link`, `shared/dsp/BandLink.h`) -> `pasteBands` (fill bands only)
- what a fill band's ABOVE read-out shows -> `FundamentalEngine::currentReachDb()` (the same energies the adaptive fill compares), published per band as `Engine::bandReachDb`
- where a band really sits (minimum width, the 2 kHz fill limit), where its harmonics land (the zone the display shades) and which harmonics
  fit below Nyquist -> `effectiveRange()` / `harmonicSpan()` / `highestHarmonic()` / `harmonicReach()` (the adaptive measurement region) in `Band.h`
  (engine, spectrum view and tests all call them; test [5f] pins the span against measured energy)
- what a preset is for (its tooltip) -> `Preset::purpose` in `Parameters.h`, one line each; `UiCheck` fails a preset without one
- band colours -> `hep::gui::forMode()` in `UI/HephaestusUi.h`
- knob id / caption / tooltip / panel membership -> `knobSpecs` and `panelSpecs` (character, master) and `bandKnobSpecs` (the six slots that follow the selected band) in `PluginEditor.cpp`
- log-frequency axis -> `ui::FreqAxis` in `shared/ui` (`SpectrumView.h` only aliases it)
- test signals and `check()` -> `Tests/TestSignals.h`, `Tests/Check.h`

## Gotchas already paid for

- A hosted VST3's parameters are wrapper objects: find them by name, not `dynamic_cast<RangedAudioParameter*>`.
  Its editor is a native view, so editor screenshots must instantiate `HephaestusProcessor` directly (`Snapshot.cpp`).
- The analyzer uses Hann, so an off-bin sine can read up to 1.42 dB low (scalloping). That is expected, not a bug.
- `Component::hitTest (int, int)` is virtual: don't name a one-argument helper `hitTest` (it hides it and the plugin's
  warning flags reject that). Don't name a local `range` inside `SpectrumView` either; it shadows the analyzer setting.
- The editor's band panel is driven by `bandSignature()` polled from the timer (selection, which bands exist, their
  modes); knobs are re-attached when it changes. If you add state that changes what the panel shows, put it in the signature.
- `HostCheck` randomises every wrapper parameter, the host's own **Bypass** included; it must be cleared before anything
  that measures audio (it ends up engaged or not depending on how many parameters precede it, so adding parameters can
  silently flip it). Symptom: audio undelayed and latency "stuck" at whatever it was before. The same randomising leaves the plugin's own **Delta** and **Mix** wherever the last draw put them, so the latency section sets Delta, Gain Match and Mix by name, and every band's Character to Warm (an Octave band adds its generator's latency), before measuring, and the state round trip gives a stepped parameter (the wrapper's Program included) one of its own steps (`randomValue`): both failed after the Clean switch added six parameters, with a plugin that was fine, until they were made independent of the draw.
- A hosted VST3 wraps state in its own chunk, so `HostCheck` cannot feed it a hand-built session; legacy-session
  tests go through `HephaestusProcessor` directly (`UiCheck`).
