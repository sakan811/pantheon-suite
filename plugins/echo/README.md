# Echo Repeat

Stereo delay with tempo sync, ping-pong, filters and drive inside the loop, modulation, and ducking that keeps the echoes out of the way of the sound.

`VST®3 + AU + Standalone`

![Echo Repeat Showcase](docs/showcase.gif)

*Ping-pong dotted eighths at 112 BPM: the left screen shows where each echo falls and on which side, the right one the echoes of the last 8 seconds.*

## Theme

### Name origin

*Echo* is the nymph who could only give back the last words she had heard; *Repeat* is what a delay does. (CMake targets, namespaces, and plugin codes use the short name "Echo".)

### Core philosophy

- **The time on the panel is the time you get.** An echo lands on its sample: `250 ms` is `250 ms`, with no latency of its own, and the display and the engine read the same function.
- **Your sound stays whole.** **MIX** leaves the dry sound untouched up to `50 %`; only above that does it give way to the echoes.
- **The loop adds nothing of its own.** Filters and drive sit inside the loop and never make it louder, so at `100 %` **FEEDBACK** what is in it is held and does not grow. Sound that keeps coming in still adds up.
- **Not a reverb.** For a space around the sound use [Aether Hall](../aether/README.md).

## See it

| View | What to look at |
|---|---|
| ![Echo Repeat](docs/screenshot.png) | Ping-pong at `1/8 D` and `112 BPM` (`402 ms`), `62 %` feedback: echoes alternate left (up) and right (down), and **DUCK** `9 dB` lets them rise in the gaps. |

### UI colour legend

