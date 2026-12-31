# Olympus: the MCP server

`OlympusMcp` speaks JSON-RPC 2.0 over stdio and has `120` tools over the same session as the window. How to build and register it is in the [README](../README.md#build--develop).

A tool that belongs to one capability (playlists, scenes, export, ...) is described with it in [REFERENCE.md](REFERENCE.md). `Tests [n]` is a group of `OlympusTests`.

## The tools

### All tools by topic

- **Project, tracks, clips, tempo, markers, loop, master:** create, read, change and delete. Among them `add_track`/`remove_track`, `add_clip`/`split_clip`, `set_tempo`/`set_time_signature`, `remove_marker`, `set_loop` and `set_master`.
- **Plugins there are:** `list_plugins` (`query`: a name, a maker or a kind).
- **Tempo:** `get_tempo_map`/`set_tempo_map` (points with ramps, meters, `dry_run`) and `convert_time` (bar, beats, ticks, samples, seconds).
- **Stretch:** `stretch_clip` (a ratio, a length or from one bpm to another, plus pitch; `dry_run`), `detect_transients`.
- **Silence and grid:** `strip_silence` (lists the regions it keeps; `dry_run`), `conform_to_tempo` (puts a track's transients on the grid; `dry_run`).
- **Takes:** `set_punch`, `comp_take` and `promote_take` (the take lanes' comp and promote).
- **Playlists:** `list_playlists`/`new_playlist`/`switch_playlist`/`rename_playlist`/`delete_playlist`.
- **Tracks:** `move_track` (`track`, `to`; answers with the new order), `duplicate_track` (`track`, `name`).
- **`set_track`:** `armed`, `input_left`, `input_right`, colour, polarity, group and `monitor`.
- **Groups:** `add_group`/`set_group`/`remove_group`.
- **Window settings:** `set_grid` (`grid`, `snap`, `metronome`).
- **History:** `undo`/`redo`, `batch`, `get_journal`/`set_journal_file`/`replay_journal`.
- **Snapshots:** `save_snapshot`/`list_snapshots`/`restore_snapshot`/`delete_snapshot`.
- **Projects:** `list_recent`/`set_template_folder`/`list_templates`/`new_from_template`, `import_session`.
- **Plugin chains:** `add_plugin`/`remove_plugin`/`move_plugin`/`bypass_plugin`/`set_plugin_wet`/`set_plugin_point`/`set_chain`/`copy_chain` (`≤ 64` plugins/chain, `≤ 128` target tracks), `route_sidechain`.
- **Plugin settings:** `list_parameters`/`set_parameter` (text readback verified), `get_plugin_state`/`set_plugin_state` (base64), `plugin_notes`.
- **Presets:** `list_presets`/`load_preset` (the factory presets, and those the user saved in a plugin of this suite).
- **What the user has:** `list_library`/`set_library`/`detect_library` ([below](#what-the-user-has-of-a-plugin)).
- **Monitor chain:** `get_monitor_chain` reads the saved chain; only the window changes it.
- **Clips:** `set_clip` gain line (`gain_envelope`), layer and beat/sample `lock`, `add_marker` `lock`, `set_layering`, `set_automation_mode`.
- **Clip effects:** `set_clip_effects` (a plugin chain rendered onto a clip).
- **Scenes:** `list_scenes`/`save_scene`/`recall_scene`/`diff_scenes`/`delete_scene`.
- **MIDI:** `import_midi`/`export_midi`, and `describe_midi`/`transform_notes`/`add_notes`/`add_controllers`/`step_sequence` (read and edit a clip's notes and controllers).
- **Output:** `render_stems`, `export_mix` (named, measured files), `set_export_profile`, `analyze_audio`.
- **Listening:** the ten tools of [Listening for an agent that cannot hear](#listening-for-an-agent-that-cannot-hear).
- **Anomalies and claims:** `check_stems`, `check_midi`, `check_claims`, `list_evidence` ([below](#anomalies-and-claims)).
- **About the server:** `get_capabilities` (limits and what is not available); `get_engine_stats` measures the engine offline and reads the window's `engine.json`.

### Capabilities

- `get_capabilities` (no arguments) says what this build can do and where it stops, so a limit is not found by failing. Changes nothing.
- It gives the tool names (the same as `tools/list`), the project version written and the oldest read, `max_scenes`, `undo_steps` and the sample-rate range.
- It gives every limit a tool enforces, among them:
  - chains and time: `plugins_per_chain`, `copy_chain_targets`, `render_hours`, `export_hours`, `audio_file_hours`, `tail_seconds`, `export_ranges`
  - calls: `describe_midi_notes_per_call`, `transform_notes_changes_listed`, `batch_calls`, `snapshots`, `snapshot_name_chars`
- It gives the export profiles, the MIDI ops with their settings and the grids, the plugin formats this machine scans, and the session's track count and rate now.
- `not_available` is what the server cannot do:
  - live playback or recording over MCP (the window plays and records; the server edits and renders)
  - a plugin window for a clip's effects
- The limits are constants in `Source/OlympusLimits.h` (and `Session.h`, `Mcp.h`) that the tools themselves use, and a test refuses one past each. Tests `[107]`.

### Editing clips, markers and automation

- `add_midi_clip` makes an empty MIDI clip.
- `move_clip`, `trim_clip`, `set_clip` (`lock`, `mute`, `name`), `duplicate_clip` and `delete_clip` take an audio or a MIDI clip.
- `kind` (`audio` or `midi`) says which; left out it is the MIDI clips of a MIDI track that holds no audio clip (`set_clip`: of any MIDI track).
- A MIDI clip takes no `ripple`.
- `relink_clip` points a clip whose file is missing, and every other clip that misses that file, at another one.
- `get_automation` reads a track's lanes and points (seconds, beats, value, curve, dB or pan; paged).
- `set_automation` replaces a lane's points (at most 5000), switches it or deletes it.
- `set_marker` moves, renames and locks a marker, and `rename_scene` refuses a name in use.
- `set_instrument` sets a MIDI track's instrument (slot `-1` for `bypass_plugin` and `remove_plugin`) and says how many automation lanes went with the old one.
- Each is one undo step with a `dry_run` (`move_clip` and `delete_clip` on an audio clip: only with `ripple`); a refusal changes nothing.
- Tests `[127]`.

### MIDI tools

- `describe_midi` (`track`, `clip`, `select`, `offset`, `limit`) reads a MIDI track's clips as a table: where each clip is (seconds and beats), and its notes.
- Per note: its index, `start_beats` and `duration_beats` from the clip's start, pitch with its name (60 is C4), velocity and channel.
- At most 2000 notes a call, `truncated` says there are more; the controllers are paged with `controller_offset` and `controller_limit` (500, at most 2000).
- `delete_notes` deletes notes by those indices (at most 2000 a call).
- `transform_notes` (`track`, `clip`, `op`, `select`, `dry_run`) runs one of the editor's note operators on the notes `select` reaches. One undo step per call.
- `select` is any of `pitch_min`/`pitch_max`, `velocity_min`/`velocity_max`, `channel`, `start_beats_min`/`start_beats_max`, `indices`; none: all.
- The ops:
  - `quantize` (`grid`, `strength`, `swing`)
  - `transpose` (`semitones`)
  - `move` (`delta_beats`, `delta_pitch`)
  - `resize` (`delta_beats`)
  - `humanize` (`timing_beats`, `velocity`; seeded, so the same call gives the same notes)
  - `velocity` (one of `set`, `add`, `scale`)
  - `legato`, `remove_overlaps`, `reverse`, `invert`
  - `strum`: see [Notes, step sequences and strums](REFERENCE.md#notes-step-sequences-and-strums)
- The answer says how many notes were selected and changed and lists each changed note before and after (at most 200).
- Refused with the reason, and nothing changes: a setting that does not belong to the op, a clip that is not there, an audio track or a bad selection.
- A selection that matches nothing is an answer (`selected: 0`), not "all".
- `dry_run` reports the same and leaves the notes, the undo and redo lists and the dirty flag as they were.
- Notes and controllers are written by `add_notes`, `step_sequence`, `add_controllers`, `import_midi`, the piano roll (including `STEPS...` and `CTRL`) and recording; the clip keeps the notes and the controllers (kinds: [Controllers in a MIDI clip](REFERENCE.md#controllers-in-a-midi-clip)).
- MCP only: the piano roll has its own tools menu. Its `Select Notes By...` selects by the same rules (pitch, velocity, channel, start), and the tools then act on those notes (UiCheck `[83]`).
- Tests `[106]`.

### Listening for an agent that cannot hear

- Ten read-only MCP tools answer in words with the numbers behind them.
- `describe_arrangement`: sections (from two or more markers, else where the sound changes), each one's loudness, attacks per bar, balance, width and parts.
- It also says what changed from the section before, and gives notes such as "no contrast" or "never rests".
- `describe_harmony`: key, chords with degrees, loops, each part's range, notes outside the key, semitone clashes and muddy bass voicings, from the MIDI notes when there are any, else from the sound.
- `describe_sound`: one note of an instrument or a sample: attack, hold, release, tuning, harmonics, brightness over time, noise, vibrato, tremolo, width.
- `measure_plugin`: what a plugin or chain does with its settings now: tone in 15 bands, ratio, times, harmonics, echoes, decay, latency.
- `compare_audio`: a snapshot, a track or a file against another with loudness matched.
- `describe_mix`: each track's level against all the others together (also per section), steadiness, pan and width, how much of it stands clear of the rest, and what covers it, at which frequencies and bar. A track is heard as it leaves for its bus, without what the bus does to it.
- `describe_chain`: what each plugin of a track, a bus or the master does to the song as it plays: dB turned down (typical, deepest, where, how often), what it follows, the band that moves, tone, level, peaks and width. It works with any plugin.
- `measure_over_time`: one row per bar or per some seconds (loudness, true peak, crest, six bands, width, phase, attacks), then the moments that matter, such as the five highest true peaks.
- `describe_rhythm`: each part's grid, how many ms it is early or late, its scatter, swing and pattern, and which parts hit together. MIDI is read from its notes, audio from its attacks.
- These four, and `analyze_audio`, take `start_seconds` and `length_seconds`. `analyze_audio` with `spectrum_curve` also gives the spectrum in 1/6 octaves beside the target. Its targets are the curves and tolerances Themis shows (`electronic` is its EDM / Club, `acoustic` its Acoustic / Jazz; test `[51]`). The measured curve is averaged by the code Themis uses (`shared/dsp` TonalAverage.h): of the mid signal, each passage by its shape and not by its level, so highs, a ring or harshness that are only in the side do not count (test `[52]`); a file whose mid is more than 35 dB down throughout is read by its channels. A part more than 35 dB below the mean power of what came before it is left out, so a fade's tail does not count and a very quiet intro does. For a file with a mid the one difference left is Themis' averaging time, a setting: 30 s by default, which weighs the end of a song most, where this averages the whole file. A band above what the file's sample rate carries has the status `not_measured` and null numbers, its `band_correlation` too. `harshness` is what stands above both sides of 4 to 10 kHz, so a steep fall there does not count; it is null in a file of less than some 29 kHz, which does not hold the upper side.
- `view_audio`: waveform and spectrogram as a PNG the client shows the model.
- A sound or a plugin is measured on a fresh copy, and the tools never change the session or its history. Tests `[128]`, `[134]`, `[135]`.

## Trying, undoing and repeating

### Batch

- `batch` takes `calls` (`[{tool, arguments}]`, 1 to 50) and runs them in order as one edit that is all or nothing.
- A later call sees what the earlier ones did (a track added by call 0 can be set by its name in call 1), and every call's answer comes back in `results`.
- The whole batch is one undo step named `label` (default "Batch of N calls"). A batch that changes nothing leaves no step.
- If a call is refused, everything before it is put back (tracks, plugins, parameters, the history, the dirty flag).
- The answer then names the call (`failed_call`: index, tool, error) with `why` and `fix` fields.
- `dry_run` runs the calls, reports each answer and puts everything back.
- Before anything runs, each call is checked. Refused with the call's number: an unknown tool, `arguments` that are not an object, and the tools that write files or move the history:
  - projects: `import_session`, `new_project`, `open_project`, `save_project`, `new_from_template`, `set_template_folder`
  - output: `render_stems`, `export_mix`, `export_midi`, `set_export_profile`, `analyze_audio`, `get_engine_stats`
  - snapshots: `save_snapshot`, `restore_snapshot`, `delete_snapshot`
  - history: `set_journal_file`, `replay_journal`, `undo`, `redo`, `batch`
  - tracks and clips: `set_clip_effects`, and `set_track` with `frozen`
- Tests `[108]`.

### Dry run on every editing tool

- Every tool that changes the session and has no `dry_run` of its own takes one (the schema lists it).
- The call runs, then the session, the undo history and the dirty flag are put back.
- The answer is what the call would answer (`result`), `would_change`, and the project's counts now and after (`now`, `after`: tracks, markers, tempo points, scenes, master).
- A refused call answers with its refusal.
- A tool that writes files or opens or saves a project has none and says so. Tests `[112]`.

### Structured refusals

- Every refusal carries `why` and `fix` as fields (`structuredContent`) as well as in the text. Where a tool gives its own, they are used.
- For the rest `why` is the error text and `fix` names the tool's required and optional arguments and where the numbers come from (`project_info`, `get_capabilities`).
- Tests `[112]`.

### Snapshots

- `save_snapshot` keeps the project as `save_project` would write it under a name (1 to 60 characters, a note up to 200, at most 20); a name in use is refused unless `replace` is true.
- `list_snapshots` says what each holds (tracks, markers, tempo points, scenes, master dB), its size, when it was taken, the project file it belongs to and whether it is identical to the project now.
- Its `not_shown` says how many more the project's folder holds than the 20 it lists (deleting one brings the next in; the window's `LIB` menu says so too).
- `restore_snapshot` puts the project back as ONE undo step ("Restore snapshot 'NAME'", so undo brings back what it replaced).
- A project saved after a restore is byte for byte the file saved before the snapshot.
- `dry_run` on a restore reports the snapshot against the project now and changes nothing.
- `delete_snapshot` frees a place, and is refused when the snapshot's file cannot be deleted.
- A snapshot is held in memory by the server and goes when the server stops or `new_project` / `open_project` runs, unless `save_snapshot` is given `to_disk` (a saved project only).
- With `to_disk` it is also a file in `NAME.snapshots/` beside the project, and the next snapshot tool call on that project lists it again (Tests `[113]`).
- It is refused in another project file (a project saved to another path moves the audio paths it was written with), naming both files.
- A snapshot taken at another sample rate is converted to the session's, so everything stays at its time (Tests `[123]`).
- None of the four can be in a `batch`. Tests `[109]`.

### Journal and replay

- `get_journal` lists every call that changed the session (tool, arguments, accepted or refused and why, time), with the saves and opens between them as `event` entries.
- Reads, dry runs, `undo` and `redo` are not kept.
- `set_journal_file` (a `.jsonl` path) appends each entry to a file as it happens, so the journal survives a crash.
- `replay_journal` (`path` of a journal file, or this server's own journal) runs the accepted calls after the last save or open again.
- The replay is all or nothing and ONE undo step ("Replay journal (N calls)").
- Open the saved project, replay, and the session is where it was, byte for byte in the tested case.
- Calls that cannot run again (files written, projects opened or saved) are skipped and named; `dry_run` replays and puts everything back.
- Tests `[112]`.

## Files and protocol

### Replacing a project

- `new_project`, `open_project` and `new_from_template` replace the session, so they are refused while it has unsaved changes: save first, or give `discard: true`.
- The window asks Save / Don't save; the server has nobody to ask.
- `set_track` with more than one kind of change (output, sends, freeze, colour, polarity, group, monitor, fader values) is all or nothing.
- `set_plugin_wet`, `set_plugin_state` and `load_preset` are undo steps. `set_parameter` is not (a parameter that moves belongs on an automation lane).
- The tests in `ImportSessionTests.h` (3g to 3i) and `TemplateTests.h` pin it.

### Writing files

- `save_project` refuses an existing file that is not the open project, unless `overwrite` is true.
- It refuses the open project's file too when it was changed on disk since the server read or saved it, unless `overwrite` is true.
- `export_midi` refuses any existing file in the same way.

### Resources and prompts

- The server declares MCP `resources` and `prompts`.
- `resources/list` and `resources/read` serve seven JSON documents an agent can fetch without a tool call; an unknown uri is error -32002:
  - `olympus://project` (what `project_info` answers), `olympus://capabilities`, `olympus://snapshots`
  - `olympus://tempo_map`, `olympus://plugins`, `olympus://library` and `olympus://plugin_notes`
- Every tool in `tools/list` carries MCP `annotations` (`readOnlyHint`, `destructiveHint`, `idempotentHint`, `openWorldHint`).
- `list_parameters` accepts optional `query` and `changed_only` filters (returning `total`, `returned` and each parameter's `default`).
- `prompts/list` and `prompts/get` serve five ways of working written in this server's tools:
  - `mix_stems` (argument `folder`), `master_mix` (`target_lufs`, default -14), `arrange_song` (`goal`)
  - `design_sound` (`sound`) and `check_session`
- A test checks that each prompt names only tools that exist. Tests `[111]`.

## What the user has of a plugin

An installed plugin may hold only some of its maker's sounds: a small edition of a bass or drum instrument has some of the models, a sample player only the libraries that were bought. Hardly any plugin tells a host which, so an agent that knows the product would count on sounds that are not there. Olympus keeps what the user said, in `settings.xml`, for every later session. Tests [137].

- **`list_library`** answers for each plugin with the sounds the user has (`have`), has not (`missing`), and whether that is all they have (`complete`). With `plugin` and `sounds`, each sound is `have`, `missing` or `unknown`; a name that is only close to a known one is `unknown`, with `close_to`. `not_told` lists the instruments, sample players and amp modellers nobody has described: the agent is told to ask.
- **`set_library`** keeps what the user said (`have`, `missing`, `complete`, `note`, `forget`, `clear`, and `licensed` for the plugin itself). It adds to what is there. It is a setting of the machine: no undo step, not in a batch, no `dry_run`.
- **`detect_library`** looks on this machine, for the few plugins where that can be seen (`detectable` in `list_library`). It is a finding (`source` is `detected`), shown beside what the user said (`user_has_not_said`, `differs_from_user`), `unsure` holds the sounds the plugin gave no clear answer for, `folder_not_found` the registered libraries whose folder is not there, and it keeps nothing: the agent shows it, and `set_library` keeps what the user confirms. Tests [138].
  - One bass instrument is asked: a fresh copy gets each sound's name in its state, and goes back to another sound when the user has no licence for it. A made-up name is asked for too; if that is kept, or the state is laid out differently, the tool says nothing can be said.
  - For one sample player, on macOS, the libraries its maker's installer registered are read, and whether their folders are there (`folder_not_found`). Such a library is registered, which is no proof of a licence, and one that is not found is not called missing.
- **Where it shows:** `list_plugins` (`unlicensed`, `partly_owned`, `not_told`), `set_instrument` and every plugin in `project_info` (`sounds_owned`), `list_presets` (`not_owned`, and `not_sure` for names that hold none of a `complete` list).
- **What is refused:** `load_preset` and `measure_plugin` with a preset whose name holds the name of a missing sound, and `set_parameter` when the switch then shows a missing sound. Nothing is changed, and the refusal says how to correct the list. So a missing "Rock" also stops a preset called "Rock Ballad", until "Rock Ballad" is in `have`. An unknown sound is not refused. Under `complete`, a preset that names none of the user's sounds is loaded with a `warning`: its name may just say something else.
- **What it cannot see:** it is what the user said; `detect_library` sees only a few plugins, and never fills it in. A sound chosen in the plugin's own window, or inside a `set_plugin_state`, is not checked, a preset whose name does not say which sound it plays passes, and a switch is held to the `missing` list only, not to `complete`.
- The window has the same list: **PLUGINS > Sounds I have**. An answer given before a change in the window is stale. Window check [84].

## Anomalies and claims

The checks are [shared/mcp](../../../shared/mcp/CLAUDE.md)'s, the same in every plugin's server. Tests [136].

- **`check_stems`** renders the session's tracks (each through its chain and fader) or reads audio files, and finds: samples that are not numbers, silence, a very low level, over full scale, tops cut flat, DC, clicks, dropouts, a start or end cut off inside a sound, 50 or 60 Hz hum, and a dead, inverted, copied or much louder channel. Between stems it finds copies, inverted copies, copies up to 50 ms late, and rates and lengths that differ.
- A bus is left out unless it is named, because it is its tracks again. `not_checked` lists what was left out: buses, and tracks that are muted or silenced by a solo.
- **`check_midi`** reads the MIDI tracks as they play (muted clips left out) or a `.mid` file, and finds: hung notes, doubles, overlaps, notes with no or almost no length, ghost notes, notes far off in pitch, velocity or time, notes outside the key or range you give, a sustain pedal or pitch bend left on, odd tempos and long gaps.
- In the session's own tracks two things are not looked for, and the answer says so: samples that are not numbers (the render makes them silence) and an end cut off inside a sound (the render stops with the last clip). Export the stems and give them as `files` to check their ends. More than 64 tracks, or a session over 30 minutes, is refused before anything is rendered.
- Each finding has a kind, a severity, how many, where, and `suspected`: true when the same numbers can be meant. `looked_for` and `not_looked_for` say what "nothing found" is worth.
- **Evidence:** every answer ends with a number (`E7`). `check_claims` compares a sentence with the answer it rests on: `confirmed`, `contradicted` (with the real value), `stale` (the session or the file has changed since) or `unsupported` (no such evidence or value, or the sentence names another number). `list_evidence` lists what there is and what still holds. The last 500 answers are kept in memory, fewer when they are very long; the list shortens long arguments.
- A dry run gets no evidence number: it says what would be. Rendering, exporting and saving leave measurements standing, but an answer about an export goes stale when its file is written again, and one of `project_info`, `get_capabilities`, `get_journal`, `list_templates`, `list_recent`, `list_library`, `list_plugins` or `list_presets`, or of an edit that answers with the session or a plugin's licence, with every save, setting or refused edit; every other call that is not a read makes it stale.
- **One claim, one value.** A sentence with a second number that no claim of the call checked is not `all_confirmed`: `numbers_not_checked` names it. A verdict on a finding that is only suspected says `suspected`, and one on a list of findings carries the check's `not_looked_for`.
- `check_claims` compares numbers and texts. It cannot tell whether a sentence without evidence is true, and it does not see a claim the agent never hands over.
- **An argument a tool does not have is refused**, also inside a `batch`, with the nearest real one: ignored in silence, it would look like an edit that was made.
