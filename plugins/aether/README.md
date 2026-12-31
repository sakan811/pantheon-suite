# Aether Hall

Algorithmic reverb with four spaces, a decay time that is measured rather than named, separate bass and treble decay, early reflections, pre-delay, and ducking.

`VST®3 + AU + Standalone`

![Aether Hall Showcase](docs/showcase.gif)

*A hall answering a repeated hit: the left screen draws how bass, middle and treble die away, the right one the reverb of the last 8 seconds.*

## Theme

### Name origin

*Aether* is the bright upper air the gods breathe; *Hall* is the space a dry sound is put in. (CMake targets, namespaces, and plugin codes use the short name "Aether".)

### Core philosophy

- **DECAY is a time, not a knob position.** At `2 s` the middle of the sound is `60 dB` down after two seconds, in every type and from the smallest to the largest **SIZE**; **LOW X** and **HIGH X** say how much longer or shorter the bass and treble ring.
- **The level stays put.** A longer decay does not make the reverb louder, so settings can be compared.
- **Your sound stays whole.** **MIX** leaves the dry sound untouched up to `50 %`; only above that does it give way to the reverb.
- **No recording of a real place.** It is an algorithm. For repeats use [Echo Repeat](../echo/README.md).

## See it

| View | What to look at |
|---|---|
| ![Aether Hall](docs/screenshot.png) | A hall at `2.40 s`: bass rings `3.12 s` (**LOW X** `1.30`), treble `1.08 s` (**HIGH X** `0.45`), the brown bars are the early reflections, and the tail falls between hits. |

### UI colour legend

