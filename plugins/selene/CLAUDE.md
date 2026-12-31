# CLAUDE.md

Selene Poly: a 16-voice polyphonic analog-style synthesizer (VST3 / AU / Standalone) voiced for City Pop: dual oscillators with PWM, -1 octave sub, 2-operator FM, plucked and bowed string models in place of oscillator 1, ZDF SVF filter, dual ADSRs, global LFO, BBD stereo chorus, and stereo tape echo. See `README.md` for what it does and what has been measured; this file owns what keeps it safe to change.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/DSP/` has no JUCE in it; `SeleneTests` tests it directly.

## Layout

```
Source/DSP/Engine.h     Plain C++20 16-voice poly/mono/unison synth engine, filterMagnitudeAt(), no JUCE, no allocations in process()
Source/DSP/Strings.h    StringVoice: the plucked and bowed strings, one table row (StringSpec) per instrument; Tests/StringTests.h
Source/Parameters.h     44 parameter IDs, readParams()
Source/Presets.h        38 presets: 24 City Pop synths, 14 strings
Source/Plugin*.{h,cpp}  JUCE synth AudioProcessor wrapper (0 inputs, stereo output, MIDI in) and 1280x800 editor
```

## Rules that keep it correct

- **MIDI handling.** `SeleneProcessor::processBlock` converts JUCE MIDI messages into a fixed stack array (`std::array<selene::MidiEvent, 512>`) without allocating, and passes `keyboardState.processNextMidiBuffer` first so the editor's audition keyboard plays alongside host MIDI.
- **Synth buses.** No input bus, stereo output only (`isBusesLayoutSupported` rejects active input buses and non-stereo outputs). `processBlockBypassed` clears the output buffer.
- **Parameters.** The order of `voiceModeNames`, `oscWaveNames`, `filterModeNames`, `lfoWaveNames`, `chorusModeNames`, `stringTypeNames`, and `stringPlayNames` must match the engine enums in `Engine.h` and `Strings.h`. Hint 2 (added after the first version): `stringType`, `stringPos`, `stringTouch`, `stringRing`, `stringBody`, `stringPlay`; the others are 1.
- **To reuse a voice, call `cut()`, not `reset()`** (which is for silence at once: All Sound Off). It fades out in the bank beside; a voice that stops in one sample is a click, and `Unison` steals at every chord change. Tests [21].
- **Strings.** `stringType` off must stay bit for bit what the synth was: the string has its own noise generator and is not run (Tests [19]). Delay lines are allocated in `prepare()` only, for 8 Hz, the engine's lowest pitch.
- **A string's delay is the period less the time its filters take** (`filterDelay`, `stiffDelay` in `update`). A filter added to a loop must be taken off there too, or every note goes flat; Tests [16].
- **A bow starts in the motion it should settle into** (`startBow`), and its grip follows its place. From rest, or with a grip outside that range, many notes squeal an octave up or crack, as they do on a string damped short, so `RING` under 50% acts only once the bow is off; Tests [18] sweeps the knobs, so rerun it after any change to the friction.
- **A bowed note must not stand still.** Against recordings the partials of the first model moved by 0.1 to 0.4 dB where a real string's move by 2 to 5, and it was heard as a synth. `Box` (forty resonances), `inRoom` (reflections under 80 ms), the wandering arm, `leaned` (the bow's weight tilts the tone) and `vibrato()` make that motion, and `evened` keeps a note from being lost in a hole of the body; Tests [22]. No two strokes are alike (`luck`, `miss`), and the tone's balance (`far`, `small`, the body rows) was set against ten recorded violin phrases and five cello notes; Tests [25]. Of the plucked strings the two guitars use `Box`, none the rest.
- **A guitar's partials must beat and its wood must knock** (`isGuitar`): the string swings two ways (`across`, weaker, a hair flat, longer), `thump` drives the body and `scrape` is the nail. Measured, one string alone died in a straight line and was heard as a synth; Tests [23]. The electric guitar swings two ways too, without the wood. The basses and pizzicato have neither.
- **Wood is what sounds between the partials:** the hand's knock and tap (`thump`) and the bow's rub go into `Box`, not beside it, a guitar's body has the room's first echoes (`inRoom`), and `lifted` takes the fundamentals a body that size cannot give. Set against three sets of recorded guitars; Tests [26].
- **Steel is not a brighter nylon:** what tells them apart is a top above 3 kHz that rings on (`ringHigh` in its `StringSpec`), not the pluck. With a third of it, steel was heard as nylon; Tests [23].
- **A guitar has two hands and no long note** (`isFretted`): `longNote` is Picked and `plucked` Fingered (`byHand` moves TOUCH, never PLACE); the parameter's names hold both, the editor shows the one that fits (`playName`).
- **What made a guitar sound like MIDI** was measured on recorded phrases with known notes (GuitarSet, five players), the same notes played by Selene: every pluck alike, a chord struck at one instant (`Engine::strum`), silence between notes (`OpenStrings`), a click louder than the string, and, on steel, highs that rang far too long. The numbers in `handsOf` and in nylon's and steel's `StringSpec` come from a search against those recordings, not from taste: moving one by hand undoes the others, so measure the distance again. The pitch lives too (`astray`). Compare phrases, not single notes; Tests [23], [27].
- **Keyswitches** (`playKey` in `Engine.h`): a low key that was taken on its way down is taken on its way up, whatever was switched in between, else a note hangs. A note keeps the way it began (`StringVoice::play`, set by `trigger`); in `Mono` another way of playing is a new stroke beside the old one (`cut`), else it clicks. Tests [24].
- **A bend and a vibrato are pitch, so the engine asks the string for them** (`bend`, `swing`) and adds them to the note. A new way goes before `keys` in `StringPlay` only until this list is on `main`; after that it goes last.
- **Editor size.** `SeleneEditor` has fixed design size `1280 x 800` (`ui::editorHeightFor(1280)`).
