# Selene Poly

A 16-voice polyphonic analog-style synthesizer voiced for 80s City Pop: BBD chorus pads, FM electric pianos, slap bass, and tape-echo leads, with plucked and bowed strings by physical model: guitars, basses, and violin to double bass.

**Format:** VST®3 · AU · Standalone (`0 in / 2 out`)

![Selene Poly Showcase](docs/showcase.gif)

*Live animation of `SeleneSnapshot`: filter curve and envelope sweep on the left, triggered oscilloscope on the right, and clickable `C3–B4` audition keyboard.*

## Theme

**Name origin:** *Selene* is the goddess of the moon, fitting for late-night City Pop chords and twilight pads; *Poly* is its 16-voice polyphonic analog-style architecture. (CMake targets, namespaces, and plugin codes use the short name `Selene`.)

### Core philosophy

- **Voiced for 80s City Pop, real-time safe.** Subtractive + 2-operator linear FM engine with string models (`Engine.h`, `Strings.h`, plain C++20, zero JUCE, zero audio-thread allocations or locks).
- **Classic dual-oscillator warmth.** PolyBLEP/PolyBLAMP oscillators, `-1 oct` sub, ZDF resonant filter, dual ADSRs, global LFO, BBD stereo chorus, and stereo tape echo.
- **Strings that are strings.** In place of Osc 1 a model of a plucked or bowed string and its body (`Strings.h`): where it is touched decides which partials sound, the highs die first, a bow holds the note as long as the key, and under a bow the sine `LFO`'s pitch is a player's vibrato, each voice its own.
- **Built-in instrument only, never an audio effect.** Stereo synth (`0 in / 2 out`) with no external audio input or sidechain; not wavetable, granular, or sample-based, and the strings do not replace a recorded player.
- **Honest about digital headroom and limits.** Unoversampled FM/filter drive can mildly alias near `98%` resonance, and stacked chords need `Master Gain` headroom.

## See it

| View | Preview | What to look at |
|---|---|---|
| **Default editor** | ![Selene Poly](docs/screenshot.png) | Fmaj9 chord on *Tokyo Night Pad*: static filter curve, dashed envelope sweep, triggered scope. |

### UI colour legend