See [root UI colour legend](../../README.md#ui-colour-legend-hardwareh) for shared `Hardware.h` hex codes.

| Swatch | Hex | UI Element | Meaning |
|---|---|---|---|
| 🟣 | `#7D4A86` | **MIDDLE** line in **HOW A CLICK DIES AWAY** | Decay between `250 Hz` and `4 kHz` (`colours::accent`) |
| 🩷 | `#B0366E` | **THE REVERB, LAST 8 S** trace, readouts, lit switches | Level of the reverb over time, and digital readouts (`colours::highlight`) |
| 🟠 | `#A3540C` | **BASS** line, advice strip warning dots | Decay under `250 Hz`, and active warnings (`MIX 0 %`, bass left in the reverb) (`colours::warn`) |

## Try it

| Setting | What you see / hear / measure |
|---|---|
| *Vocal Plate* on a send | Dense and bright, `35 ms` behind the voice, `4 dB` lower while it sings. |
| *Drum Room* on a drum bus, **EARLY** up and down | `0.5 s` of room; more **EARLY** brings the walls closer. |
| **HIGH X** from `0.50` to `1.00` | The dark brown **TREBLE** line meets the mauve one: the tail turns from soft to glassy. |
| *Mix Glue Room* on a send every track feeds a little | Heard when you mute it: the tracks seem to stand in one room. |
| *Endless Pad* on a held note | `12 s` of moving wash. |

> [!TIP]
> **Quick start:** One reverb on a send at **MIX** `100 %` for the whole song. Set **DECAY** so the tail is gone before the next phrase, **LOW CUT** to `150–300 Hz`, and **PRE-DELAY** to `20–40 ms` for a voice.

> [!WARNING]
> **Settings pitfalls:** bass left in the reverb turns the low end to mud; a decay from `5 s` covers the gaps between chords; a pre-delay from `100 ms` is heard as an echo.

## Reference

### Controls

| Control | Range / Choices | Default | Role |
|---|---|---|---|
| **Type** | `Room`, `Chamber`, `Hall`, `Plate` | `Hall` | How far apart the reflections are and how they start; a plate has no early ones |
| **Pre-delay** | `0.0–250 ms` | `20.0 ms` | Silence between the sound and its reverb |
| **Size** | `0–100 %` | `50 %` | Every distance, from `x0.4` to `x1.6`; the decay time stays |
| **Decay** | `0.10–20.0 s` | `2.00 s` | Time to `-60 dB` between `250 Hz` and `4 kHz` |
| **Low x / High x** | `x0.25–x2.00` / `x0.10–x1.00` | `x1.00` / `x0.50` | Decay under `250 Hz` and above `4 kHz`, as a multiple of **Decay** |
| **Early** | `0–100 %` | `50 %` | Level of the first reflections |
| **Mod** | `0–100 %` (`±0.6 ms`) | `30 %` | Slow movement in the tail: smoother and less metallic |
| **Low cut / High cut** | `Off` (`20 Hz`) to `1 kHz` / `1 kHz` to `Off` (`20 kHz`) | `150 Hz` / `12.0 kHz` | 12 dB/oct filters on the reverb only |
| **Duck** | `0.0–24.0 dB` | `0.0 dB` | Turns the reverb down while the sound plays (`5 ms` down, `250 ms` up) |
| **Width / Mix** | `0–200 %` / `0–100 %` | `100 %` / `25 %` | Stereo width of the reverb; dry whole to `50 %`, then fading to reverb only |
| **Presets / Undo / A-B / Guide** | 8 presets (`Init`, `Vocal Plate`, `Drum Room`, `Snare Plate`, `String Hall`, `Mix Glue Room`, `Endless Pad`, `Spoken Space`) · [your own](../../README.md#your-own-presets-undo-and-ab), Undo/Redo, A/B | `Init` / `A` | Complete presets, `Cmd+Z`, `A/B` compare, **GUIDE** |

### Signal flow

```text
in ──┬────────────────────────────────────────────────────────────────────────────────────► dry ──┐
     └─► PRE-DELAY ──┬─► 9 early reflections a side ──────────────┐                                │
                     └─► 4 all-passes ──► 16 delay lines ──► tail ─┴─► LOW / HIGH CUT ──► WIDTH ──► DUCK ──► MIX ──► out
                                           ▲          │
                                           └─ matrix ◄─ loss per line and band (DECAY, LOW X, HIGH X)
```

- **The decay:** each of the 16 lines loses exactly what its own length asks for, per band, so all of them are `60 dB` down after the same time. The matrix between them moves energy and neither adds nor removes any.

### Measured

| Check (`AetherTests` @ `48 kHz`, `AetherUiCheck`) | Result |
|---|---|
| **DECAY** `0.5 / 2 / 6 s` in all four types, at `1 kHz` | Within **3.3 %** of the time set; at **SIZE** `0` and `100 %` (`2 s`) within **1.5 %** |
| **LOW X** `1.5`, **HIGH X** `0.4` at `2 s` | **2.79 s** at `60 Hz`, **1.92 s** at `1 kHz`, **0.92 s** at `12 kHz` |
| Level of the reverb against the sound (pink-balanced noise) | **-1.0 to -0.6 dB**, whatever the type and decay |
| Time until the tail is dense | Room **35 ms**, chamber **65 ms**, hall **120 ms**, plate **40 ms**; correlation of the sides at most **0.02** |
| **MOD** and the treble, `2 s` at `10 kHz` | **2.00 s** at `0 %`, **1.76 s** at `100 %` |
| **PRE-DELAY** `50 ms`, hall | First reflection at **55.5 ms** |
| Cuts | **LOW CUT** `300 Hz`: **-24.1 dB** at `75 Hz`; **HIGH CUT** `5 kHz`: **-25.8 dB** at `15 kHz` |
| **DECAY** thrown from `0.1` to `20 s` under a bass note, **LOW X** `2.00` | No burst: the loop's gains stay under 1 on the way |
| **DUCK** `9 dB` | **9.0 dB** down while the sound plays, **0.02 dB** left after it stops |
| The longest decay (`20 s`, **LOW X** `2.00`) | Dies away: **57 dB** down after `25 s` |
| Block invariance & NaN/Inf | The same samples in blocks of any size; NaN/Inf treated as silence |

### Limits

- **An algorithm, not a place:** it uses no recording of a real room, and it cannot take away a room that is already in a recording.
- **MOD costs treble:** at `100 %` the top rings about an eighth shorter than **HIGH X** says.
- **HIGH X is gentle:** the change from **DECAY** to the treble's decay is a slope around `4 kHz`, not a step.
- **A plate has no early reflections**, so **EARLY** does nothing there.
- **SIZE** while playing slides the pitch of the tail for a moment.
- **Listening:** one person found it fine by ear on a voice, a guitar and drums with bass, with one preset each.
- **Platform verification:** it builds on Linux and macOS, and its VST3 passes the host check on macOS, where its AU passes `auval`. See [CI & platform status](../../docs/conventions.md#licence-and-ci-in-detail).

## Build & develop

See [root Build & develop](../../README.md#build--develop) for shared prerequisites and image-generation rules, and [CLAUDE.md](CLAUDE.md) for invariants.

```bash
# Recommended from repository root:
scripts/build.sh aether                 # configure, build & run AetherTests + AetherUiCheck
scripts/build.sh aether mcp             # AetherMcp, the MCP server for an agent, and its self-test
scripts/showcase.sh aether              # regenerate docs/showcase.gif

# Manual CMake from plugins/aether/:
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Aether_VST3 Aether_AU Aether_Standalone -j 10   # add -DAETHER_INSTALL_AFTER_BUILD=ON to install (macOS)

cmake --build build --target AetherTests && ./build/AetherTests_artefacts/Release/AetherTests
cmake --build build --target AetherUiCheck && ./build/AetherUiCheck_artefacts/Release/AetherUiCheck
cmake --build build --target AetherSnapshot && ./build/AetherSnapshot_artefacts/Release/AetherSnapshot docs/screenshot.png
```

## Licence

AGPL-3.0-or-later, source only — see [root Licence](../../README.md#licence) and [NOTICE](../../NOTICE.md). [Trademarks](../../NOTICE.md#trademarks) belong to their owners.
