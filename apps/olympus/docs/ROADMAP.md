# Olympus roadmap: what is left

What Olympus is today is in [../README.md](../README.md) and what it must keep true is in [../CLAUDE.md](../CLAUDE.md). This file owns only **what is not done yet, and the rules every next piece of work follows**. Phases P0 to P9 of the earlier plan (time, engine, stretch, regions, mixer, export, MIDI, the agent layer, templates and import) have shipped and are described in the README's `### Controls & capabilities`; where each design came from is in the README's `## Credits and design lineage`. A row leaves this file when a test pins it and the README says it.

## 1. Purpose

[Ardour](https://ardour.org), a mature open-source studio (GPL-2.0-or-later; the *reference* below), is the model for the foundations Olympus adopts. Olympus adopts **the ideas and, where the licence gate below allows, the code**, and then goes where the reference does not: every capability is built to be **driven, inspected, explained and undone by an agent** through the MCP server.

## 2. Rules for every piece of work

1. **Licence gate, per file, before a line is copied.** Ardour is GPL-2.0-or-later; Pantheon is AGPL-3.0-or-later. A file may be copied only if its own header grants "or any later version". Folders with their own `COPYING` are checked on their own terms, never inherited. Anything the gate cannot clear is **re-implemented from the idea** (an algorithm is not copyrightable), written fresh and not by transcription.
2. **A copied file keeps its original header and copyright lines** and gets the repo's SPDX line added; [NOTICE.md](../../../NOTICE.md) gets an entry **in the same commit** as the first copied file, and the root `CLAUDE.md` rule "every file says Pantheon authors" gets a one-line exception for such files in the same commit.
3. **Ardour is named, for credit, in this file, in the README's credits section, in [NOTICE.md](../../../NOTICE.md) and in the header of every file copied from it; nowhere else.** No UI text, MCP description, test string or source comment names it or any other product (describe the behaviour). `<ref>` is a local checkout at `third_party/ardour-reference` (git-ignored, read-only).
4. **`<ref>` is data, never run.** Do not run its build script, packaging scripts, tools or tests. Read it; copy files through the gate.
5. **`shared/` stays plugin-free.** Anything two apps or plugins could use goes to `shared/dsp` through the skill `shared-change`; app-specific session code stays in `apps/olympus/Source/`.
6. **Real-time rules from [../CLAUDE.md](../CLAUDE.md) hold for every new audio-thread path:** no allocation, no lock, no I/O, non-finite samples replaced by `0`, and a test that the callback does not allocate or block.
7. **One branch per piece of work** from an up-to-date `main`; `m-olympus` runs `check diff` and the orchestrator re-runs `scripts/build.sh olympus tests check` before anything is called done. What only a person can hear is said so in the commit.
8. **Every number in a README claim is backed by a test.** A "measured" line is written after the test passes.

## 3. The agent-native contract

Olympus embeds no script language: its scripting surface is **the MCP server**, and each new capability must meet this table.

| Property | What it means for a new capability |
|---|---|
| **Addressable** | Every object has a stable id an agent can name. No "the selected one". |
| **Readable** | `describe()` returns it as JSON with units written out (`"samples"`, `"beats"`, `"dB"`). |
| **Settable by name** | Settings go through tools that take names and values and read back what was applied. |
| **Explained failure** | A refusal says *why* and *what would work*, as structured fields (`why`, `fix`). |
| **Dry-run** | A tool that changes much takes `dry_run: true` and returns the diff without touching the session. |
| **One undo step** | A tool call is one undo step, or one group the agent can name. |
| **Batched** | `batch` applies a list of calls as one transaction: all or nothing. |
| **Journalled** | Every change appends to a session journal that can replay a session. |
| **Verified by rendering** | A change that affects audio can be checked offline with `render_stems` and `analyze_audio`. |
| **Discoverable** | `get_capabilities` lists what this build can do and its limits, from the same constants the tools use. |

## 4. What is left

### Engine (audio thread: highest risk, the orchestrator reads the code itself)

- **Read-ahead disk ring.** Clips are decoded whole into memory, so a ring guards against nothing today. It returns only if clips are ever streamed from disk; with it, a slow-disk fake test (reader stalls for `2 s`, playback keeps going, the lost-sample count is reported).
- **Deferred deletion** of objects the audio thread has seen.
- **Parallel tracks on a device.** The path exists, is off by default and is byte-identical to serial ([91]); no speed-up is claimed until it is measured on a real device. Rendering stays serial.
- **Latency compensation per path** (sends, buses, sidechains) rather than per route, with an extended block-by-block alignment check.
- **Transport:** loop wraps and the end of the audio are not ramped; a click-free locate while rolling over every route if a second route (MIDI transport control, live MCP playback) is ever added.

### Time-stretch and pitch

- A person's listening on real material; rendering off the message thread (a long clip makes the server and the window wait); a window control; real-time stretch, only once the engine stats say it holds.

### Export

- A sample rate other than the session's; stems in the same call as `export_mix`; named export profiles stored in a file; a person's look at the loudness meter on the Mac.

### MIDI

- Channel pressure and other controller kinds beyond control changes and pitch bends; several controllers shown at once in the piano roll; the tools' selection spec in the piano roll; a step sequencer in the window.

### Agent layer (never finishes)

- A tool-by-tool pass so each refusal's `fix` is written for that refusal (the generic one names the arguments).
- A journal that also records the window's edits (it records only what the server is asked).

### Interchange

- More foreign formats, and plugins and other automation from a foreign session (DAWproject and REAPER are read; the DAWproject reader is checked only against files built in its shape).

### Window controls missing for shipped tools

Playlists, ripple, region effects, scenes, solo-isolate and solo-safe, insert points, mute points, stereo width, stretch, and parallel tracks are MCP-only. So are deleting an automation lane, a marker's lock to beats, copying a plugin chain, strip silence, conforming a clip to the tempo, strumming, and duplicating a MIDI clip.

### Not adopted, on purpose

An embedded scripting language (the MCP server is the surface), hardware control-surface drivers, the GTK interface and canvas (the UI is JUCE and `shared/ui`), the audio and plugin backends (JUCE owns them), video and timecode sync (revisit if a user needs it).

## 5. What a finish line looks like

1. The tools meet §3; each has a refusal test.
2. `scripts/build.sh olympus tests check` passes, run by the orchestrator; `OLYMPUS_PLUGIN_DIR=... scripts/build.sh olympus tests` run by hand if `Catalog.h` was touched.
3. README `### Controls & capabilities` and `### Measured` are updated from test output; `### Limits` loses what is done and keeps what a person has still not listened to.
4. Screenshots regenerated and looked at if the window changed.
5. NOTICE.md and file headers are in order for every copied file; `repo-license` reports clean.
6. `m-olympus check diff` has no finding left open; the commit says what was **not** tried on real hardware.
