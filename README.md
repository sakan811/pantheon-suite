# Pantheon Suite

A monorepo of 16 mastering and music plugins plus 2 standalone apps named after Greek gods, built with [JUCE](https://juce.com) under AGPL-3.0-or-later.

**Format:** Source-only C++ monorepo (VST3 · AU · Standalone; macOS & Linux; CI runs the tests on Linux — no binaries ship)

## Theme

**Name origin:** *Pantheon* — the temple of all the gods, where each tool takes a Greek figure matching its role (Apollo for tone, Nemesis for sibilance, Hera for glue, Themis for judgment, Orpheus for voice, Olympus where they play together); *Suite* — a connected set of mastering, mixing, and creation tools that chain in sequence and hand off measurements via `pdsp::link`.

```mermaid
flowchart LR
    A["1. Apollo Curve<br/>Corrective EQ"] --> B["2. Iris Prism<br/>Dynamic EQ"]
    B --> C["3. Nemesis Hush<br/>De-esser"]
    C --> D["4. Atlas Span<br/>Multiband Dynamics"]
    D --> E["5. Hera Bond<br/>Glue Compressor"]
    E --> F["6. Dionysus Warmth<br/>Saturation"]
    F --> G["7. Hephaestus Forge<br/>Harmonic Balance"]
    G --> H["8. Castor Pair<br/>Stereo Width & Mono Bass"]
    H --> I["9. Aegis Ceiling<br/>True-Peak Limiter"]
    I --> J["10. Hermes Level<br/>Loudness & Metering"]
    J --> K["11. Themis Verdict<br/>Final Mastering Check"]
```

Alongside the 11-stage mastering chain sit **Hestia Space** (inter-stem spacer), **Harmonia Pitch** (live vocal pitch correction), **Selene Poly** (16-voice synth), **Echo Repeat** (delay), **Aether Hall** (reverb), **Orpheus Pitch Editor**, and **Olympus Studio**.

### Core philosophy

- **One job per god, connected by hand-off.** Mastering tools chain from corrective shaping to final judgment (`pdsp::link` clipboard hand-off from Themis into Apollo, Iris, Hephaestus, Castor, and Aegis).
- **Shared knob & switch rules everywhere.** Drag any knob (vertical or horizontal), double-click for default, or click its readout to type (`250 Hz`, `2.5k`, `-3 dB`, `0.5 s`; `Enter` applies, `Esc` cancels; switches match prefix like `inf`).
- **Analog look, digital brain.** Studio-hardware interface drawn entirely from code by the shared kit ([shared/ui](shared/ui)); no image, font or sound files ship, while [shared/dsp](shared/dsp) shares biquads, FFT analyzer, and `8×` true-peak math.
- **Free, public, source only.** The repository holds the code, not a download, under the AGPL-3.0-or-later (see [NOTICE](NOTICE.md)).

## See it

### Plugins

| Plugin | What it is | Showcase |
|---|---|---|
| [Aegis Ceiling](plugins/aegis/README.md) | True-peak limiter: input gain, dBTP ceiling, release, look-ahead, and `8×` inter-sample peak reading. | [docs/showcase.gif](plugins/aegis/docs/showcase.gif) |
| [Aether Hall](plugins/aether/README.md) | Reverb: room, chamber, hall, and plate with a calibrated decay per band, early reflections, pre-delay, and ducking. | [docs/showcase.gif](plugins/aether/docs/showcase.gif) |
| [Apollo Curve](plugins/apollo/README.md) | 8-band parametric EQ (bell, shelves, notch, `12–48 dB/oct`), stereo/mid/side, minimum or linear phase. | [docs/showcase.gif](plugins/apollo/docs/showcase.gif) |
| [Atlas Span](plugins/atlas/README.md) | 6-band music compressor: stereo, L/R, or M/S per band, solo/delta/gain-match, zero-latency or linear-phase, oversampling. | [docs/showcase.gif](plugins/atlas/docs/showcase.gif) |
| [Castor Pair](plugins/castor/README.md) | Stereo imager: 6-band side width, mid/side level, mono bass, goniometer, and correlation meter. | [docs/showcase.gif](plugins/castor/docs/showcase.gif) |
| [Dionysus Warmth](plugins/dionysus/README.md) | Saturator: tape, tube, transformer, diode, fold, and clip curves, bias, tone, parallel mix, auto gain, up to `8×` OS. | [docs/showcase.gif](plugins/dionysus/docs/showcase.gif) |
| [Echo Repeat](plugins/echo/README.md) | Delay: tempo sync, ping-pong, filters and drive inside the loop, modulation, ducking, and a display of where each echo falls. | [docs/showcase.gif](plugins/echo/docs/showcase.gif) |
| [Harmonia Pitch](plugins/harmonia/README.md) | Natural-sounding live pitch correction for solo vocals. | [docs/showcase.gif](plugins/harmonia/docs/showcase.gif) |
| [Hephaestus Forge](plugins/hephaestus/README.md) | Mastering harmonic forge: fills in upper harmonics and missing bass fundamentals for tonal balance. | [docs/showcase.gif](plugins/hephaestus/docs/showcase.gif) |
| [Hera Bond](plugins/hera/README.md) | Glue compressor: peak/RMS detector, soft knee, auto release/makeup, parallel mix, stereo link, sidechain HPF. | [docs/showcase.gif](plugins/hera/docs/showcase.gif) |
| [Hermes Level](plugins/hermes/README.md) | Gain staging & metering: trim, polarity, mono/L/R/side checks, BS.1770 loudness, `8×` true peak, level-matched A/B. | [docs/showcase.gif](plugins/hermes/docs/showcase.gif) |
| [Hestia Space](plugins/hestia/README.md) | Inter-stem spacer: instances on shared mixes duck conflicting bands for higher-priority stems with depth control and sidechain. | [docs/showcase.gif](plugins/hestia/docs/showcase.gif) |
| [Iris Prism](plugins/iris/README.md) | Dynamic EQ: L/R/M/S bands, clean/saturated mode, delta/gain-match, region solos, and reference matching. | [docs/showcase.gif](plugins/iris/docs/showcase.gif) |
| [Nemesis Hush](plugins/nemesis/README.md) | De-esser: band detector, split-band or wideband, absolute or relative detection, and listen switch. | [docs/showcase.gif](plugins/nemesis/docs/showcase.gif) |
| [Selene Poly](plugins/selene/README.md) | 16-voice City Pop analog-style synth: dual oscillators with sub and FM, plucked and bowed strings by physical model (guitars, basses, violin to double bass), ZDF filter, dual ADSR, LFO, BBD chorus, tape echo. | [docs/showcase.gif](plugins/selene/docs/showcase.gif) |
| [Themis Verdict](plugins/themis/README.md) | Mastering check suite: tonal balance, translation, phase, clipping, loudness, and prioritised Master Plan. | [docs/showcase.gif](plugins/themis/docs/showcase.gif) |

### Standalone Apps

| App | What it is | Showcase |
|---|---|---|
| [Orpheus Pitch Editor](apps/orpheus/README.md) | Offline pitch editor for solo vocals: Viterbi pitch roll, per-note PSOLA resynthesis, 24-bit WAV export, and a 22-tool MCP server that reads a vocal note by note for an agent that cannot hear. | [docs/showcase.gif](apps/orpheus/docs/showcase.gif) |
| [Olympus Studio](apps/olympus/README.md) | Multitrack studio: VST3/AU chains, MIDI keyboards and files, groups and VCAs, layered takes with comping, live automation, punch and loop recording, stem render, and a 117-tool MCP server with which an agent that cannot hear can read, measure, and compare the sound. | [docs/showcase.gif](apps/olympus/docs/showcase.gif) |

### UI colour legend (`Hardware.h`)

Every surface is one of four colours: cream `#FBEBDA` (faceplates), pink `#F8BED7` (header plate, lit switches), mauve `#C092AD` (lit data) and brown `#92745B` (knobs, outlines, screws). Text and thin lines are deeper shades of them, dark enough to read:

| Swatch | Hex | Role | Meaning |
|---|---|---|---|
| 🟣 | `#7D4A86` | `accent` | Target bands, scope traces, corrected pitch curves, active display data |
| 🩷 | `#B0366E` | `highlight` | Digital numeric read-outs, lit switches, playhead, sung pitch traces |
| 🟢 | `#3B7546` | `good` | Passing verdicts, in-tune notes, nominal signal levels, active correction |
| 🟠 | `#A3540C` | `warn` | Caution verdicts, slightly off-pitch notes, hot meters, foot warning strip |
| 🔴 | `#BB2A25` | `bad` | Failing verdicts, `CLIP` / `OUT PEAK` over `0 dB`, active `REC`, out-of-tune notes |
| 🟤 | `#46301F` | `text` | Engraved faceplate labels (`#F1DCC6` / `#FBEBDA` metal, `#FFF8F0` glass), the strongest traces |
| 🟤 | `#7A5C44` | `dim` | Secondary engraved labels, graticule ticks, unlit switches, informational strip notes |
| ⬜ | `#ECD9C8` | `glassGrid` | Recessed glass graticules and reference lines (`#FFF8F0` `glass` background) |

## Try it

### Quick launch

```bash
./scripts/open.sh olympus
./scripts/open.sh olympus path/to/song.olympus

./scripts/open.sh orpheus
./scripts/open.sh orpheus path/to/vocals.wav
```

`scripts/open.sh` builds the `app` target via `scripts/build.sh` if missing and forwards any `.olympus`, `.orpheus`, or audio file argument.

### Your own presets, undo and A/B

- **Your own presets:** in every plugin with factory presets, the preset box ends with **Save current settings as...**, and with **Rename** and **Delete** while one of yours is chosen. They are listed under the factory ones in every session, one file each in `Pantheon/<plugin name>/Presets` of your application data folder (`~/Library/Application Support` on macOS). They keep the same session-wide controls out as the factory presets do, and no listening aid (`DELTA`, `LISTEN`; Hermes, whose presets are ways to listen, keeps its `LISTEN`); a name in use is replaced only after a question, and deleting cannot be undone.
- **Undo and A/B:** every plugin has `UNDO` / `REDO` (`Cmd+Z` / `Shift+Cmd+Z`), one step per drag, preset, paste or measured set, and `A` / `B`, two settings to switch between. A session keeps the active one only.

> [!TIP]
> Shortcuts, fast workflows, and recommended starting moves live under `## Try it` in each plugin/app README.

> [!NOTE]
> Architecture, signal-flow guarantees, and shared kit invariants live in [CLAUDE.md](CLAUDE.md) and each module's `CLAUDE.md`.

> [!IMPORTANT]
> Required setup steps, routing rules, and export invariants are called out per tool before rendering or bouncing.

> [!WARNING]
> Known limits, unverified hardware/listening paths, and heuristic thresholds are documented explicitly in every README.

> [!CAUTION]
> Clipping hazards (`CLIP` / `OUT PEAK > 0 dB`), disk drop-outs, and destructive edge cases are highlighted in red strips and alerts.

## For an agent (MCP)

Every plugin and app has an MCP server, so an AI agent that cannot hear can set it, run audio through it and read what came out.

```bash
scripts/build.sh aegis mcp           # build AegisMcp and run its self-test
scripts/mcp.sh aegis olympus         # print the commands that register the servers
```

- **A plugin's server** has `12` tools: what the plugin is for, its parameters and presets, a render of a file (or of a `.mid` file, for an instrument) with the level before and after, `measure_audio`, `check_stems` and `check_midi`. Settings last until the server ends; `render` writes a file only where it is told to.
- **Anomalies:** `check_stems` finds clipping, clicks, dropouts, hum, dead or inverted channels, copies and more; `check_midi` finds hung, doubled, stray and out-of-key notes and controllers left on. Both say what they looked for and what they did not.
- **Claims:** every answer has an evidence number, and `check_claims` tells the agent whether a sentence is confirmed, contradicted, stale or unsupported. It checks what the agent hands to it: it cannot stop one that does not ask.
- Register only the servers you need: each adds its tools to every request. For a whole song use [Olympus](apps/olympus/README.md), which hosts all the plugins.

How it works: [shared/mcp](shared/mcp/CLAUDE.md).

## Build & develop

Requires `CMake 3.22+`, a `C++20` toolchain, JUCE fetched by [cmake/Juce.cmake](cmake/Juce.cmake), and `ffmpeg` (for `showcase.gif`); `docs/screenshot*.png` and `docs/showcase.gif` are generated by `*Snapshot` / `scripts/showcase.sh` and never edited by hand. On macOS with Command Line Tools, run `export SDKROOT=$(xcrun --sdk macosx --show-sdk-path)` if system headers are not found.

Four root scripts build targets, launch apps, and regenerate `docs/showcase.gif` using `ninja` and `ccache` when installed:

| Script | Usage | What it does |
|---|---|---|
| [`scripts/build.sh`](scripts/build.sh) | `scripts/build.sh [--fast] <name> [targets...]` | Configures `build/` if needed and builds (`check` = DSP tests + UI check by default; `snap`, `app`, `vst3`, `au`, `mcp`). `--fast` builds for this machine only, without link-time optimisation, in the module's own `build-fast/`; the name `suite` builds every module. |
| [`scripts/mcp.sh`](scripts/mcp.sh) | `scripts/mcp.sh [--json] [name...]` | Lists the MCP servers that are built, or prints the command that registers the named ones (see [For an agent](#for-an-agent-mcp)). |
| [`scripts/open.sh`](scripts/open.sh) | `scripts/open.sh <app> [file...]` | Launches a standalone app, building `app` if missing (see [Try it](#try-it)). |
| [`scripts/showcase.sh`](scripts/showcase.sh) | `scripts/showcase.sh <name\|all>` | Captures frames from `<Name>Snapshot` (`HarmoniaDevTool` / `ThemisSmoke` for Harmonia/Themis) and encodes `docs/showcase.gif` via `ffmpeg`. |

```bash
scripts/build.sh aegis               # build and run Aegis DSP tests + UI check
scripts/build.sh --fast suite        # every plugin, app and MCP server, quickly, for this machine
scripts/build.sh olympus snap        # regenerate apps/olympus/docs/screenshot*.png
scripts/showcase.sh orpheus          # regenerate apps/orpheus/docs/showcase.gif (requires ffmpeg)
scripts/showcase.sh all              # regenerate docs/showcase.gif for every plugin and app
```

See [CLAUDE.md](CLAUDE.md) for cross-repo rules; CI runs per plugin and app in [.github/](.github).

## Licence

AGPL-3.0-or-later, source only. See [LICENSE](LICENSE), [NOTICE.md](NOTICE.md), [CONTRIBUTING.md](CONTRIBUTING.md), and [SECURITY.md](SECURITY.md).