See [root UI colour legend](../../README.md#ui-colour-legend-hardwareh) for shared `Hardware.h` hex codes.

| Swatch | Hex | UI Element | Meaning |
|---|---|---|---|
| 🟣 | `#7D4A86` | Bars in **WHERE THE ECHOES OF A CLICK FALL** | Each echo: height is its level, up is left, down is right (`colours::accent`) |
| 🩷 | `#B0366E` | **THE ECHOES, LAST 8 S** trace, readouts, lit switches | Level of the echoes over time, and digital readouts (`colours::highlight`) |
| 🟠 | `#A3540C` | Advice strip warning dots | Active warnings (`MIX 0 %`, `FEEDBACK` from `95 %`, **LOW CUT** above **HIGH CUT**) (`colours::warn`) |

## Try it

| Setting | What you see / hear / measure |
|---|---|
| *Vocal Slap* on a voice | One echo at `110 ms`, in the middle, `16 %` mix: closeness without a tail. |
| *Vocal Throw* on a send, send automated on the last word of a line | Quarter notes from side to side, `9 dB` lower while the voice sings. |
| *Dotted Lead* on an eighth-note line | Echoes at `1/8 D` fall between the played notes and fill them. |
| **SYNC** on, change the project's tempo | The echoes follow; a note longer than `4 s` is halved until it fits. |
| *Metal Ring* on a drum loop | `6 ms` at `88 %` feedback rings at about `167 Hz`: a pitch, not an echo. |

> [!TIP]
> **Quick start:** On a send set **MIX** to `100 %`. Make the echo darker (**HIGH CUT**) and thinner (**LOW CUT**) than the sound until it sits behind it, then add **DUCK**.

> [!WARNING]
> **Settings pitfalls:** echoes under `40 ms` are heard as a colour and can cancel in mono; low notes pile up in the repeats without **LOW CUT**; **FEEDBACK** from `95 %` hardly fades and piles up under a continuing sound.

## Reference

### Controls

| Control | Range / Choices | Default | Role |
|---|---|---|---|
| **Sync / Note** | `Off`, `On` / `1/32` to `1/1`, with triplets (`T`) and dotted (`D`) | `Off` / `1/8 D` | The time as a note at the host's tempo (`120 BPM` when the host says none) |
| **Time** | `1.0 ms` to `2.00 s` | `350 ms` | The gap between repeats while **Sync** is off |
| **Offset** | `-50.0` to `+50.0 ms` | `0.0 ms` | The right side later (`+`) or earlier (`-`) than the left; no effect in **Mono** |
| **Mode** | `Stereo`, `Ping-pong`, `Mono` | `Stereo` | Sides apart, sides taking turns, or both in the middle |
| **Feedback** | `0–100 %` | `35 %` | How much of each echo comes back as the next |
| **Low cut / High cut** | `Off` (`20 Hz`) to `2 kHz` / `500 Hz` to `Off` (`20 kHz`) | `120 Hz` / `6.0 kHz` | 12 dB/oct filters inside the loop: every repeat passes them again |
| **Drive** | `0–100 %` | `0 %` | Soft saturation of loud echoes; quiet ones pass unchanged |
| **Mod / Rate** | `0–100 %` (`±4 ms`) / `0.05–8.00 Hz` | `0 %` / `0.50 Hz` | The time sways, a quarter turn apart left and right |
| **Duck** | `0.0–24.0 dB` | `0.0 dB` | Turns the echoes down while the sound plays (`5 ms` down, `250 ms` up) |
| **Width / Mix** | `0–200 %` / `0–100 %` | `100 %` / `30 %` | Stereo width of the echoes; dry whole to `50 %`, then fading to echoes only |
| **Presets / Undo / A-B / Guide** | 8 presets (`Init`, `Vocal Slap`, `Vocal Throw`, `Dotted Lead`, `Wide Doubler`, `Worn Tape`, `Dub Feedback`, `Metal Ring`) · [your own](../../README.md#your-own-presets-undo-and-ab), Undo/Redo, A/B | `Init` / `A` | Complete presets, `Cmd+Z`, `A/B` compare, **GUIDE** |

### Signal flow

```text
in ──┬──────────────────────────────────────────────────────────────────────────────► dry ──┐
     └─► (+) ──► tape L / R ──► read (TIME ± MOD) ──► LOW CUT ──► HIGH CUT ──► DRIVE ──┬──► WIDTH ──► DUCK ──► MIX ──► out
          ▲                                                                           │
          └───────────────── FEEDBACK (own side, or the other in Ping-pong) ◄─────────┘
```

- **What is heard is what goes back:** each echo passes the filters and the drive once more than the one before.
- **A new time** comes in over a `40 ms` crossfade between two read points, so turning **TIME** neither clicks nor bends the pitch.

### Measured

| Check (`EchoTests` @ `48 kHz`, `EchoUiCheck`) | Result |
|---|---|
| Echoes of a click, `250 ms`, `50 %` feedback | On the sample at `250 / 500 / 750 ms`, at **1.0 / 0.5 / 0.25** |
| Ping-pong, `60 %` | Left, right, left at **1.00 / 0.60 / 0.36**, nothing on the other side |
| Filters in the loop, per trip | **HIGH CUT** `2 kHz`: **-25.7 dB** at `8 kHz`; **LOW CUT** `400 Hz`: **-24.1 dB** at `100 Hz` |
| `100 %` feedback, a `37 ms` burst of noise held for 30 s | Peak **0.56** from a burst at `0.50`: it holds and does not grow |
| **DRIVE** `100 %` | `-60 dBFS` unchanged; `-6 dBFS` comes back **4.9 dB** softer |
| **DUCK** `12 dB` | **12.0 dB** down while the sound plays, **0.04 dB** left `1.4 s` after it stops |
| Turning **TIME** while playing | Largest step between samples **0.0131**, the same as without turning it |
| Tail reported to the host | `500 ms` at `50 %` feedback: **5.48 s** (until `-60 dB`, at most a minute) |
| Block invariance & NaN/Inf | The same samples in blocks of any size; NaN/Inf treated as silence |

### Limits

- **Not a reverb and not a tape:** repeats only, and changing **TIME** fades to the new time where a tape would bend the pitch.
- **Short times:** under `40 ms` an echo is a colour or a doubling. The copies cancel some frequencies when the mix is heard in mono.
- **High feedback:** at `95 %` the echoes last about 135 repeats (`47 s` at `350 ms`), and under a sound that goes on they pile up: a held tone in step with **TIME** at `100 %` adds its own level at every repeat unless **DRIVE** or the cuts take it down. The host is told of a tail of at most a minute.
- **Low end:** without **LOW CUT** the bass piles up in the repeats.
- **Tempo:** a synced note longer than `4 s` is halved until it fits; a host that says no tempo gives `120 BPM`.
- **Ping-pong is mono in:** left and right are summed before they take turns.
- **Listening:** one person found it fine by ear on a voice, a guitar and a saxophone, with one preset each.
- **Platform verification:** it builds on Linux and macOS, and its VST3 passes the host check on macOS, where its AU passes `auval`. See [CI & platform status](../../docs/conventions.md#licence-and-ci-in-detail).

## Build & develop

See [root Build & develop](../../README.md#build--develop) for shared prerequisites and image-generation rules, and [CLAUDE.md](CLAUDE.md) for invariants.

```bash
# Recommended from repository root:
scripts/build.sh echo                 # configure, build & run EchoTests + EchoUiCheck
scripts/build.sh echo mcp             # EchoMcp, the MCP server for an agent, and its self-test
scripts/showcase.sh echo              # regenerate docs/showcase.gif

# Manual CMake from plugins/echo/:
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Echo_VST3 Echo_AU Echo_Standalone -j 10   # add -DECHO_INSTALL_AFTER_BUILD=ON to install (macOS)

cmake --build build --target EchoTests && ./build/EchoTests_artefacts/Release/EchoTests
cmake --build build --target EchoUiCheck && ./build/EchoUiCheck_artefacts/Release/EchoUiCheck
cmake --build build --target EchoSnapshot && ./build/EchoSnapshot_artefacts/Release/EchoSnapshot docs/screenshot.png
```

## Licence

AGPL-3.0-or-later, source only — see [root Licence](../../README.md#licence) and [NOTICE](../../NOTICE.md). [Trademarks](../../NOTICE.md#trademarks) belong to their owners.