See [root UI colour legend](../../README.md#ui-colour-legend-hardwareh) for shared `Hardware.h` hex codes (`SeleneUi.h` defines `kFilterCurve`, `kScopeTrace`, and `kChorusGlow`).

| Swatch | Hex | UI Element | Meaning |
|---|---|---|---|
| 🟣 | `#7d4a86` | `kFilterCurve` (`FILTER RESPONSE` trace & fill), active white audition keys, lit switches | Static ZDF filter frequency response (`20 Hz – 20 kHz`, `−36` to `+18 dB`) and held white keys |
| 🩷 | `#b0366e` | `kScopeTrace` (`OSCILLOSCOPE` trace & fill), dashed filter env peak curve, LCD readouts, active black keys | Triggered output waveform, maximum envelope sweep (`ENV AMT`), active voice/preset readouts, and held black keys |
| 🟣 | `#6a54b0` | `kChorusGlow` (`SeleneUi.h`) | Twilight City Pop accent colour defined for chorus/shimmer styling |
| 🟠 | `#a3540c` | Bottom note strip warnings | Alerts for output peak `≥ 0.99` / `Master Gain ≥ +6 dB`, `Resonance ≥ 90%`, or `Cutoff < 120 Hz` with low env/keytrack |

## Try it

| Recipe | Setting | What you see / hear / measure |
|---|---|---|
| **Twilight Pads** | Load *Tokyo Night Pad* or `Osc 1` Pulse (`35%` PWM), `Osc 2` Saw (`+14 ct`), `Chorus I+II`, `LFO → PWM` | Wide stereo BBD chorus shimmer with animated PWM and gentle `Analog Drift`. |
| **Glassy FM EPs & Bells** | `Osc 1 & 2` `Sine`, `Osc 2 Semi +12` or `+19`, `Osc 2 FM 40–72%`, `Chorus Mode I` | Bell-like partials (`> 30 dB` 3rd harmonic lift at full linear FM) with stereo motion. |
| **Slap / Boogie Bass** | `Voice Mode = Mono`, `Sub 65–85%`, `Chorus Off`, `Echo Mix 0%`, `Filter Env +65–78%`, `Decay 140–170 ms` | Tight `-1 oct` sub punch, legato `Glide` (`0–500 ms`), and fast percussive filter sweep. |
| **Guitar** | Load *Nylon Guitar*, *Steel Guitar* or *Clean Electric*; `PLACE` toward `2%` for the bridge, `RING 0%` for a palm mute | A stiff string's slightly sharp partials; plucked at `50%` the even partials are gone. |
| **Bass** | *Finger Bass*, *Pick Bass*, *Upright Bass* (`Mono`); overlap two notes | The second note is a hammer-on: softer, without a gap; letting it go is a pull-off to the first. |
| **Violin to double bass** | *Solo Violin / Viola / Cello*, *Bowed Double Bass* (`Mono`), *String Section* (`Unison`); mod wheel for vibrato | Overlapped notes slur under one bow; `TOUCH` is how firmly it presses. |
| **Headroom for stacked chords** | Lower `Master Gain` (e.g. *Velvet Strings* / *Breezy Ensemble* default to `−5.0` / `−5.5 dB`) | Prevents bottom-strip `peak ≥ 0.99` warnings in 16-voice `Poly` or 4-note `Unison`. |

> [!TIP]
> **Workflow & MIDI:** Step 38 presets, then your own, with `<` / `>`, use **A/B**, **Undo/Redo** (`Cmd+Z`), and click the `C3–B4` keyboard alongside Pitch Bend, `CC64` sustain, and `CC1` mod wheel.

> [!NOTE]
> **Voices & display:** `Poly` runs 16 voices, `Mono` uses last-note legato glide, `Unison` stacks 4 stereo voices (`4` notes max); the oscilloscope triggers on the first rising zero-crossing.

> [!WARNING]
> **Resonance & low cutoff:** `Reso ≥ 90%` nears self-oscillation, `Master Gain ≥ +6 dB` warns on the strip, and `Cutoff < 120 Hz` with `Env Amt < +10%` and `Keytrk < 20%` can mute high notes.

> [!CAUTION]
> **Instrument only:** Accepts MIDI in and stereo out (`0 in / 2 out`); cannot filter external audio or load wavetable/granular samples.

## Reference

### Controls (44 parameters)

| Group / Module | Control | Range / Options | Default | Purpose |
|---|---|---|---|---|
| **Header / Analog** | **Preset** | 38 presets: 24 City Pop synths, 14 strings (`<` / `>` step through them and your own, and wrap) · [your own](../../README.md#your-own-presets-undo-and-ab) | `Init` | Loads all 44 parameters (unspecified return to defaults) |
| **Header / Analog** | **Voice Mode** / **Glide** | `Poly, Mono, Unison` · `0 – 500 ms` | `Poly` · `0 ms` | 16-voice poly, mono legato, or 4-voice stereo unison (`4` notes max); glide time |
| **Header / Analog** | **Analog Drift** / **Master Gain** | `0 – 100%` · `-24.0 – +12.0 dB` | `20%` · `-3.0 dB` | Per-voice slow pitch/filter drift; master stereo output level |
| **OSC 1** | **Wave** / **PWM** / **Sub** | `Saw, Pulse, Triangle, Sine` · `5 – 95%` · `0 – 100%` | `Saw` · `50%` · `35%` | PolyBLEP/PolyBLAMP Osc 1 + pulse width + `-1 oct` sub |
| **OSC 2** | **Wave** / **Semi** / **Detune** | `Saw, Pulse, Triangle, Sine` · `-24 – +24` · `-50 – +50 ct` | `Saw` · `0` · `+8.0 ct` | Osc 2 waveform, coarse semitones, fine detune |
| **OSC 2** | **FM** / **Mix** / **Noise** | `0 – 100%` · `0 – 100%` · `0 – 100%` | `0%` · `45%` · `0%` | Linear FM (`Osc 2 → Osc 1`), `Osc 1↔2` mix, white noise |
| **FILTER** | **Mode** / **Cutoff** / **Reso** | `LP 24, LP 12, BP 12, HP 12` · `20 Hz – 20 kHz` · `0 – 98%` | `LP 24` · `3.60 kHz` · `18%` | ZDF state-variable filter frequency & resonance |
| **FILTER** | **Env Amt** / **Keytrk** / **Drive** | `-100 – +100%` · `0 – 100%` · `0 – 100%` | `+35%` · `50%` · `15%` | Bipolar filter env depth, C4 keytrack, pre/stage saturation |
| **AMP ENV** | **A / D / S / R** / **Vel→Amp** | `1 – 5000 ms` (A/D/R) · `0 – 100%` (S/Vel) | `8 ms / 280 ms / 75% / 220 ms` · `70%` | Voice amplitude ADSR and velocity sensitivity |
| **FILTER ENV** | **A / D / S / R** / **Vel→Flt** | `1 – 5000 ms` (A/D/R) · `0 – 100%` (S/Vel) | `12 ms / 380 ms / 35% / 250 ms` · `55%` | Filter cutoff ADSR and velocity sensitivity |
| **LFO** | **Wave** / **Rate** | `Sine, Triangle, Square, S&H` · `0.05 – 20.00 Hz` | `Sine` · `4.20 Hz` | Global modulation source |
| **LFO** | **→Pitch / →Flt / →PWM** | `0 – 100 ct` · `0 – 100%` · `0 – 100%` | `0.0 ct` · `0%` · `0%` | Pitch vibrato, filter sweep, and Osc 1 PWM depth |
| **STRING** | **Type** | `Off, Nylon Gtr, Steel Gtr, Elec Gtr, Elec Bass, Upright, Violin, Viola, Cello, Dbl Bass, Pizzicato` | `Off` | A string in place of Osc 1 (`MIX 0%`, `SUB 0%`: the string alone); `Osc 2 FM` does not act on it |
| **STRING** | **Play** | `Long / Picked, Short, Tremolo, Plucked / Fingered, Muted, Harmonic, Bend, Vibrato, Keys C0-G0` | `Long / Picked` | How the string is played, from the next note on. The editor shows `Picked` and `Fingered` on the three guitars, `Long` and `Plucked` on the others. `Keys`: low keys choose, see [below](#keyswitches) |
| **STRING** | **Place / Touch** | `2 – 50%` · `0 – 100%` | `14%` · `50%` | Where it is plucked, from the bridge (a bow moves over `12 – 25%` with it); finger to plectrum, or bow pressure |
| **STRING** | **Ring / Body** | `0 – 100%` · `0 – 100%` | `50%` · `60%` | A quarter to four times the string's own ring (below 50% a bowed string is shortened only once the bow is lifted); body, or the cabinet of the electric ones |
| **CHORUS & ECHO** | **Chorus** | `Off`, `Mode I`, `Mode II`, `I + II` | `Mode I` | Classic 80s BBD stereo chorus |
| **CHORUS & ECHO** | **Time / Feedbk / Mix** | `40 – 1000 ms` · `0 – 85%` · `0 – 100%` | `320 ms` · `28%` · `12%` | Cross-fed stereo tape echo with feedback filtering & saturation |

### Signal flow

```
MIDI (Note, Vel, PB, CC1/CC64, C3–B4 Audition)
  └─► [Voice Allocator: 16 Poly / Mono Glide / 4-Voice Unison]
        └─► [Osc 1 (PWM) or String + Sub (-1 oct) + Osc 2 (Semi/Detune/FM) + Noise]
              └─► [ZDF SVF (Drive, Keytrack, Bipolar Filter Env, LFO)]
                    └─► [Amp Env] ─► [BBD Stereo Chorus] ─► [Stereo Tape Echo] ─► [Master Gain] ─► out
```

### Measured

- **`SeleneTests` (`27` groups at `48 kHz` + `44.1 / 96 kHz`):**
  - `[1–3]` NoteOn/Off decays to `< 1e-6` with `0` active voices; `16`-voice polyphony & stealing; Mono glide (`523.25 Hz` within `3 Hz`); `4`-voice stereo Unison spread.
  - `[4–6]` LP24 rolls off `> 12 dB` steeper than LP12; HP12 vs LP12 separation; bipolar filter env (`±`); Osc 2 linear FM (`> 30 dB` 3rd harmonic lift), `-1 oct` Sub (`> 30 dB` lift), white Noise (`> 25 dB` floor).
  - `[7–10]` Chorus `Off` transparent (`< 1e-6` stereo diff) vs `Mode I` / `I+II` stereo motion (`diff > 20`); Stereo Tape Echo taps; `CC64` Sustain hold/release; Pitch Bend (`440 → 493.88 Hz` within `2.5 Hz`).
  - `[11–15]` Sample-rate independence across `44.1 / 48 / 96 kHz` (`440 Hz` within `2 Hz`); extreme settings finite and `reset()` leaves `0.0` (`< 1e-7` over `20,000` echo samples); Mono→Poly leaves `0` phantom voices; Unison whole-group voice stealing.
  - `[16]` Strings in tune over each instrument's range at `44.1 / 48 / 96 kHz`: plucked within `1 ct` (first partial, in the first `0.4 s`; the last of a guitar note, `35 dB` down, drifts by up to `5 ct`, as its two ways of swinging part), bowed within `5 ct`.
  - `[17]` Plucked: the 12th partial dies more than `6 dB` faster than the first; `Ring` at 0, 50 and 100% differ more than `2.5` times; plucked at `50%` the 2nd partial is over `25 dB` weaker than at `14%`; steel's 14th partial is sharp, nylon's hardly; a plectrum and a hard note are brighter.
  - `[18]` Bowed: violin, viola, cello and double bass speak at all `144` settings of note, `Place`, `Touch` and `Ring` tried each, hold their level within `3.5 dB` (a bow is not even), and die away when the bow is lifted.
  - `[19–20]` `Type Off` leaves the other string knobs without effect bit for bit; hammer-on, pull-off, slur, release, change of instrument under a held note; notes 0 to 127 at `8` and `192 kHz` finite.
  - `[22]` A bowed note is alive: with vibrato its first six partials move by `2.2 – 4.2 dB`, its level wanders by `1 – 1.4 dB`, notes across the range stay within `6 dB`, vibrato grows in, two players do not swing together; held without vibrato, the brightness moves by itself (over `0.9 dB`), in a slur the bow gives way by over `3 dB`, and a section's players come in one after the other.
  - `[23]` Nylon and steel guitar: the partials beat (`0.6 – 4 dB` from a straight fall), the wood knocks under a high note, the nail scrapes, the same note plucked twice differs by `1.5 – 6 dB` a partial, and no note is more than `3 dB` weaker than its neighbours. The electric guitar's partials beat too. A third of a second after the pluck, steel has at least `12 dB` more of its tone above `5 kHz` than nylon on `A2`, `A3` and `A4`. A hard pluck starts `2 – 12` cents sharper than a soft one, and twenty plucks of one key land within `3 – 30` cents of each other; through a tremolo it does not move. The two guitar presets, as loaded and picked, differ by at least `12 dB` above `5 kHz`, a third of a second on. A guitar in the plugin is therefore up to some `20` cents off its key at times, on purpose.
  - `[24]` `Play`: each of the eight ways measured on a cello or on the guitars, by the knob and by the keys; the keys are silent, leave a held note alone bit for bit, leave none hanging, and are notes when `Play` is not on `Keys` or `Type` is `Off`.
  - `[25]` Bowed strings against recordings: the violin has `-9` to `-4 dB` of its tone above `1.4 kHz` and the cello `-12` to `-6.5 dB` above `700 Hz`; the same note bowed `24` times differs by `1.2 – 2.2 dB`, and the finger lands a few cents off and settles.
  - `[26]` Wood: in the first tenth of a second of a nylon or steel note the body lies `28 – 44 dB` under the string between its partials, the first partial of the lowest notes is weaker than the next two, and a violin's bow rubs through the body `40 – 52.5 dB` under the tone.
  - `[27]` A guitar in a phrase: the same key at the same velocity differs from pluck to pluck by `0.6 – 2.8 dB` in level and `0.8 – 3.6 dB` in brightness, the open strings ring on after a key, a picked chord is strummed in `15 – 45 ms` (down, and up again when the next comes within `0.3 s`), a chord already spread by hand stays one stroke, a fingered one sounds within `3 – 18 ms`, a fingered high note keeps up with the middle, the open strings are in tune at every sample rate, and steel has `3 – 14 dB` more between `150` and `300 Hz` than between `700` and `2000 Hz`.
  - `[21]` No click where a voice is stolen: chord changes past the last voice, in `Unison` and `Poly`, and a change to `Mono` under a held chord are at most `2.5` times as sharp as the first chord's own start and the sound between.
- **`SeleneUiCheck`:** Verifies `"Selene Poly"`, `44` parameters, `1280×800` (16:10) non-overlapping layout, `38` presets & `<`/`>` wrap, every string preset alone and at a playable level, A/B compare, Undo/Redo, audition keyboard trigger, advice notes (`≤ 108` chars), and state round-trip.

### Limits

- **16 voices max:** Unison uses 4 voices per note, capping simultaneous unison notes at 4 before voice stealing engages. A stolen voice fades out in `5 ms`.
- **Stereo synth only:** MIDI in, stereo out (`0 in / 2 out`); no external audio sidechain or audio-in filtering.
- **A model, not a recording:** the bodies are resonances of the right size (forty for an acoustic guitar or a bowed string, both with a few early reflections; six for the others), not measured instruments; no fret noise, no bow changes, and one bow stroke lasts as long as the key. The bow's place is held to where it speaks, so there is no *ponticello* scrape.
- **Heard by one person:** the bowed strings, the nylon, steel and electric guitars and the keyswitches pass; the guitars' playing has been rebuilt since and is still to be heard.
- **No oversampling on filter/FM drive:** High FM depths and resonance near `98%` at very high pitches can exhibit mild aliasing.

#### Keyswitches

With `Play` on `Keys C0-G0`, eight keys below every instrument's range choose how the next notes are played. They make no sound, the choice stays until another key is pressed (loading a project, bypass and a new sample rate go back to Long, so put a key at the start of the part), and a note that is held goes on as it began. Some programs name the octaves differently, so go by the MIDI number.

| Key | MIDI note | Way | Bowed | Plucked |
|---|---|---|---|---|
| `C0` | 12 | **Long**; a guitar: **Picked** | as long as the key | a plectrum, from soft to hard with `Touch`; it rings as long as the string does |
| `C#0` | 13 | **Short** | the bow leaves after `0.11 s` | the finger comes off after `0.14 s` |
| `D0` | 14 | **Tremolo** | about 11 strokes a second | about 11 plucks a second |
| `D#0` | 15 | **Plucked**; a guitar: **Fingered** | the same instrument, plucked with the finger | the flesh of a finger, soft and round; on a bass and *Pizzicato* as Long |
| `E0` | 16 | **Muted** | a mute on the bridge: soft and dark | the side of the hand on the strings |
| `F0` | 17 | **Harmonic** | flute-like, at the key's own pitch | bell-like, at the key's own pitch |
| `F#0` | 18 | **Bend** | slides up a whole tone into the note | struck a whole tone low and pulled up to the note in `0.24 s` |
| `G0` | 19 | **Vibrato** | twice as wide as the preset's own | grows in after the pluck; `LFO` rate `4.5 – 6.5 Hz` |

On the guitars in `Poly`, keys that start on one instant are one chord: the plectrum runs over it, about `6 ms` a string. Notes you have already spread by hand stay as you placed them, up to `6 ms` later.

For a bend of your own, use the pitch wheel (a whole tone either way), and the modulation wheel adds vibrato to any way of playing.

## Build & develop

See [root Build & develop](../../README.md#build--develop) for shared prerequisites and image-generation rules, and [CLAUDE.md](CLAUDE.md) for invariants.

```bash
scripts/build.sh selene             # builds & runs SeleneTests + SeleneUiCheck
scripts/build.sh selene all         # tests | ui | snap | vst3 | au | app | all
scripts/build.sh selene mcp         # SeleneMcp, the MCP server for an agent, and its self-test
scripts/showcase.sh selene          # regenerate docs/showcase.gif
```

Plain CMake (from `plugins/selene`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Selene_VST3 Selene_AU Selene_Standalone -j 10   # add -DSELENE_INSTALL_AFTER_BUILD=ON to install (macOS)
cmake --build build --target SeleneTests && ./build/SeleneTests_artefacts/Release/SeleneTests
cmake --build build --target SeleneUiCheck && ./build/SeleneUiCheck_artefacts/Release/SeleneUiCheck
cmake --build build --target SeleneSnapshot && ./build/SeleneSnapshot_artefacts/Release/SeleneSnapshot docs/screenshot.png
```

## Licence

AGPL-3.0-or-later, source only — see [root Licence](../../README.md#licence) and [NOTICE](../../NOTICE.md). [Trademarks](../../NOTICE.md#trademarks) belong to their owners.
