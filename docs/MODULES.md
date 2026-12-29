# Module map: the bigger picture

One page for an agent that needs to know what exists and how it fits before opening one module. Roles are the first sentence of the root README's tables (edit them there; `scripts/facts.sh repo` checks that this page lists every module and repeats each role word for word). Then go down: the module's `CLAUDE.md` (index, short) → its `docs/` file (full text) → `Source/`.

## How the modules connect

- **Mixing chain (column Mix):** eight inserts on a track in that order, whatever its source (a recording, an audio file, any instrument plugin; `Selene Poly` is the suite's own), and two effects on sends; the order is in [README.md](../README.md#mix-and-master-with-the-suite), how to set each in the `olympus-mix-master` skill.
- **Mastering chain (column Stage):** nine stages in that order, then two plugins that only check; the order and when to use each are in [README.md](../README.md#mix-and-master-with-the-suite).
- **Hand-off text:** Themis writes a `pdsp::link` clipboard text; Apollo, Iris, Hephaestus, Atlas, Aegis and Castor read it (details in [shared/dsp/CLAUDE.md](../shared/dsp/CLAUDE.md)).
- **Hestia instances** read each other through a bus inside the plugin binary, so a track rendered alone would hear no neighbours (why Olympus renders all tracks together).
- **Olympus (app) hosts plugins at run time only** and links none of their code; Orpheus (app) shares no code with Harmonia's real-time pitch tracking.
- **Shared code:** [shared/ui](../shared/ui/CLAUDE.md) (interface kit), [shared/dsp](../shared/dsp/CLAUDE.md) (DSP), [shared/mcp](../shared/mcp/CLAUDE.md) (the MCP servers and their anomaly checks). Dependencies point one way: modules → shared, never module → module.
- **What is left to do:** [TODO.md](TODO.md). **CI coverage:** [conventions.md](conventions.md#licence-and-ci-in-detail). **Agents and chains:** [agents.md](agents.md).

## Modules

| Module | Kind | Mix | Stage | Role | Read first | Full text |
|---|---|---|---|---|---|---|
| [Aegis Ceiling](../plugins/aegis/README.md) | plugin | - | 9 | True-peak limiter: input gain, dBTP ceiling, release, look-ahead, and `8×` inter-sample peak reading | [CLAUDE.md](../plugins/aegis/CLAUDE.md) | [RULES.md](../plugins/aegis/docs/RULES.md) |
| [Aether Hall](../plugins/aether/README.md) | plugin | send | - | Reverb: room, chamber, hall, and plate with a calibrated decay per band, early reflections, pre-delay, and ducking | [CLAUDE.md](../plugins/aether/CLAUDE.md) | [RULES.md](../plugins/aether/docs/RULES.md) |
| [Apollo Curve](../plugins/apollo/README.md) | plugin | 3 | 1 | 8-band parametric EQ (bell, shelves, notch, `12–48 dB/oct`), stereo/mid/side, minimum or linear phase | [CLAUDE.md](../plugins/apollo/CLAUDE.md) | [RULES.md](../plugins/apollo/docs/RULES.md) |
| [Atlas Span](../plugins/atlas/README.md) | plugin | - | 4 | 6-band music compressor: stereo, L/R, or M/S per band, solo/delta/gain-match, zero-latency or linear-phase, oversampling | [CLAUDE.md](../plugins/atlas/CLAUDE.md) | [RULES.md](../plugins/atlas/docs/RULES.md) |
| [Castor Pair](../plugins/castor/README.md) | plugin | - | 8 | Stereo imager: 6-band side width, mid/side level, mono bass, goniometer, and correlation meter | [CLAUDE.md](../plugins/castor/CLAUDE.md) | [RULES.md](../plugins/castor/docs/RULES.md) |
| [Dionysus Warmth](../plugins/dionysus/README.md) | plugin | 7 | 6 | Saturator: tape, tube, transformer, diode, fold, and clip curves, bias, tone, parallel mix, auto gain, up to `8×` OS | [CLAUDE.md](../plugins/dionysus/CLAUDE.md) | [RULES.md](../plugins/dionysus/docs/RULES.md) |
| [Echo Repeat](../plugins/echo/README.md) | plugin | send | - | Delay: tempo sync, ping-pong, filters and drive inside the loop, modulation, ducking, and a display of where each echo falls | [CLAUDE.md](../plugins/echo/CLAUDE.md) | [RULES.md](../plugins/echo/docs/RULES.md) |
| [Harmonia Pitch](../plugins/harmonia/README.md) | plugin | 1 | - | Natural-sounding live pitch correction for solo vocals | [CLAUDE.md](../plugins/harmonia/CLAUDE.md) | [RULES.md](../plugins/harmonia/docs/RULES.md) |
| [Hephaestus Forge](../plugins/hephaestus/README.md) | plugin | - | 7 | Mastering harmonic forge: fills in upper harmonics and missing bass fundamentals for tonal balance | [CLAUDE.md](../plugins/hephaestus/CLAUDE.md) | [RULES.md](../plugins/hephaestus/docs/RULES.md) |
| [Hera Bond](../plugins/hera/README.md) | plugin | 6 | 5 | Glue compressor: peak/RMS detector, soft knee, auto release/makeup, parallel mix, stereo link, sidechain HPF | [CLAUDE.md](../plugins/hera/CLAUDE.md) | [RULES.md](../plugins/hera/docs/RULES.md) |
| [Hermes Level](../plugins/hermes/README.md) | plugin | 2 | check | Gain staging & metering: trim, polarity, mono/L/R/side checks, BS.1770 loudness, `8×` true peak, level-matched A/B | [CLAUDE.md](../plugins/hermes/CLAUDE.md) | [RULES.md](../plugins/hermes/docs/RULES.md) |
| [Hestia Space](../plugins/hestia/README.md) | plugin | 8 | - | Inter-stem spacer: instances on shared mixes duck conflicting bands for higher-priority stems with depth control and sidechain | [CLAUDE.md](../plugins/hestia/CLAUDE.md) | [RULES.md](../plugins/hestia/docs/RULES.md) |
| [Iris Prism](../plugins/iris/README.md) | plugin | 4 | 2 | Dynamic EQ: L/R/M/S bands, clean/saturated mode, delta/gain-match, region solos, and reference matching | [CLAUDE.md](../plugins/iris/CLAUDE.md) | [RULES.md](../plugins/iris/docs/RULES.md) |
| [Nemesis Hush](../plugins/nemesis/README.md) | plugin | 5 | 3 | De-esser: band detector, split-band or wideband, absolute or relative detection, and listen switch | [CLAUDE.md](../plugins/nemesis/CLAUDE.md) | [RULES.md](../plugins/nemesis/docs/RULES.md) |
| [Olympus Studio](../apps/olympus/README.md) | app | - | - | Multitrack studio: VST3/AU chains, MIDI keyboards and files, groups and VCAs, layered takes with comping, live automation, punch and loop recording, stem render, and a 120-tool MCP server with which an agent that cannot hear can read, measure, and compare the sound | [CLAUDE.md](../apps/olympus/CLAUDE.md) | [INVARIANTS.md](../apps/olympus/docs/INVARIANTS.md), [RULES.md](../apps/olympus/docs/RULES.md), [LIMITS.md](../apps/olympus/docs/LIMITS.md) |
| [Orpheus Pitch Editor](../apps/orpheus/README.md) | app | - | - | Offline pitch editor for solo vocals: Viterbi pitch roll, per-note PSOLA resynthesis, 24-bit WAV export, and a 22-tool MCP server that reads a vocal note by note for an agent that cannot hear | [CLAUDE.md](../apps/orpheus/CLAUDE.md) | [RULES.md](../apps/orpheus/docs/RULES.md) |
| [Selene Poly](../plugins/selene/README.md) | plugin | source | - | 16-voice City Pop analog-style synth: dual oscillators with sub and FM, plucked and bowed strings by physical model (guitars, basses, violin to double bass), ZDF filter, dual ADSR, LFO, BBD chorus, tape echo | [CLAUDE.md](../plugins/selene/CLAUDE.md) | all in CLAUDE.md |
| [Themis Verdict](../plugins/themis/README.md) | plugin | - | check | Mastering check suite: tonal balance, translation, phase, clipping, loudness, and prioritised Master Plan | [CLAUDE.md](../plugins/themis/CLAUDE.md) | [ARCHITECTURE.md](../plugins/themis/docs/ARCHITECTURE.md) |

## Which file answers which question

- What does it do, what was measured: the module's `README.md`.
- What must stay true, where code lives: its `CLAUDE.md` (index of rules; search the title in the full-text file before editing).
- What is left to fix, build or check by hand: [TODO.md](TODO.md) (`scripts/todo.py <module>`); what a module does not do by choice: Limits in its README, and Olympus' [LIMITS.md](../apps/olympus/docs/LIMITS.md).
- Which file does what: `scripts/map.sh <name>`; where something is defined: `scripts/map.sh find <name>`.
- Counts, names, who owns a changed file: `scripts/facts.sh` (`repo`, `suite`, `module <name>`, `route`).
