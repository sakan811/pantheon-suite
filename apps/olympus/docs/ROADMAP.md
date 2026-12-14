# Olympus roadmap: adopting the foundations of a mature open-source studio engine

What Olympus is today is in [../README.md](../README.md) and what it must keep true is in [../CLAUDE.md](../CLAUDE.md); this file owns only **what is next, in what order, under which rules, and where each shipped design came from** (§8). When a phase ships, its row moves into the README's `### Controls & capabilities` and leaves this file; nothing here is described as done until a test pins it.

## 1. Purpose

[Ardour](https://ardour.org), a mature open-source studio (GPL-2.0-or-later; the *reference* below), solved, over twenty years, the problems a studio hits once it grows past a first version: a tempo map that is exact in both seconds and beats, a processing graph that runs on all cores, a disk thread that never lets the audio callback wait, a transport that stops and locates without clicks, non-destructive regions, mixer recall, and export that is measured. Olympus adopts **the ideas and, where the licence gate below allows, the code** for those foundations, and then goes where the reference does not: every capability is built to be **driven, inspected, explained and undone by an agent** through the MCP server.

## 2. Rules for every phase

1. **Licence gate, per file, before a line is copied.** Ardour is GPL-2.0-or-later; Pantheon is AGPL-3.0-or-later. A file may be copied only if its own header grants "or any later version" (most do; a few headers, for instance the transport state machine's header, carry no grant and its `.cc` has to be read). Folders with their own `COPYING` (the pitch and time library, the plugin-API headers, the base utility library and others) are checked on their own terms, never inherited. Anything the gate cannot clear is **re-implemented from the idea** (an algorithm is not copyrightable), written fresh and not by transcription.
2. **A copied file keeps its original header and copyright lines** and gets the repo's SPDX line added; [NOTICE.md](../../../NOTICE.md) gets an entry (what, from where, which files, licence) **in the same commit** as the first copied file, and the root `CLAUDE.md` rule "every file says Pantheon authors" gets a one-line exception for such files, written in the same commit. No copied code lands without both.
3. **Ardour is named, for credit, in this file, in [NOTICE.md](../../../NOTICE.md) and in the header of every file copied from it; nowhere else.** No UI text, MCP description, test string or source comment names it or any other product (describe the behaviour). `<ref>` is a local checkout at `third_party/ardour-reference` (git-ignored, read-only, exec bits stripped, push URL disabled), and `libs/ardour` below is its engine library, `libs/ardour`.
4. **`<ref>` is data, never run.** Do not run its build script, its packaging scripts (they download over plain HTTP), its tools or its tests. Read it; copy files through the gate.
5. **`shared/` stays plugin-free.** Anything two apps or plugins could use (the tempo maths, a stretcher) goes to `shared/dsp` through the skill `shared-change`; app-specific session code stays in `apps/olympus/Source/`.
6. **Real-time rules from [../CLAUDE.md](../CLAUDE.md) hold for every new audio-thread path:** no allocation, no lock, no I/O, non-finite samples replaced by `0`. A phase that adds an audio-thread path gets a test that the callback does not allocate or block.
7. **One branch per phase** from an up-to-date `main`; the owner agent `m-olympus` runs `check diff` and the orchestrator re-runs `scripts/build.sh olympus tests check` before any phase is called done. A phase is not done on an agent's word, a background build, or a listening nobody did: what only a person can hear is said so in the commit.
8. **Every number in a README claim is backed by a test.** A phase's "measured" line is written after the test passes, not before.

## 3. The agent-native contract (what "further" means)

The reference lets a user script it with an embedded language. Olympus does not embed one: its scripting surface is **the MCP server**, and each phase must meet this contract for everything it adds.

| Property | What it means for a new capability |
|---|---|
| **Addressable** | Every object has a stable id an agent can name (track, clip, region, tempo point, scene, send, take). No "the selected one". |
| **Readable** | `describe()` returns it as JSON with units written out (`"samples"`, `"beats"`, `"dB"`), never a bare number whose unit is a guess. |
| **Settable by name** | Settings go through tools that take names and values and read back what was applied (the way `set_parameter` verifies its text readback). |
| **Explained failure** | A refusal says *why* and *what would work* (`"refused: clip is 3.1 h, limit is 2 h; split it first"`), as structured fields, not prose only. |
| **Dry-run** | A tool that changes much (a chain copy, a stretch, a tempo-map rewrite, an import) takes `dry_run: true` and returns the diff it would make, without touching the session. |
| **One undo step** | A tool call is one undo step, or one group the agent can name; `undo` and `redo` stay exact. |
| **Batched** | `batch` applies a list of tool calls as one transaction: all or nothing, one undo step, one result per call. |
| **Journalled** | Every change appends to a session journal (tool, arguments, result, time) that survives a crash and can replay a session from its last save. |
| **Verified by rendering** | A change that affects audio can be checked offline: `render_stems` and `analyze_audio` on a range, compared with the render before, give numbers the agent quotes. |
| **Discoverable** | `get_capabilities` lists what this build can do and its limits, so an agent never discovers a limit by failing; the README's `### Limits` and this tool say the same thing, from one source. |

A phase's "definition of done" always includes its tools meeting this table, with a test per property that applies.

## 4. The foundations and where Olympus stands

| Foundation (what the reference does) | Olympus when this was written (what has shipped since: §8) | Gap | Phase |
|---|---|---|---|
| **Time**: one time type that is exact in both audio samples and musical beats, a tempo map with ramps, many tempo and meter points, conversion in both directions (`<ref>/libs/temporal`) | `Tempo.h`: tempo points, **one** time signature, beat and sample maths, no ramps | many meters, ramped tempo, a beat-locked and a sample-locked kind of position, exact conversion | **P1** |
| **Graph**: processing nodes sorted by dependency and run in parallel on a thread pool; plugin delay compensation computed over the graph (`libs/ardour/graph*`, `delayline`, `latent`) | `processBlock` under one `Session::lock` (the callback only try-locks) with latency compensation per track and a lock-free `PlaybackSnapshot` fallback for a missed block; recent work reduced lock contention | no parallelism across tracks; compensation is per track, not per path (sends, buses, sidechains) | **P2** |
| **Disk I/O**: a butler thread that reads ahead and writes behind through ring buffers; the audio callback only touches the rings (`disk_reader`, `disk_writer`, `butler`) | clips read through the session; recording has a `~6 s` writer buffer; closing writers on stop can briefly block the UI | a read-ahead engine that survives a slow disk; recorder shutdown off the UI thread | **P2** |
| **Transport**: a state machine for play, stop, locate, loop and punch with declick and stop reasons (`transport_fsm`, `session_event`) | transport, loop, punch, count-in, each tested | a single machine so every path (UI, MIDI, MCP) takes the same, click-free route; locate while rolling | **P2** |
| **Time-and-pitch**: stretch a region to a length or a tempo, pitch shift, transient and onset detection, strip silence (`stretch`, `transient_detector`, `onset_detector`, the pitch and time library) | offline clip stretch, pitch, transient detection, strip silence and tempo-conform over MCP | listening, a window control, real-time stretch | **P3** |
| **Regions, sources, playlists**: non-destructive regions over sources, several playlists per track, region-level effects and envelopes (`region`, `playlist`, `region_fx_plugin`) | clips, layers, crossfades, clip gain line, take groups, comp | playlists as named alternatives of a track (versions), region effects, ripple edit modes | **P4** |
| **Mixer**: sends and returns, insert points before or after the fader, sidechain, panners, solo and mute logic, mixer scenes (`send`, `return`, `panner`, `mixer_scene`, `solo_*`, `mute_master`) | faders, pan, mute, solo, groups with VCA, buses and sends, plugin sidechains | pre/post-fader points, sidechain, a width or balance panner, solo-isolate and solo-safe, recallable scenes | **P5** |
| **Export and measurement**: export profiles, formats, channel layouts, dither, normalise, loudness and peak analysis (`export_*`, `ebur128_analysis`, `lufs_meter`) | `renderStems`, `mix.wav`, `analyze_audio` (since: `export_mix`, §8) | more formats and channel layouts, a loudness meter on the master | **P6** |
| **MIDI model**: a note and controller model with editing operators (`midi_model`, `quantize`, `legatize`, `transform`, `strum`, `step_sequencer`) | `BasicSynth`, MIDI clips, piano roll, velocity lane, MIDI files; quantise, legato, humanize and the rest in the piano roll, and over MCP since slice 1 (§8) | controllers and pitch bend kept in the clip, strum, a step sequencer | **P7** |
| **Scripting and surfaces**: an embedded script language, an OSC and control-surface layer (`luascripting`, `libs/surfaces`) | the MCP server | **not adopted** as such: the MCP contract in §3 is the replacement | **P8** |
| **Interchange**: session templates, snapshots, recent sessions, import of foreign project formats (`session_state_utils`, `libs/aaf`, `libs/ptformat`) | `.olympus` v4 XML with autosave | templates, named snapshots, an import path | **P9** |

## 5. Phases

Each phase lists **adopts**, **builds on top (agent side)**, **tests that must exist**, and **risk**. Phases P1 to P3 are the order that matters; P4 to P7 can be reordered by what the user needs; P8 runs alongside all of them.

### P0. Gate and housekeeping (first, small, no audio change)

- **Adopts:** nothing yet; sets the rules of §2 in place.
- **Do:** write NOTICE.md's entry shell and the CLAUDE.md header exception only when the first file is copied (rule 2), not before. Add `scripts/` check that `third_party/` is not tracked (it is git-ignored; a test of the ignore is enough). Run the licence gate over the files each phase lists and record the result in that phase's PR, per file: *clear / needs reading / re-implement*.
- **Done when:** `scripts/facts.sh repo` has no `FAIL`, and the gate table for P1 exists.

### P1. One exact notion of time

- **Adopts (idea; code if the gate clears `<ref>/libs/temporal`):** a position that is either *audio-time* (samples) or *beat-time* (a fixed number of ticks per beat), conversion between them through the tempo map, tempo points with a ramp (constant or ramped to the next), several meter points, and rounding rules that never lose a sample over a long project.
- **Gate (2026-12-12):** every `.cc` and header of `<ref>/libs/temporal` grants "or any later version" (*clear*), except `test.cc` and `test2.cc`, which carry no header (*needs reading*, not wanted). **Result: re-implemented** in `Source/Tempo.h` from the idea, because the reference code is tied to its own base libraries; nothing is copied, so rule 2 adds nothing.
- **Builds on top:** MCP tools `get_tempo_map`, `set_tempo_map` (list of points, `dry_run`), `convert_time` (`bars|beats|samples|seconds` both ways, so an agent never does tempo arithmetic itself); markers and clips say whether they are beat-locked or sample-locked, in `describe()`.
- **Tests:** a property test that `samples → beats → samples` is the identity over a 3 h project with ramps; known cases (120 bpm 4/4 bar 5 is `8 s`); `.olympus` v4 loads unchanged (new data in a new version, v4 still opens and keeps its meaning); undo of a tempo-map edit.
- **Risk:** everything that stores a position (clips, markers, loop, punch, automation) sees the change. Ship behind the old behaviour (a project with one tempo and one meter must render byte-identical to today; `renderStems` parity test stays green).

### P2. An engine that scales: graph, disk, transport

- **Adopts:** dependency-ordered node execution on a pool of real-time worker threads; latency compensation computed per *path*; the read-ahead and write-behind ring design; the transport state machine; deferred, real-time-safe deletion of objects the audio thread has seen.
- **Slices, in order:** (1) latency compensation per route; (2) the transport state machine; (3) recorder shutdown off the UI thread; (4) engine stats; (5) parallel tracks, last, so the stats can measure it. Slice 1 is written fresh from the idea; nothing is copied.
- **Engine stats, as built:** `get_engine_stats` measures the session offline (`Session::measureEngine`, the real `processBlock`): the load of each block against its time, each track's, bus's and the master's share (slowest first, with its plugins), and advice (set_track frozen, bypass_plugin) when the peak is 70 % or more or a block is over budget. `describe()` has `playback_diagnostics`; the window writes `engine.json` beside its log per play or record run (at its start, each second while it runs, and at its stop). Tests [85]-[90].
- **Transport, as built:** play, stop and locate from the window and the keys share one machine (`Source/Transport.h`). There is no second route to join to it: the MCP server has no live playback and Olympus has no MIDI transport control. Loop wraps and the end of the audio are not ramped, and a render, New, Open or recovery cuts the output.
- **Read-ahead is not built:** clips are decoded whole into memory (`Session::readAudio`), so playback reads no disk and a ring would guard against nothing. It comes back only if clips are ever streamed from disk; the write-behind side exists (`Recorder`), and slice 3 is what is left of it. This also drops the slow-disk fake's "playback keeps going" test below.
- **Parallel tracks, as built (slice 5):** the tracks are scheduled by dependency level (`Session::computeScheduleLocked`: a node is one level after every track it feeds and after its sidechain sources, and the levels follow the topological order). Per level, each node's first part (its chain, polarity, fader and pan into its own buffers) runs on a fixed pool of real-time workers (`Session::NodeWorkers`, woken by a semaphore, nodes handed out by an atomic index, the caller takes nodes too); the second part, every write into a shared destination (sends, the main line into a bus or the output), runs on the caller in the topological order, so the sums match the serial loop. Tracks whose plugins share state (Hestia's bus, Iris' peer ring: `sharesPluginState`) run on the caller. The setting is off by default (`parallelTracks` in settings.xml); it is not in the window's controls. Byte identity with the serial path is tested ([91]). No speedup is claimed: the stats can now measure both (`get_engine_stats` `parallel`), but nothing has been measured on a device, and renderStems stays serial.
- **Builds on top:** `get_engine_stats` (per-block DSP load, the slowest node, dropped samples, ring fill) so an agent can say *why* a session stutters and what to freeze; `set_track frozen` (which exists) named as the remedy in the stats' advice; a `playback diagnostics` field in `describe()` (builds on the diagnostics from the lock-contention work).
- **Tests:** latency alignment over sends and buses is sample-exact (extend the Hestia block-by-block check); a callback that neither allocates nor locks (instrumented allocator in the test build); a slow-disk fake (reader stalls for `2 s`: playback keeps going on the ring and the lost-sample count is reported); parallel and serial rendering produce **identical bytes**; the transport machine's table of (state, event) → (state, action) is tested exhaustively.
- **Risk:** highest of all phases; audio thread. The orchestrator reads the code itself (CLAUDE.md: audio thread, locks, I/O). Hardware behaviour stays *"never listened to"* until a person on the Mac says otherwise.

### P3. Time-stretch and pitch (closes the largest stated limit)

- **Gate (2026-12-12):** the reference stretches with a library that is not in the checkout, and its other stretcher (`<ref>/libs/staffpad`) grants no licence in its file headers (*needs reading*); its onset and silence code is *clear* (GPL-2.0-or-later) but tied to its own classes. **Result: re-implemented** from the idea in `shared/dsp` (`Stretch.h`, `Transients.h`); nothing is copied.
- **As built:** an offline phase vocoder with transient protection, warp maps and pitch shift [92]; non-destructive clip stretch in the session, project version 6 [93]; the MCP tools `stretch_clip`, `detect_transients`, `strip_silence`, `conform_to_tempo` with `dry_run` [94]. The window has no control for them, and nothing has been listened to.
- **Open:** a person's listening on real material; rendering off the message thread (a long clip makes the server and the window wait); real-time stretch, only once the engine stats say it holds; the structured refusals of §3 (P8).

### P4. Regions, sources and playlists

- **Adopts:** the source/region/playlist separation (a source is a file; a region is a window on it with its own gain, fades and envelope; a playlist is an ordered list of regions that a track plays), several playlists per track, region-level effects.
- **Playlists, as built (slice 1):** a track keeps named alternatives of its audio and MIDI clips and one plays (`Track::playlists`); `list_playlists`, `new_playlist`, `switch_playlist`, `rename_playlist`, `delete_playlist`, one undo step each; project version 7 [96]. The window has no control for them.
- **Ripple, as built (slice 2):** `move_clip` and `delete_clip` take `ripple`, `ripple_tracks` and `dry_run` [97]. Only the clips that play move; markers, the loop, the punch and automation stay.
- **Region effects, as built (slice 3):** `set_clip_effects` renders a plugin chain onto one clip: its original file goes through the plugins offline, latency taken off, and the clip plays the rendered 32-bit WAV beside the project (never overwritten); re-applying renders from the original and `plugins: []` restores it; one undo step; a stretched clip keeps its stretch; project version 8 only when a clip has effects; no window control. Tests [98].
- **Builds on top:** `list_playlists`, `new_playlist`, `switch_playlist` (so an agent can try three edits and compare their renders), `ripple` mode for `move_clip` and `delete_clip`.
- **Tests:** take groups and comps map onto playlists without changing what plays; switching playlists is one undo step and restores byte-identical renders; a ripple delete moves exactly the later clips of the tracks it names.
- **Risk:** the take-lane and comp code in `Edit.h` already encodes part of this; unify, do not duplicate.

### P5. Mixer foundations

- **Adopts:** insert points (pre-fader, post-fader), working sidechain routing, a stereo width/balance panner, solo-isolate and solo-safe, mute points, and the *mixer scene* (a snapshot of every fader, pan, mute, send level and plugin bypass that can be recalled).
- **Builds on top:** `save_scene`, `recall_scene`, `diff_scenes` (returns what differs between two scenes in words and numbers: the agent's A/B tool); `route_sidechain` with the refusal text that tells which plugin has no sidechain input. Pre-fader sends and sidechain routing (`Slot::sidechainTrack`, test [65]) are already there.
- **Mixer scenes, as built (slice 1):** a named snapshot of the master gain and bypasses, each track's fader, pan, mute, solo, sends and chain and instrument bypasses (by plugin name) and each group's VCA offset, saved in the project (version 9 only when there is one); `save_scene`, `recall_scene` with `dry_run` and the list of what it skipped, `diff_scenes`, `list_scenes`, `delete_scene`; no plugin settings, no window control, no audio-thread change. Tests [99].
- **Solo, as built (slice 2):** `set_track` takes `solo_isolate` (another track's solo does not silence it; its buses open, a bus's feeders do not) and `solo_safe` (its solo cannot be changed: a direct set is refused, a group link and a scene recall pass over it); one undo step each, `describe` shows both, project version 10 only when one is set; no window control. Tests [100].
- **Insert points, as built (slice 3):** a track or bus slot has a post-fader flag (`set_plugin_point`, `point` on `add_plugin`): the unflagged slots run in chain order, then the fader and pan, then the flagged ones; pre-fader sends tap before the fader, the output, post sends, meter and sidechains after the post slots; one undo step, project version 11 only with a flag; not on the master chain, an instrument or a frozen track, and a flagged track is not frozen; no window control. Tests [101].
- **Mute points, as built (slice 4):** a track has a mute point for its pre-fader sends (`mute_pre_sends` on `set_track`, on by default): off, its own mute leaves those sends sounding while its output, post-fader sends, meter and stem are silent; a track silenced by another's solo stays silent, and a muted one opens its pre-fader buses only when it would be heard unmuted; one undo step, not stored by scenes, project version 12 only with the flag off; no window control. Tests [102].
- **Stereo width, as built (slice 5):** `set_track` takes `width` (-1 to 1; 1 is as is and the file is unchanged, 0 mono, -1 swaps); the mid and side are scaled before the fader and pan, so the pre-fader sends keep the chain's output and the post-fader sends hear the width; not linked by a group, not automated, saved and recalled by scenes; project version 13 only when a track or scene has one; no window control. Tests [103].
- **Sidechain routing, as built (slice 6):** `route_sidechain` (`track`, `slot`, `source` by number or name, or `none`/-1) keys a slot from another track, one undo step; `add_plugin` and `set_plugin_wet` take `sidechainTrack` too, checked before anything changes; a source needs an installed plugin with a second stereo input, and the refusal says "'<plugin>' has no sidechain input, so it cannot be keyed from another track." (or that it is not installed); the refusals also cover self, a cycle, the master bus and a frozen track; `describe` gives `sidechain_input` per chain entry; no project version change, no window control (the window's Sidechain menu greys out what the slot cannot take); a project that already holds such a route still loads and keeps it; tests [104].
- **Tests:** a scene round trip restores every value exactly; a post-fader send is level-proportional and a pre-fader one is not; a sidechain compressor ducks by the measured amount; solo-isolate leaves the isolated track audible when another is soloed.

### P6. Export you can name and measure

- **Adopts:** named export profiles (format, bit depth, sample rate, dither, channel layout, normalise target), range lists (several time spans per call), post-render analysis in the same pass.
- **Gate (2026-12-14):** the reference's export code is tied to its own session, format and analysis classes; nothing copied. **Result: re-implemented** from the idea in `Source/Export.h`.
- **Export, as built (slice 1):** `export_mix` (named so as not to clash with `export_midi`): `profile` (`float`, `master_24`, `cd_16`, `streaming`), `bits`, `dither`, `normalise_to` (`{lufs}` or `{true_peak_db}`), `ceiling_db`, `tail_seconds`, `ranges` and `dry_run`. The mix is rendered once as float through `renderStems` (the render path is untouched), cut, set to the target (a gain; a loudness target stops at the true-peak ceiling and says so), quantised with optional triangular dither, written under temporary names and moved in only when every file is made, then each file is measured from disk for the `analysis` block. Refusals say why and what would work; a cancel leaves the folder as it was. Tests [105].
- **Open:** a sample rate other than the session's, stems in the same call (`render_stems` still writes them), `export` named profiles stored in a file, a loudness meter that has been looked at by a person on the Mac. **As built (slice 3):** the live master loudness (M, S and I, test [118]), the LUFS button, the loudness target and the ranges (whole, loop, each marker section) in the Export dialog. **As built (slice 2):** the Export dialog's profile, format and mono (UiCheck [39]); `format` (`wav`, `flac`, `aiff`; FLAC and AIFF hold 16 or 24 bits) and `channels` (`stereo`, `mono` = L and R averaged). Test [115].
- **Builds on top:** the `analysis` block in the result (integrated and short-term loudness, true peak, range, clip count), which `audio-qa` already reads.
- **Tests:** a render normalised to `-14 LUFS` measures `-14 ±0.1`; dither is off by default and byte-identical when off; `mix.wav` parity test stays green; a cancelled export leaves no partial file.

### P7. MIDI depth

- **Adopts:** a note-and-controller model (note, controller, pitch bend, channel pressure) and the editing operators: quantise (strength, swing), legato, transform, strum, humanise; a step sequencer.
- **Gate (2026-12-14):** the reference's note and controller model is tied to its own event and source classes; nothing copied. The operators were already written here (the piano roll's tools menu, `Editor`), so this phase puts them in front of an agent.
- **MIDI tools, as built (slice 1):** `describe_midi` (a clip's notes as a table with units and note names, a selection, paging) and `transform_notes` (`quantize` with strength and swing, `transpose`, `move`, `resize`, `humanize`, `velocity`, `legato`, `remove_overlaps`, `reverse`, `invert`, behind one *selection spec*: pitch, velocity, channel, start range, indices). One undo step each; `dry_run` reports what would change and leaves notes, history and the dirty flag alone (`Editor::previewMidi`); a setting that does not belong to the op is refused. Tests [106]. A separate `quantize_clip` was not made: `transform_notes` `op: quantize` with no `select` is it.
- **Open:** channel pressure and other controller kinds, several controllers shown at once in the piano roll, the tools' selection spec in the piano roll; **As built (slice 4):** a take keeps its pedal and bends as controllers [119], the piano roll's STEPS dialog and CTRL lane [121]; **As built (slice 3):** `add_controllers` and control changes and pitch bends kept in the clip, saved (version 14), played and carried by the MIDI file, test [116]; the window's piano roll showing the same selection spec and a step sequencer in the window. **As built (slice 2):** `add_notes` (pitch by number or name), `step_sequence` (x/X/. lanes) and the `strum` op of `transform_notes`. Test [114].
- **Tests:** quantise at strength `1.0` puts every start on the grid exactly; strength `0.5` moves it half-way; the MIDI file round trip keeps controllers; the piano roll and the velocity lane edit the same model.

### P8. The agent layer (starts with P1, never finishes)

- **Do:** build §3's table into the server once, then keep every phase honest against it: `batch`, `dry_run`, the journal with replay, `get_capabilities`, structured refusals, MCP *resources* (the session as a readable document) and *prompts* (the `olympus-mix-master` and `audio-qa` skills offered as server prompts).
- **`get_capabilities`, as built (slice 1):** the tools, the project versions, every limit a tool enforces (the numbers are constants the tools use: `Source/Limits.h`, `Session.h`, `McpServer`), the export profiles, the MIDI ops and grids, the plugin formats, the session now, and `not_available`. A test refuses the call one past each reported limit and checks the claims of `not_available` against the tool list. Tests [107].
- **`batch`, as built (slice 2):** `batch` runs `calls` (`[{tool, arguments}]`, at most 50, `limits::kBatchCalls`) in order as one transaction: a later call sees the earlier ones, each answer comes back in `results`, the whole is one structural undo step (`Editor::runBatch`: project XML before and after; the calls' own steps are dropped), a refused call restores the XML, the history and the dirty flag and is named in `failed_call` with `why` and `fix`. `dry_run` runs and puts everything back. Tools that write files or move the history are refused up front (`McpServer::batchable`). Tests [108].
- **Resources and prompts, as built (slice 3):** `resources/list`/`read` (`olympus://project`, `capabilities`, `snapshots`, `tempo_map`, each what its tool answers) and `prompts/list`/`get` (`mix_stems`, `master_mix`, `check_session`), declared in `initialize`. Test [111].
- **Journal, generic `dry_run` and structured refusals, as built (slice 4):** `get_journal`, `set_journal_file`, `replay_journal` (entries after the last save or open, one undo step, all or nothing; a replay of the file after `open_project` gives the same project bytes); every editing tool without a `dry_run` of its own takes one (`Editor::runBatch` with the dry-run flag); every refusal has `why` and `fix` fields. Test [112].
- **Open:** a tool-by-tool pass so each refusal's `fix` is written for that refusal (the generic one names the arguments), and a journal that also records the window's edits (it records only what the server is asked).
- **Tests:** every tool has a test for its refusal path *and* its `why`/`fix` fields; a journal replay of a recorded session ends in a project that `renderStems` renders to the same bytes; a `batch` with a failing third call leaves the session untouched.
- **Not adopted, on purpose:** an embedded scripting language (the MCP server is the surface), hardware control-surface drivers, the GTK interface and canvas (Olympus's UI is JUCE and `shared/ui`), the audio and plugin backends (JUCE owns them), video and timecode sync (revisit if a user needs it).

### P9. Templates, snapshots, import

- **Adopts:** session templates, named snapshots of a project, a recent list, and (gate permitting) an importer for a foreign session format.
- **Builds on top:** `save_snapshot`, `list_snapshots`, `restore_snapshot` (an agent's checkpoint before a risky change, cheaper than undo across a long run), `new_from_template`.
- **Tests:** a snapshot restores byte-identical `.olympus`; an import reports every item it could not carry over, by name.
- **Snapshots, as built (slice 1):** `save_snapshot`, `list_snapshots`, `restore_snapshot` (one undo step, `dry_run`) and `delete_snapshot`: the project XML as `save_project` writes it, held in memory by the server (20 at most, `snapshots::kMaxSnapshots`), refused in another project file and cleared by `new_project` / `open_project`; the four are refused in a `batch`. A saved project after a restore is byte for byte the file saved before. Test [109].
- **Templates, as built (slice 2):** `new_from_template` opens a saved project as a template: no file, its own name, no history, no snapshots; the template is only read. Test [110]. A template is any `.olympus` file, so there is no template folder or list yet.
- **Recent list, template folder and snapshots on disk, as built (slice 3):** `list_recent`, `set_template_folder`, `list_templates`, `new_from_template` by `template` name, kept in the settings file the window uses; `save_snapshot` with `to_disk` writes `NAME.snapshots/` beside the saved project and a new server finds it again. Test [113].
- **Open:** more foreign formats (DAWproject and REAPER are read), plugins and other automation from a foreign session. **As built (slice 2):** DAWproject note clips and volume and pan automation, a REAPER `.rpp` (test [120]) and the window's "Import session..." item. **As built:** `import_session` reads DAWproject (the open format) and lists by name every item it leaves out, test [117]; the format was chosen by the orchestrator, not the user, and is checked only against files built in its shape. Also the window's LIB button lists recent projects, new-from-template, the template folder and snapshots (save, restore, delete), UiCheck `[ui] library`.

## 6. Order and dependencies

```
P0 ──► P1 time ──► P2 engine ──► P3 stretch ──► P4 regions ──► P5 mixer ──► P6 export
              │                                                          └──► P7 MIDI
              └──────────────────────► P8 agent layer (alongside every phase) ──► P9
```

- P1 first: every later phase stores or converts a position.
- P2 before P3 and P5: real-time stretch, sends and sidechains need the graph and its compensation.
- P6 can start early (it touches the render path, not the audio callback) if a user needs loudness-targeted export sooner.

## 7. What each phase's finish line looks like

1. The phase's tools meet §3; each has a refusal test.
2. `scripts/build.sh olympus tests check` passes, run by the orchestrator; `OLYMPUS_PLUGIN_DIR=... scripts/build.sh olympus tests` run by hand if `Catalog.h` was touched.
3. README `### Controls & capabilities` and `### Measured` are updated from test output, `### Limits` and `## Not done yet` lose what is now done and keep what a person has still not listened to.
4. Screenshots regenerated and looked at if the window changed; captions still say what they show.
5. NOTICE.md and file headers are in order for every copied file (§2 rules 1 to 3); `repo-license` agent reports clean.
6. `m-olympus check diff` has no finding left open; the commit says what was **not** tried on real hardware.

## 8. What was adopted, and what is Olympus' own

**Adopted** means the idea was taken from the reference and written fresh: no reference code is in the repository. **Built on top** is the agent's surface over that idea. **Olympus' own** is a design choice made here, not taken from the reference; it does not say the reference has nothing like it.

| Area | Adopted (idea, re-implemented) | Built on top (agent side) | Olympus' own |
|---|---|---|---|
| **Time** (P1) | positions in audio time or beat time (ticks per beat), tempo ramps, several meters, conversion through the tempo map | `get_tempo_map`, `set_tempo_map` with `dry_run` and the list of items that moved, `convert_time` | clips, MIDI clips and markers are sample-locked unless locked to a beat; a project takes a newer version only when it uses the new data |
| **Delay compensation** (P2) | each route delayed by its own latency (main output and every send) | | the offline render and live playback share the delay lines, so they match sample for sample |
| **Transport** (P2) | one state machine for play, stop and locate, ramped | | a plain C++ table of state and event, tested pair by pair |
| **Recorder shutdown** (P2) | a take's files closed off the UI thread | | the window waits 100 ms, then shows `Writing the take` and refuses what would break the close |
| **Parallel tracks** (P2) | tracks run by dependency level on real-time workers | the `parallel` argument of `get_engine_stats` | only a track's own part runs beside others, shared destinations are written in serial order, so the bytes match; plugins that share state run on the caller; off by default |
| **Engine stats** (P2) | | `get_engine_stats`: offline load per block, track and plugin, with advice; `engine.json` from the window | the whole feature |
| **Stretch and pitch** (P3) | time stretch with transient protection, warp points, pitch shift, transient detection, strip silence | `stretch_clip`, `detect_transients`, `strip_silence`, `conform_to_tempo`, with `dry_run` | our own phase vocoder in `shared/dsp`; a stretch always renders from the file, never from the last render |
| **Playlists** (P4) | several playlists per track, one plays | `list_playlists`, `new_playlist`, `switch_playlist`, `rename_playlist`, `delete_playlist` | a playlist holds audio and MIDI clips; the playing clips stay where they were, so tracks without playlists are unchanged |
| **Ripple edits** (P4) | later clips follow a delete or a move | `ripple`, `ripple_tracks` and `dry_run` on `move_clip` and `delete_clip` | the tracks to shift are named by the caller; markers, loop, punch and automation stay |
| **Region effects** (P4) | plugins on one region rather than on the whole track | `set_clip_effects` with `dry_run` | rendered offline from the original to a new WAV: nothing runs per clip during playback, and loading a project runs no plugin |
| **Mixer scenes** (P5) | a recallable snapshot of the mixer | `save_scene`, `recall_scene`, `list_scenes`, `delete_scene` | `diff_scenes`, the dry run and the report of what a recall skipped |
| **Solo-isolate and solo-safe** (P5) | a track that another's solo does not silence, and a solo that cannot be changed | `solo_isolate` and `solo_safe` on `set_track` | a group link passes over a safe track, and a scene recall reports the solo it left |
| **Insert points** (P5) | plugins before or after the fader | `set_plugin_point`, `point` on `add_plugin` | a flag on the slot: the chain keeps its order and slot numbers |
| **Mute points** (P5) | a mute point for pre-fader sends | `mute_pre_sends` on `set_track` | one flag per track, and the solo rule: another's solo still silences it, its own mute opens only the pre-fader buses |
| **Sidechain routing** (P5) | a plugin keyed from another track's signal | `route_sidechain`, `sidechainTrack` on `add_plugin` and `set_plugin_wet` | the refusal names the plugin that has no sidechain input, and the refused call changes nothing; the check is in `Session::setSlotSidechain`, so every path gets it |
| **Stereo width** (P5) | a width or balance panner, here a mid-and-side width before the balance | `width` on `set_track` | the width comes before the fader, so the pre-fader sends keep the chain's output; a width of 1 writes nothing and changes no byte |
| **Export** (P6) | named export profiles, ranges, a target level, dither, a measurement of what was written | `export_mix` with `profile`, `ranges`, `normalise_to`, `dry_run` and an `analysis` block | the render path is not touched: the float mix is cut and converted after it, so `renderStems` and its parity tests stay; a loudness target never passes the true-peak ceiling; files are moved in only when all are made |
| **MIDI editing** (P7) | note operators (quantise with strength and swing, legato, transform) | `describe_midi`, `transform_notes` with a selection spec and `dry_run` | the operators were Olympus' own (the piano roll); the server's call is the same code, so the window and an agent get the same result; the dry run restores the session, the undo and redo lists and the dirty flag |
| **Capabilities** (P8) | | `get_capabilities`: the tools, limits, profiles, ops and what is not available | one number per limit, used by the tool that enforces it and reported from the same constant; a test refuses one past each |
| **Batch** (P8) | | `batch`: a list of tool calls, all or nothing, one undo step, one result per call, `dry_run` | a failing third call leaves the session byte for byte as it was; each tool that writes a file is refused up front |
| **Snapshots** (P9) | named snapshots of a project, a recent list | `save_snapshot`, `list_snapshots`, `restore_snapshot`, `delete_snapshot`: an agent's checkpoint, one undo step to restore | a saved project after a restore is byte for byte the one saved before; a snapshot of another project file is refused |

**Not from the reference at all:** the MCP server, which stands in for its scripting layer (§3); and everything Olympus had before this roadmap (tracks, clips, layers and crossfades, takes and comping, automation modes, punch, monitoring, groups and VCA faders, buses and sends, plugin hosting, the audio analysis).

**Planned to adopt, not built:** the read-ahead disk ring (clips are held in memory) and deferred deletion of objects the audio thread has seen (P2); P6's formats, channel layouts and window meter, P7's controllers, strum and step sequencer, and everything in P9. Of P8's agent layer, `dry_run` exists on some tools and `get_capabilities` exists; `batch`, the journal, structured refusals, resources and prompts do not.
