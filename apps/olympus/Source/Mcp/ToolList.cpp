// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: every tool's name, description and arguments.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::baseTools()
{
    const auto trackRef = prop ("string", "Track number (from 0) or name");
    const auto chainTargetRef = prop ("string", "Track number (from 0), track name, or 'master' for the master bus");
    const auto slotRef = prop ("string", "Position in the chain (from 0), the plugin's name, or -1 / 'instrument' for a MIDI track's instrument");
    juce::Array<juce::var> list;
    list.add (tool ("list_plugins", "The plugins that are installed (VST3, and Audio Units on macOS) and can be put on a track. With 'query' (a name, a maker, or \"sampler\" / \"amp\") it lists only the matches, each with its maker, kind and how Olympus hosts it (sample players such as Kontakt and SampleTank, amp modellers such as AmpliTube and Helix Native). Installed is not owned: 'unlicensed' names plugins the user has no licence for, 'partly_owned' and 'not_told' those whose sounds need a look in list_library before you choose one.",
                    { { "query", prop ("string", "Part of a name or maker, or a kind: sampler, amp") } }));
    list.add (tool ("get_capabilities", "What this build can do and where it stops, as numbers an agent can plan with: the tools, the project versions it reads and writes, every limit a tool enforces (chain and copy sizes, scenes, undo steps, render and export lengths, ranges, notes per call), the export profiles, the MIDI ops, the grids, the plugin formats this machine scans, and what is not available (so a limit is never discovered by failing). Changes nothing.", {}));
    list.add (tool ("batch", "Applies a list of tool calls all or nothing, as ONE undo step. Each call is {tool, arguments}; they run in order and each sees what the one before it did (a track added by call 1 is there for call 2), and every call's own answer comes back in 'results'. If any call is refused the whole batch is rolled back: nothing is changed, no undo step is kept, and the refusal names the call ('failed_call', its index and tool) and says why and what would work. dry_run runs it and puts everything back, so 'results' shows what each call would answer. Only tools that edit the session belong in a batch; the ones that write files, open or save a project or move the history (new_project, open_project, new_from_template, save_project, render_stems, export_mix, export_midi, analyze_audio and the other listening tools, get_engine_stats, set_clip_effects, save_snapshot, restore_snapshot, delete_snapshot, set_template_folder, set_library, set_journal_file, replay_journal, undo, redo, batch) are refused before anything runs, and so is set_track with 'frozen' (it writes a file).",
                    { { "calls", object ({ { "type", "array" }, { "description", "[{tool, arguments?}], 1 to 50 calls, run in order" },
                                           { "items", object ({ { "type", "object" } }) } }) },
                      { "label", prop ("string", "The name of the undo step (default 'Batch of N calls'); at most 60 characters") },
                      { "dry_run", prop ("boolean", "Run the calls, report each answer, then put everything back; default false") } }, { "calls" }));
    list.add (tool ("save_snapshot", "Keeps the project as it is now under a name, so you can come back to exactly this state after a risky change (cheaper and surer than counting undo steps). A snapshot is the project as save_project would write it, held in memory by this server and, with to_disk, also written as a file in a folder beside the project (NAME.snapshots). The project file itself is never touched; an in-memory snapshot goes when the server stops or a project is opened or created, one written to disk is found again by the next snapshot tool call on the same project file. At most 20; a name already used is refused unless 'replace' is true.",
                    { { "name", prop ("string", "1 to 60 characters; case does not matter") }, { "note", prop ("string", "Why it was taken, up to 200 characters (shown by list_snapshots)") },
                      { "replace", prop ("boolean", "Replace the snapshot of that name; default false") },
                      { "to_disk", prop ("boolean", "Also write it as a file beside the project (NAME.snapshots/), so it outlives the server and is listed again after open_project; needs a saved project. Default: as the snapshot it replaces, else false") } }, { "name" }));
    list.add (tool ("list_snapshots", "The snapshots, oldest first: name, note, when, the project file they belong to, what they hold (tracks, markers, tempo points, scenes, master dB), their size, and whether each is identical to the project now. 'not_shown' counts those the project's folder holds beyond the 20 it can list: delete one and the next appears.", {}));
    list.add (tool ("restore_snapshot", "Puts the project back to a snapshot as ONE undo step ('Restore snapshot NAME'), so undo brings back what it replaced. Refused when the snapshot was taken in another project file (save_project to another path changes where its audio paths point); nothing is changed then. dry_run reports what the snapshot holds against the project now and changes nothing.",
                    { { "name", prop ("string", "The snapshot") }, { "dry_run", prop ("boolean", "Report only; default false") } }, { "name" }));
    list.add (tool ("delete_snapshot", "Deletes a snapshot (it frees one of the 20 places). The project is not touched.", { { "name", prop ("string", "The snapshot") } }, { "name" }));
    list.add (tool ("get_journal", "The session journal: every call that changed the session (tool, arguments, whether it was accepted, when), oldest first, with the saves and the opens between them as 'event' entries. It starts when a project is opened or made, keeps the last 10000 calls, and is also appended to the file set with set_journal_file. Reads only.",
                    { { "limit", prop ("integer", "Most entries to return, newest kept (1 to 1000, default 100)") }, { "since_last_save", prop ("boolean", "Only the entries after the last save or open; default false") } }));
    list.add (tool ("set_journal_file", "Appends every journal entry to a file (JSON lines) as it happens, so the journal survives a crash of this server; 'path' ends in .jsonl, its folder is made. Leave 'path' out to stop. The file is only ever appended to.",
                    { { "path", prop ("string", "Absolute path of the journal file, ending in .jsonl") } }));
    list.add (tool ("replay_journal", "Runs the accepted calls of a journal again, all or nothing and as ONE undo step, to rebuild a session from its last save: open_project the saved file, then replay_journal. Takes the entries after the last save or open of the journal file 'path' (or of this server's journal when 'path' is left out). Calls that cannot run again (files written, projects opened or saved, the journal tools) are skipped and named. dry_run replays and puts everything back.",
                    { { "path", prop ("string", "A journal file (.jsonl); default: this server's own journal") }, { "dry_run", prop ("boolean", "Replay, report, put everything back; default false") } }));
    list.add (tool ("list_recent", "The projects opened or saved last, newest first (at most 10), with whether each file is still there and when it was changed. Kept in the settings file the window uses, when the server was started with one. Reads only.", {}));
    list.add (tool ("set_template_folder", "Sets the folder whose .olympus files are the templates (list_templates, and new_from_template by name). Leave 'path' out to forget it.",
                    { { "path", prop ("string", "Absolute path of an existing folder") } }));
    list.add (tool ("list_templates", "The templates: the .olympus files in a folder (default: the template folder), with their track count, size and date. new_from_template takes one by 'template' (its file name without .olympus). Reads only.",
                    { { "folder", prop ("string", "A folder to list instead of the template folder") } }));
    list.add (tool ("project_info", "The whole session: tracks, faders, chains, latency.", {}));
    list.add (tool ("new_project", "Empties the session. Refused while the open project has unsaved changes, unless 'discard' is true.", { { "name", prop ("string", "Project name") }, { "discard", prop ("boolean", "True to throw away unsaved changes") } }));
    list.add (tool ("open_project", "Opens a saved .olympus project. Refused while the open project has unsaved changes, unless 'discard' is true.", { { "path", prop ("string", "Absolute path of the project file") }, { "discard", prop ("boolean", "True to throw away unsaved changes") } }, { "path" }));
    list.add (tool ("new_from_template", "Starts a new project from a saved .olympus project used as a template: its tracks, plugins and their settings, clips, markers, tempo, scenes and master come over, but the new project has no file (save_project needs a path, so the template can never be overwritten by mistake), is named 'name' (default: the template's file name) and has an empty undo history. The template file is only read. Anything it could not load (a plugin that is not installed, audio that is missing) comes back in 'warnings'. Like open_project it replaces the session, and the snapshots go.",
                    { { "path", prop ("string", "Absolute path of the template (.olympus)") }, { "template", prop ("string", "Instead of path: a template of the template folder, by file name") },
                      { "name", prop ("string", "Name of the new project; 1 to 60 characters") },
                      { "discard", prop ("boolean", "True to throw away unsaved changes of the open project") } }));
    list.add (tool ("save_project", "Saves the project (to `path`, or where it was opened from). Refused, with nothing written, unless 'overwrite' is true: when `path` names an existing file that is not the open project, and when the open project's file was changed on disk (for example in the Olympus window) since this server last opened or saved it.",
                    { { "path", prop ("string", "Absolute path; .olympus is added when it is missing") },
                      { "overwrite", prop ("boolean", "True to replace the existing or changed file; default false") } }));
    list.add (tool ("add_track", "Adds an audio track (from 'file'), a MIDI track (kind='midi'), or a bus/group track (kind='bus').",
                    { { "file", prop ("string", "Absolute path of the audio file (required for kind='audio')") },
                      { "name", prop ("string", "Track name (default: the file's name or track kind)") },
                      { "kind", prop ("string", "Track kind: 'audio' (default), 'midi', or 'bus'") },
                      { "empty", prop ("boolean", "true: an audio track with no clip (no 'file' needed); clips are placed with add_clip") } }));
    list.add (tool ("remove_track", "Removes a track.", { { "track", trackRef } }, { "track" }));
    list.add (tool ("move_track", "Moves a track to another place in the list, one undo step. Outputs, sends, sidechains and mixer scenes keep naming the same tracks and the sound does not change. Answers with the new order (index and name): the numbers of the tracks between the two places change.",
                    { { "track", trackRef }, { "to", prop ("string", "The place it takes: a track number (from 0), or the name of the track whose place it takes") } }, { "track", "to" }));
    list.add (tool ("duplicate_track", "Puts a copy of a track right after it, one undo step: its clips on every playlist, its plugins with their settings, its automation, fader, sends, output, sidechain sources and group. "
                    "The copy is not armed. Nothing is routed to the copy of a bus until you do it. Answers with the copy's number and the new order: the tracks after it have moved down one.",
                    { { "track", trackRef }, { "name", prop ("string", "The copy's name; default: the track's own with 'copy' after it") } }, { "track" }));
    list.add (tool ("set_track", "Fader (dB), pan, stereo width, mute, mute point (mute_pre_sends), solo, solo-isolate, solo-safe, name, frozen state, output bus routing, aux sends, colour, polarity (Ø), group, recording input and arm, or input monitoring of a track.",
                    { { "track", trackRef }, { "gain_db", prop ("number", "Fader in dB") }, { "pan", prop ("number", "-1 (left) .. 1 (right)") },
                      { "width", prop ("number", "Stereo width -1 .. 1: 1 (default) as is, 0 mono, -1 channels swapped") },
                      { "mute", prop ("boolean", "") }, { "solo", prop ("boolean", "") }, { "name", prop ("string", "") },
                      { "mute_pre_sends", prop ("boolean", "true (default): the track's mute silences its pre-fader sends too. false: they keep sounding while it is muted") },
                      { "solo_isolate", prop ("boolean", "Other tracks' solo does not silence this track (its own mute still does)") },
                      { "solo_safe", prop ("boolean", "This track's solo cannot be changed, by a call, a group link or a scene recall") },
                      { "monitor", prop ("string", "Input monitoring of an audio track: \"off\" (default), \"auto\" (its input while the transport is stopped or a take records, else its clips) or \"in\" (always its input)") },
                      { "armed", prop ("boolean", "Armed for the window's REC (this server does not record): not a bus. In an active group that links arm, every member follows. Not an undo step on its own") },
                      { "input_left", prop ("integer", "The device input an audio track records on its left channel, from 0. Not an undo step on its own") },
                      { "input_right", prop ("integer", "The device input of its right channel, from 0, or -1 for a mono input (the left one on both sides)") },
                      { "colour", prop ("string", "\"#RRGGBB\" or \"auto\" (the palette by track index)") },
                      { "polarity", prop ("boolean", "Ø: both channels inverted at the track's source") },
                      { "group", prop ("integer", "Index of a group (from 0), or -1 for none") },
                      { "frozen", prop ("boolean", "Freeze (true) or unfreeze (false) the track") },
                      { "outputTrack", prop ("integer", "Target bus track index (-1 = Master)") },
                      { "sends", object ({ { "type", "array" },
                                           { "description", "Array of {targetTrack, levelDb, preFader, mute} sends (replaces track sends)" },
                                           { "items", object ({ { "type", "object" } }) } }) } }, { "track" }));
    list.add (tool ("add_plugin", "Puts a plugin (at its defaults) in a track's or master bus's chain.",
                    { { "track", chainTargetRef }, { "plugin", prop ("string", "Plugin name or the start of it") },
                      { "position", prop ("integer", "Place in the chain (default: the end)") },
                      { "point", prop ("string", "\"pre\" (default) or \"post\": before or after the track's fader and pan; the master chain has no insert point") },
                      { "sidechainTrack", prop ("integer", "Optional sidechain source track index (-1 = none)") } }, { "track", "plugin" }));
    list.add (tool ("remove_plugin", "Takes a plugin out of a chain, with its automation. With slot -1 it takes out the track's instrument; `automation_lanes_removed` then says how many of its lanes went with it.", { { "track", chainTargetRef }, { "slot", slotRef } }, { "track", "slot" }));
    list.add (tool ("move_plugin", "Moves a plugin to another place in the same chain.", { { "track", chainTargetRef }, { "from", prop ("integer", "") }, { "to", prop ("integer", "") } }, { "track", "from", "to" }));
    list.add (tool ("bypass_plugin", "Switches a plugin of a chain off or on.", { { "track", chainTargetRef }, { "slot", slotRef }, { "bypass", prop ("boolean", "") } }, { "track", "slot", "bypass" }));
    list.add (tool ("set_plugin_point", "Puts a plugin of a track's or bus's chain before the fader (\"pre\", the default) or after the fader and pan (\"post\"). "
                    "The chain keeps its order and slot numbers: the pre slots run in order, then the fader, then the post slots in order. Pre-fader sends tap "
                    "before the fader; post-fader sends, the output, the meter and sidechains follow the post slots. Not on the master chain, an instrument or a frozen track.",
                    { { "track", chainTargetRef }, { "slot", slotRef }, { "point", prop ("string", "\"pre\" or \"post\"") } }, { "track", "slot", "point" }));
    list.add (tool ("set_plugin_wet", "Sets the wet/dry mix (0.0 = dry, 1.0 = wet) and/or sidechain source of a plugin in a chain.",
                    { { "track", chainTargetRef }, { "slot", slotRef },
                      { "wet", prop ("number", "0.0 (dry) .. 1.0 (wet)") },
                      { "sidechainTrack", prop ("integer", "Optional sidechain source track index (-1 = none)") } },
                    { "track", "slot" }));
    list.add (tool ("route_sidechain", "Keys a plugin of a track's chain from another track's signal (its sidechain input), or clears it with \"none\" or -1. "
                    "Refused, and nothing changes, when the plugin has no sidechain input or is not installed, the source is the track itself, a cycle, or the track is frozen. One undo step.",
                    { { "track", chainTargetRef }, { "slot", slotRef },
                      { "source", trackRef } },
                    { "track", "slot", "source" }));
    list.add (tool ("set_chain", "Replaces a track's or master bus's chain with these plugins (at their defaults), in order.",
                    { { "track", chainTargetRef }, { "plugins", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) } }, { "track", "plugins" }));
    list.add (tool ("copy_chain", "Gives other tracks the same chain, with the same settings and sidechain sources, as one track. A source that would be the target itself or make a loop is left off there and named in `sidechains_dropped`.",
                    { { "from_track", trackRef }, { "to_tracks", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) } }, { "from_track", "to_tracks" }));
    list.add (tool ("list_parameters", "The settings of a plugin: id, name, value (0..1), default (0..1) and the text the plugin shows. Use 'query' (substring of id or name) or 'changed_only' to keep context small on large plugins.",
                    { { "track", chainTargetRef }, { "slot", slotRef },
                      { "query", prop ("string", "Optional case-insensitive substring match against parameter id or name") },
                      { "changed_only", prop ("boolean", "true: return only parameters whose value differs from default") } }, { "track", "slot" }));
    list.add (tool ("set_parameter", "Sets one setting, by its value (0..1) or by text.",
                    { { "track", chainTargetRef }, { "slot", slotRef }, { "parameter", prop ("string", "id, name or number from list_parameters") },
                      { "value", prop ("number", "0..1") }, { "text", prop ("string", "As the plugin shows it, e.g. '-3.0 dB'") } }, { "track", "slot", "parameter" }));
    list.add (tool ("list_presets", "The presets of a plugin, where it has any: the factory ones ('presets'), and those the user saved in it when it is a plugin of the suite ('user_presets').", { { "track", chainTargetRef }, { "slot", slotRef } }, { "track", "slot" }));
    list.add (tool ("load_preset", "Loads a preset into a plugin (it replaces the plugin's settings): a factory one by name or number, or one the user saved, by name. A user preset sets what its file holds and leaves the rest (a listening switch, the host's bypass) as it is, named in 'not_in_preset'.", { { "track", chainTargetRef }, { "slot", slotRef }, { "preset", prop ("string", "Name, or the number of a factory preset") }, { "user", prop ("boolean", "true: only the user's own presets; false: only the factory ones. Left out: a factory name first, then the user's") } }, { "track", "slot", "preset" }));
    list.add (tool ("get_plugin_state", "A plugin's complete state (every setting, and what the plugin keeps besides) as base64 text, to keep or to hand to set_plugin_state.", { { "track", chainTargetRef }, { "slot", slotRef } }, { "track", "slot" }));
    list.add (tool ("set_plugin_state", "Restores a state from get_plugin_state into a plugin of the same kind (it replaces all the plugin's settings).",
                    { { "track", chainTargetRef }, { "slot", slotRef }, { "state", prop ("string", "Base64 text from get_plugin_state") } }, { "track", "slot", "state" }));
    list.add (tool ("plugin_notes", "What Olympus is for and not for (the GUIDE text), and the notes it gives about this session (warnings first).", {}));
    list.add (tool ("render_stems", "Writes one WAV per audible track (after its chain and fader, aligned to the audio) and mix.wav, into a folder. Earlier files of the same names are replaced when the whole render succeeded; a file the session uses (a clip, a frozen track, the undo history, the clipboard or a snapshot) is refused, not replaced, and nothing is written.",
                    { { "folder", prop ("string", "Absolute path of the folder (made if needed)") }, { "tail_seconds", prop ("number", "Extra time at the end for tails; default 0") },
                      { "mix", prop ("boolean", "Also write mix.wav; default true") }, { "bits", prop ("integer", "16, 24 or 32 (float, default)") } }, { "folder" }));
    list.add (tool ("export_mix", "Writes the mix as named, measured files: a profile (float, master_24, cd_16, streaming) sets the bit depth, dither and level target, and each can be overridden. The session is rendered once as float, cut into 'ranges' (one file each, named by the range; without ranges one file, mix.wav), set to 'normalise_to' (integrated loudness in LUFS, never past the true-peak ceiling, or a true peak), quantised (dither only when asked) and written; every file is measured again from disk and its 'analysis' (integrated and short-term loudness, range, true peak, sample peak, clipped samples) comes back with the 'gain_db' applied. Nothing is written unless every file can be: a refusal says why and what would work, and a failure leaves the folder as it was. dry_run lists the files and ranges without rendering.",
                    { { "folder", prop ("string", "Absolute path of the folder (made if needed); a file of the same name is replaced, but one the session uses (a clip, a frozen track, the undo history, the clipboard or a snapshot) is refused and nothing is written") },
                      { "profile", prop ("string", "float, master_24 (default), cd_16, streaming, or one saved with set_export_profile") },
                      { "bits", prop ("integer", "16, 24 or 32 (float): overrides the profile") },
                      { "format", prop ("string", "\"wav\" (default), \"flac\" or \"aiff\"; FLAC and AIFF hold 16 or 24 bits") },
                      { "channels", prop ("string", "\"stereo\" (default) or \"mono\" (left and right averaged; the file is measured as played on two speakers)") },
                      { "dither", prop ("boolean", "Triangular dither at 16 or 24 bits: overrides the profile; off is byte-identical to no dither") },
                      { "normalise_to", object ({ { "type", "object" }, { "description", "One of {lufs: -14} (integrated loudness, BS.1770-4) or {true_peak_db: -1}; overrides the profile" } }) },
                      { "ceiling_db", prop ("number", "True-peak ceiling in dBTP for a loudness target; default -1. A target that would pass it stops at it and 'limited_by_ceiling' says so") },
                      { "sample_rate", prop ("integer", "44100, 48000, 88200, 96000, 176400 or 192000 Hz; default the session's") },
                      { "stems", prop ("boolean", "true: also every audible track as a file in the folder 'stems', the whole length, with the same format, rate and bits, but no master gain and no level target") },
                      { "tail_seconds", prop ("number", "Extra time at the end for tails, 0 to 60; default 0") },
                      { "ranges", object ({ { "type", "array" }, { "description", "[{name?, start_seconds, end_seconds}], at most 64, each a file of its own; times are in the mix, with the tail" },
                                            { "items", object ({ { "type", "object" } }) } }) },
                      { "dry_run", prop ("boolean", "true: list the files and ranges, render and write nothing") } }, { "folder" }));
    list.add (tool ("set_export_profile", "Keeps the settings of an export under a name, for export_mix ('profile') and the window's Export dialog; a saved profile of that name is replaced. Everything but the folder, the ranges and the tail is in it. 'delete': true forgets it. It is in the settings file, not in the project, so it is no undo step. Answers with all the saved profiles.",
                    { { "name", prop ("string", "The profile's name, 1 to 60 characters") },
                      { "delete", prop ("boolean", "true: forget the profile of that name") },
                      { "profile", prop ("string", "The profile to start from: float, master_24 (default), cd_16, streaming or a saved one; the rest overrides it") },
                      { "bits", prop ("integer", "16, 24 or 32 (float)") },
                      { "format", prop ("string", "\"wav\", \"flac\" or \"aiff\"") },
                      { "channels", prop ("string", "\"stereo\" or \"mono\"") },
                      { "dither", prop ("boolean", "Triangular dither at 16 or 24 bits") },
                      { "normalise_to", object ({ { "type", "object" }, { "description", "One of {lufs: -14} or {true_peak_db: -1}" } }) },
                      { "ceiling_db", prop ("number", "True-peak ceiling in dBTP for a loudness target") },
                      { "sample_rate", prop ("integer", "As for export_mix") },
                      { "stems", prop ("boolean", "As for export_mix") } }, { "name" }));
    list.add (tool ("analyze_audio",
                    "DSP mixing and mastering analysis (BS.1770-4 LUFS, true peak, LRA, crest/PLR, 1/6-oct tonal balance vs target curve, resonance rings, 4-10 kHz harshness, stereo correlation/mono loss, inter-track masking, and plugin recommendations). Analyzes the session mix and stems by default, or a specific 'track' or audio 'file'.",
                    { { "track", trackRef },
                      { "file", prop ("string", "Optional absolute path of an audio file to analyze directly") },
                      { "target", prop ("string", "Tonal target curve, the ones Themis shows: modern_pop (default), electronic (its EDM / Club), rock, acoustic (its Acoustic / Jazz), flat") },
                      { "target_lufs", prop ("number", "Target integrated loudness in LUFS (default -14.0)") },
                      { "start_seconds", prop ("number", "Measure only from here (default 0), for one section of the song") },
                      { "length_seconds", prop ("number", "How much to measure, 0.1 s or more (default to the end)") },
                      { "spectrum_curve", prop ("boolean", "true: also the whole spectrum in 1/6 octaves beside the target, as [hz, measured_db, target_db] rows ('spectrum.curve'); default false") } }));

    // listening, for an agent that cannot hear (ListenTools.h): words first, numbers behind them; nothing is changed
    list.add (tool ("describe_arrangement",
                    "Hears how the song moves over time: its sections (from the markers when there are two or more, else found where the sound changes), and for each the loudness, attacks per bar, frequency balance, width, which tracks play, and in words what changed from the section before ('3.1 dB louder, Drums enters, brighter'); a map of each track's bars; and notes on what a listener would miss (no contrast, a long stretch without change, parts that never rest, an empty band). Use it before and after changing an arrangement, or with 'file' to learn how a reference is built.",
                    { { "file", prop ("string", "Optional audio file to describe instead of the session") },
                      { "bpm", prop ("number", "With 'file': its tempo. Left out, it is estimated") },
                      { "beats_per_bar", prop ("integer", "With 'file': beats in a bar (default 4)") } }));
    list.add (tool ("describe_harmony",
                    "The key, the chords with their degrees (i, VI, V) and how long each lasts, whether they go round in a loop, each part's range, notes outside the key with where they are, parts that hold notes a semitone apart, and close notes that blur in the bass. Read from the notes of the MIDI tracks when there are any (tracks named like drums are left out), else from the sound of the mix; with 'file' or 'track' from that audio.",
                    { { "tracks", object ({ { "type", "array" }, { "items", object ({}) }, { "description", "Optional MIDI tracks to read (numbers or names)" } }) },
                      { "track", prop ("string", "Optional track to read by its sound instead of the MIDI notes") },
                      { "file", prop ("string", "Optional audio file to read the chords from") },
                      { "per", prop ("string", "How often a chord may change: bar (default), half_bar or beat") },
                      { "bpm", prop ("number", "With 'file': its tempo. Left out, it is estimated") },
                      { "beats_per_bar", prop ("integer", "With 'file': beats in a bar (default 4)") } }));
    list.add (tool ("describe_sound",
                    "What one sound is like, for sound design without ears: plays one note of a MIDI track's instrument and chain on a fresh copy (the session is not touched), or reads one sound from a 'file', and answers in words and numbers: attack, whether it holds or dies away, release, tuning against the played note, first ten harmonics, brightness at the start, middle and end, noise, vibrato, tremolo and width. Change a parameter, call it again, and compare; or describe a sample and match a patch to it.",
                    { { "track", prop ("string", "MIDI track (number from 0, or name)") },
                      { "note", prop ("string", "Note to play, 0-127 or a name (default C4, 60)") },
                      { "velocity", prop ("integer", "1-127 (default 100)") },
                      { "hold_seconds", prop ("number", "How long the note is held, 0.02-8 (default 1)") },
                      { "with_chain", prop ("boolean", "Through the track's plugins (default true) or the instrument alone (false)") },
                      { "file", prop ("string", "An audio file instead of a track") },
                      { "start_seconds", prop ("number", "With 'file': where the sound starts") },
                      { "length_seconds", prop ("number", "With 'file': how much of it to read (at most 15)") } }));
    list.add (tool ("measure_plugin",
                    "What a plugin or a whole chain does to sound with the settings it has now, measured on a fresh copy with test signals: tone (gain in 15 bands), level curve and ratio, attack and release, harmonics added, stereo width, echo times, reverb decay, latency and own noise, summed up in words. Give 'track' and 'slot' for one plugin, 'track' alone for the chain, 'master' for the bus, or 'plugin' (and 'preset') to try one that is not in the session. A plugin's side input is not fed.",
                    { { "track", chainTargetRef }, { "slot", prop ("string", "Position in the chain (from 0) or the plugin's name; left out, the whole chain") },
                      { "plugin", prop ("string", "An installed plugin to measure without adding it") }, { "preset", prop ("string", "With 'plugin': the preset to load first (name or number)") },
                      { "level_dbfs", prop ("number", "Level of the noise used for tone and width (default -18)") } }));
    list.add (tool ("compare_audio",
                    "What changed from A to B with their loudness matched, because the louder of two always seems better: balance per band, punch, contrast, width and how large the difference is, in words and numbers. Give 'snapshot' to compare a saved snapshot (A) with the session now (B), the mix or one 'track'; or 'file_a' and 'file_b'; or 'file_a' alone (a reference) against the session mix.",
                    { { "snapshot", prop ("string", "A snapshot from list_snapshots: A is the snapshot, B is the session now") },
                      { "track", prop ("string", "With 'snapshot': compare this track instead of the mix") },
                      { "file_a", prop ("string", "Audio file A, for example a reference") },
                      { "file_b", prop ("string", "Audio file B; left out, the session mix") } }));
    list.add (tool ("view_audio",
                    "A picture of the sound: the waveform and a spectrogram (time to the right, pitch up, brighter is louder) with bar numbers or markers, as a PNG image. For a model that can see: held notes, drum patterns, build-ups, gaps, hum, resonances, echoes and reverb show. Look at a few bars at a time for detail.",
                    { { "track", trackRef }, { "file", prop ("string", "An audio file instead of the session") },
                      { "start_seconds", prop ("number", "Where the picture starts (default 0)") },
                      { "length_seconds", prop ("number", "How much it shows (default to the end)") } }));

    list.add (tool ("describe_mix",
                    "The balance of the mix, track by track, for mixing without ears: how loud each track is while it plays and against all the others together (also per section, when there are markers), how steady it is, where it stands (pan, width), how much of it stands clear of the rest and, if not, what covers it, at which frequencies and at which bar. Parts are compared moment by moment, so two that take turns do not count as covering each other, and panned parts are judged in the ear where they are clearest. Use it before and after setting faders, pans and EQ: a lead that is 30 % clear is buried. Heard after the tracks' chains and faders, before their buses and the master.",
                    { { "start_seconds", prop ("number", "Only from here (default 0)") }, { "length_seconds", prop ("number", "How much (default to the end)") } }));
    list.add (tool ("describe_chain",
                    "What each plugin of a track, a bus or the master does to this song while it plays through it: how many dB it turns down typically and at most, at which bars and for how much of the time, whether it follows the loud or the quiet moments or a side input, which bands move, the fixed change of tone, level, peaks in and out, width, and what rings on. The gain-reduction meter of every plugin, for one that cannot see it; it works with any plugin. Says so when a plugin changes nothing. Use it after setting a compressor, limiter, de-esser, gate or side-chain; measure_plugin says what the plugin does to test signals instead.",
                    { { "track", object ({ { "description", "Track or bus (number or name), or 'master' (default)" } }) },
                      { "start_seconds", prop ("number", "Only from here (default 0)") }, { "length_seconds", prop ("number", "How much (default to the end)") } }));
    list.add (tool ("measure_over_time",
                    "The numbers of a mix, a track or a file step by step (one row per bar, or per 'every_seconds'): loudness, true peak, crest, the six bands, width, phase and attacks; then the moments that matter: the five highest true peaks with their time (what a limiter would catch), loudest and quietest, where a band jumps out, clips, turns out of phase or falls silent. analyze_audio gives one average for the song; this says where. Use it to place automation, to find what drives a limiter, and to check a master did not flatten the sections.",
                    { { "track", trackRef }, { "file", prop ("string", "An audio file instead of the session") },
                      { "every_bars", prop ("integer", "Session only: bars per row, 1-64 (default 1)") }, { "every_seconds", prop ("number", "Seconds per row, 0.1-600 (a file: default 2)") },
                      { "start_seconds", prop ("number", "Only from here (default 0)") }, { "length_seconds", prop ("number", "How much (default to the end)") } }));
    list.add (tool ("describe_rhythm",
                    "The timing and feel of the parts: for each track its grid (eighths, triplets, sixteenths), how many ms it sits ahead of or behind it and how much it scatters, swing, the pattern of a bar as one mark per sixteenth, and how even its accents are; then which parts hit together and by how many ms one is late against the other (kick and bass). MIDI tracks are read from their notes, audio tracks from their attacks. With 'file': the feel of a reference. Use it before quantising (conform_to_tempo, transform_notes) and when writing a part that should lock to another.",
                    { { "tracks", object ({ { "type", "array" }, { "items", object ({}) }, { "description", "Optional tracks to read (numbers or names); left out, all that are heard" } }) },
                      { "file", prop ("string", "An audio file instead of the session") },
                      { "bpm", prop ("number", "With 'file': its tempo. Left out, it is estimated and fitted to the attacks") }, { "beats_per_bar", prop ("integer", "With 'file': beats in a bar (default 4)") },
                      { "start_seconds", prop ("number", "Only from here (default 0)") }, { "length_seconds", prop ("number", "How much (default to the end)") } }));

    // the timeline: a position is given as seconds or as beats (quarter notes from the start), exactly one of the two
    const auto pos = [] (const char* what) { return prop ("number", what); };
    const auto clipRef = prop ("integer", "Clip number on the track (from 0)");
    const auto clipKind = prop ("string", "\"audio\" or \"midi\": which clips 'clip' counts. Left out: the MIDI clips of a track that holds no audio clip, else the audio clips");
    const auto markerRef = prop ("integer", "Marker number (from 0, in time order: see project_info)");
    list.add (tool ("add_clip", "Places a clip of an audio file on a track, at a position on the timeline. The file is read into the session (the first file sets its rate).",
                    { { "track", trackRef }, { "file", prop ("string", "Absolute path of the audio file") },
                      { "start_seconds", pos ("Where the clip begins, in seconds from the start") }, { "start_beats", pos ("Where the clip begins, in quarter notes from the start") },
                      { "offset_seconds", pos ("Where in the file it begins, in seconds (default 0)") },
                      { "length_seconds", pos ("How long it plays, in seconds (default: to the end of the file)") } }, { "track", "file" }));
    list.add (tool ("add_midi_clip", "Makes an empty MIDI clip on a MIDI track (add_track kind 'midi'); add_notes, step_sequence and add_controllers fill it. Its number is in the answer ('clip'). One undo step.",
                    { { "track", trackRef }, { "name", prop ("string", "Default: MIDI and a number") },
                      { "start_seconds", pos ("Where the clip begins, in seconds (default 0)") }, { "start_beats", pos ("Where the clip begins, in quarter notes") },
                      { "length_beats", pos ("How long it is, in quarter notes (default: one bar)") }, { "length_seconds", pos ("How long it is, in seconds") } }, { "track" }));
    list.add (tool ("duplicate_clip", "Copies an audio or MIDI clip, right after its end on the same track, with everything it holds. The copy's number is in the answer ('clip'). One undo step.",
                    { { "track", trackRef }, { "clip", clipRef }, { "kind", clipKind } }, { "track", "clip" }));
    list.add (tool ("relink_clip", "Points an audio clip whose file is missing at another file, and with it every clip that misses the same file; 'relinked' says how many. Refused for a clip that has its audio. One undo step.",
                    { { "track", trackRef }, { "clip", clipRef }, { "file", prop ("string", "Absolute path of the audio file") } }, { "track", "clip", "file" }));
    list.add (tool ("move_clip", "Moves a clip along its track, or to another track (appended there) with to_track; a MIDI clip moves to MIDI tracks only, and takes no ripple. With ripple: the clip stays on its track, and the audio and MIDI clips of ripple_tracks (or of its track) that start at or after its old end move by the same amount. Markers, the loop, the punch and automation do not move.",
                    { { "track", trackRef }, { "clip", clipRef }, { "to_track", trackRef },
                      { "start_seconds", pos ("The new start, in seconds") }, { "start_beats", pos ("The new start, in quarter notes") },
                      { "ripple", prop ("boolean", "true: shift the later clips of ripple_tracks along with it (default false)") },
                      { "ripple_tracks", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) },
                      { "kind", clipKind },
                      { "dry_run", prop ("boolean", "With ripple, or on a MIDI clip: true reports and changes nothing (no undo step)") } }, { "track", "clip" }));
    list.add (tool ("split_clip", "Cuts a clip in two at a position inside it. The left piece keeps its number; the right piece is the next one.",
                    { { "track", trackRef }, { "clip", clipRef }, { "at_seconds", pos ("Where to cut, in seconds") }, { "at_beats", pos ("Where to cut, in quarter notes") } },
                    { "track", "clip" }));
    list.add (tool ("trim_clip", "Moves the left and/or the right edge of a clip; the audio stays where it is on the timeline. An edge stops where the clip's audio does. On a MIDI clip the notes stay where they are on the timeline, and those before a new left edge go. A start at or past the end (the new one when it is given) is refused and changes nothing.",
                    { { "track", trackRef }, { "clip", clipRef },
                      { "start_seconds", pos ("New left edge, in seconds") }, { "start_beats", pos ("New left edge, in quarter notes") },
                      { "end_seconds", pos ("New right edge, in seconds") }, { "end_beats", pos ("New right edge, in quarter notes") }, { "kind", clipKind } }, { "track", "clip" }));
    list.add (tool ("stretch_clip", "Stretches a clip in time and/or shifts its pitch, without changing where it starts in the file. Give at most one length: 'ratio' (of the source's length), 'length_seconds' (how long the clip plays), or 'from_bpm' with 'to_bpm' (the ratio is from / to). With none, the length stays and only pitch or quality change. The warp is kept only when no length is given. One undo step; dry_run reports the lengths and changes nothing.",
                    { { "track", trackRef }, { "clip", clipRef }, { "ratio", prop ("number", "New length over the source's length, 0.25 to 4") },
                      { "length_seconds", prop ("number", "Wanted length of the clip as it plays, in seconds") },
                      { "from_bpm", prop ("number", "Tempo the source is at (with to_bpm)") }, { "to_bpm", prop ("number", "Tempo the clip should play at (with from_bpm)") },
                      { "pitch_semitones", prop ("number", "Pitch shift in semitones, -24 to +24") },
                      { "quality", prop ("string", "\"high\" (the default setting) or \"fast\"") },
                      { "dry_run", prop ("boolean", "true: report the lengths, change nothing (no undo step)") } }, { "track", "clip" }));
    list.add (tool ("set_clip_effects", "Renders a chain of plugins onto a clip: the clip's ORIGINAL file goes through the plugins in order (fresh instances, the plugins' latency taken off so the output lines up), and the clip plays the rendered WAV written beside the project. Each plugin is a name, or an object with 'plugin' and 'state' (the base64 that get_plugin_state gives). Applying again renders from the original, so the chain does not stack; plugins: [] restores the original file. A stretched clip keeps its stretch. Its position, length, fades and gain line do not move. One undo step; dry_run resolves the plugins and reports the output length and changes nothing. Not for a MIDI, bus or frozen track.",
                    { { "track", trackRef }, { "clip", clipRef },
                      { "plugins", prop ("array", "Plugins in order: each a name, or {\"plugin\": name, \"state\": base64} (at most 64; [] restores the original)") },
                      { "dry_run", prop ("boolean", "Resolve the plugins and report the output; write nothing, no undo step (default false)") } }, { "track", "clip", "plugins" }));
    list.add (tool ("detect_transients", "Lists the transients (note or drum onsets) inside the part a clip plays, each as a timeline position in samples, seconds, and bar and beat. Read only.",
                    { { "track", trackRef }, { "clip", clipRef }, { "sensitivity", prop ("number", "0 to 1, higher finds more onsets (default 0.5)") } }, { "track", "clip" }));
    list.add (tool ("strip_silence", "Cuts the silent parts out of a clip: one clip per sounding region, each at its own place on the timeline, with short fades at the cut edges. Refused when the clip is silent throughout. A clip with nothing to cut is left as it is. One undo step; dry_run lists the regions and changes nothing.",
                    { { "track", trackRef }, { "clip", clipRef }, { "threshold_db", prop ("number", "Level below which it is silent, -120 to 0 dB (default -50)") },
                      { "min_silence_ms", prop ("number", "Silent gaps shorter than this are kept (default 200)") },
                      { "pad_ms", prop ("number", "Sound kept before and after each region (default 10)") },
                      { "fade_ms", prop ("number", "Fade at each cut edge (default 5)") },
                      { "dry_run", prop ("boolean", "true: list the regions, change nothing (no undo step)") } }, { "track", "clip" }));
    list.add (tool ("conform_to_tempo", "Warps the unmuted audio clips of a track so that their transients land on the nearest line of a grid. A transient within 10 ms of a clip's start moves the clip. Transients that cannot be placed (a stretch outside 0.25 to 4, or a grid line not after the previous one) are skipped and listed with the reason. Every clip is checked before any changes; all clips are one undo step. dry_run lists the plan and changes nothing.",
                    { { "track", trackRef }, { "grid", prop ("string", "Grid: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\" or \"1/32\" (default the snap grid)") },
                      { "sensitivity", prop ("number", "0 to 1, higher finds more transients (default 0.5)") },
                      { "dry_run", prop ("boolean", "true: list the plan, change nothing (no undo step)") } }, { "track" }));
    list.add (tool ("delete_clip", "Removes an audio or MIDI clip from its track (a MIDI clip takes no ripple). With ripple: the audio and MIDI clips of ripple_tracks (or of its track) that start at or after its end move earlier by its length; a clip that starts before the end stays. Markers, the loop, the punch and automation do not move.",
                    { { "track", trackRef }, { "clip", clipRef },
                      { "ripple", prop ("boolean", "true: shift the later clips of ripple_tracks back by its length (default false)") },
                      { "ripple_tracks", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) },
                      { "kind", clipKind },
                      { "dry_run", prop ("boolean", "With ripple, or on a MIDI clip: true reports and changes nothing (no undo step)") } }, { "track", "clip" }));
    list.add (tool ("set_clip", "Gain, fades, mute or name of a clip (give any of them). On a MIDI track the clip is a MIDI clip: it takes 'mute', 'name' and 'lock'. A muted clip is silent in playback and renders, and left out of a track or project export.",
                    { { "track", trackRef }, { "clip", clipRef }, { "gain_db", prop ("number", "Clip gain in dB, -100 to +24") },
                      { "fade_in_seconds", pos ("Fade in from silence, in seconds") }, { "fade_out_seconds", pos ("Fade out to silence, in seconds") },
                      { "mute", prop ("boolean", "") }, { "name", prop ("string", "") },
                      { "lock", prop ("string", "\"beats\": the start stays on its beat when the tempo changes (the sample moves with the map); \"samples\": it stays where it is in samples (the default)") },
                      { "gain_envelope", object ({ { "type", "array" },
                                                   { "description", "The clip's gain line, replacing the whole line: [[seconds_from_clip_start, db], ...], each db -60 to +12, linear in dB between the points and held at the ends. [] clears it." },
                                                   { "items", object ({ { "type", "array" } }) } }) },
                      { "layer", prop ("string", "'top' raises the clip above the others on its track, 'bottom' lowers it below them") }, { "kind", prop ("string", "\"audio\" or \"midi\": which clips 'clip' counts. Left out: the MIDI clips of a MIDI track, the audio clips of any other") } }, { "track", "clip" }));
    list.add (tool ("set_automation_mode", "The mode of an automation lane (created if missing; a plugin slot that does not exist is refused): read plays it; touch records while the control is held; latch records from the first touch until playback stops and holds the last value; write records from the start of a pass until playback stops, then the lane becomes touch. Writing needs live playback in the window: this server cannot play, so it only sets the mode, and the window writes the points while the transport plays.",
                    { { "track", trackRef }, { "target", prop ("string", "\"volume\", \"pan\" or \"plugin:<slot>:<param>\"") },
                      { "mode", prop ("string", "read, touch, latch or write") } }, { "track", "target", "mode" }));
    list.add (tool ("get_automation", "A track's automation lanes: each one's target, name, whether it is on, its mode, its point count and its points as rows (index, seconds, beats, value 0..1, curve, and what the value stands for: dB for the volume, -1..1 for the pan). 'limit' counts the points of all lanes together; to page a long lane give 'target' and 'offset'. Changes nothing.",
                    { { "track", trackRef }, { "target", prop ("string", "One lane: \"volume\", \"pan\" or \"plugin:<slot>:<param>\" (slot -1: the instrument); default: all") },
                      { "offset", prop ("integer", "With 'target': first point to return; default 0") }, { "limit", prop ("integer", "Most points in the answer; default 500, at most 2000") },
                      { "lane_offset", prop ("integer", "Without 'target': first lane to return; default 0 (at most 200 a call)") } }, { "track" }));
    list.add (tool ("set_automation", "Edits one automation lane in one undo step: 'points' replaces all its points (the lane is made if it is missing; [] leaves it empty), 'enabled' switches it on or off, 'delete' true removes it. At most 5000 points; one bad point refuses the call.",
                    { { "track", trackRef }, { "target", prop ("string", "\"volume\", \"pan\" or \"plugin:<slot>:<param>\" (slot -1: the instrument)") },
                      { "points", object ({ { "type", "array" }, { "description", "[{at_seconds or at_beats, value 0..1, curve?}]; the volume also takes 'db' (-100 to 12) and the pan 'pan' (-1 to 1) instead of 'value'; curve to the next point: \"linear\" (default), \"step\" or \"smooth\"" }, { "items", object ({ { "type", "object" } }) } }) },
                      { "enabled", prop ("boolean", "false: the lane keeps its points and is not played") }, { "delete", prop ("boolean", "true: remove the lane and its points (alone, without 'points' or 'enabled')") } }, { "track", "target" }));
    list.add (tool ("set_instrument", "Sets the instrument plugin of a MIDI track, in place of the one it has or of the built-in synth. The automation of the instrument before goes with it: 'automation_lanes_removed' says how many lanes. remove_plugin and bypass_plugin with slot -1 remove and bypass it. One undo step.",
                    { { "track", trackRef }, { "plugin", prop ("string", "Plugin name or the start of it (list_plugins)") } }, { "track", "plugin" }));
    list.add (tool ("comp_take", "Comps a range out of a take (a clip of a take group, from record): a new clip of the take's audio from start to end, on top of the track, so it plays there with the layering's crossfade at its edges. The range must lie inside the take and be at least 1 ms. One undo step.",
                    { { "track", trackRef }, { "clip", clipRef },
                      { "start_seconds", pos ("Where the range begins, in seconds") }, { "start_beats", pos ("Where the range begins, in quarter notes") },
                      { "end_seconds", pos ("Where the range ends, in seconds") }, { "end_beats", pos ("Where the range ends, in quarter notes") } }, { "track", "clip" }));
    list.add (tool ("promote_take", "Puts a take on top of its track, so it plays where it lies (a comp cannot be promoted: promote the take it came from). One undo step.",
                    { { "track", trackRef }, { "clip", clipRef } }, { "track", "clip" }));
    list.add (tool ("list_playlists", "The playlists of a track: each one's name, whether it plays, its clip and MIDI clip counts and where its clips end (seconds). A track with none has one, 'Playlist 1', and it plays.",
                    { { "track", trackRef } }, { "track" }));
    list.add (tool ("new_playlist", "Makes a playlist of a track and plays it: a copy of the playing clips ('current', the default) or none ('empty'). The name is unique on the track; left out, it is the smallest free 'Playlist N'. One undo step.",
                    { { "track", trackRef }, { "name", prop ("string", "Name for the new playlist, unique on the track (left out: the next free 'Playlist N')") },
                      { "from", prop ("string", "'current' (a copy of the playing clips, the default) or 'empty'") } }, { "track" }));
    list.add (tool ("switch_playlist", "Plays another playlist of a track; the clips of the one that plays are kept in it. One undo step.",
                    { { "track", trackRef }, { "name", prop ("string", "The playlist's name") } }, { "track", "name" }));
    list.add (tool ("rename_playlist", "Renames a playlist, the one that plays too. One undo step.",
                    { { "track", trackRef }, { "name", prop ("string", "The playlist's current name") }, { "new_name", prop ("string", "The new name, unique on the track") } },
                    { "track", "name", "new_name" }));
    list.add (tool ("delete_playlist", "Deletes a playlist that does not play, with its clips (undo gets them back). The one that plays cannot be deleted. One undo step.",
                    { { "track", trackRef }, { "name", prop ("string", "The playlist's name") } }, { "track", "name" }));
    list.add (tool ("list_scenes", "The mixer scenes of the project, in the order they were saved: each one's name, track count and master gain.", {}));
    list.add (tool ("save_scene", "Saves the mix as it is now as a named scene in the project: the master gain and master plugin bypasses; each track's fader, pan, stereo width, mute, solo, sends and plugin bypasses; each group's VCA offset. No plugin settings, clips or automation. Names are unique in any case; at most 100 scenes. One undo step.",
                    { { "name", prop ("string", "The scene's name") },
                      { "overwrite", prop ("boolean", "true: replace the scene of this name (default false)") } }, { "name" }));
    list.add (tool ("recall_scene", "Puts a scene back on the mix, one undo step. 'changes' lists what differs (from the mix as it was to the scene), 'skipped' what was not restored and why (a slot or a MIDI track's instrument that now holds another plugin or none, a frozen track's chain or instrument, a send or a group that is gone); a recorded track's sends become the scene's, so a send that is skipped (a feedback cycle, a bus that is gone) is not on the track afterwards, while the fader and the rest stay as recalled. 'automation' the lanes that play over or beside recalled values. Tracks added after the save are not touched. dry_run reports the same and changes nothing.",
                    { { "scene", prop ("string", "The scene's name") },
                      { "dry_run", prop ("boolean", "true: report, change nothing (no undo step)") } }, { "scene" }));
    list.add (tool ("diff_scenes", "What differs from scene 'a' to scene 'b', or, with 'b' left out, from 'a' to the mix as it is now: one entry per difference (track, where, field, from, to) with a sentence. Changes nothing.",
                    { { "a", prop ("string", "A scene's name") }, { "b", prop ("string", "Another scene's name; left out, the current mix") } }, { "a" }));
    list.add (tool ("delete_scene", "Removes a scene from the project. The mix does not change. One undo step.",
                    { { "scene", prop ("string", "The scene's name") } }, { "scene" }));
    list.add (tool ("rename_scene", "Gives a scene another name; one that another scene has, in any case, is refused. One undo step.",
                    { { "scene", prop ("string", "The scene's name now") }, { "new_name", prop ("string", "Its new name") } }, { "scene", "new_name" }));
    list.add (tool ("set_layering", "Layered clips: on, an upper clip covers the clips under it with equal-power crossfades at its edges; off, the clips are summed as in version 3 and older projects. Also the crossfade length.",
                    { { "layered", prop ("boolean", "true: layers and crossfades; false: the clips are summed") },
                      { "crossfade_ms", prop ("integer", "Crossfade length at an upper clip's edges, 0 to 2000 ms (default 10)") } }, {}));
    list.add (tool ("set_tempo", "Sets the tempo from a beat on (a tempo change takes effect at its beat; audio does not follow it, the grid does; a MIDI clip keeps its length in beats).",
                    { { "bpm", prop ("number", "20 to 300") }, { "beat", prop ("number", "Quarter note from the start where it takes effect (default 0: the whole project)") } }, { "bpm" }));
    list.add (tool ("get_tempo_map", "The tempo map: the tempo points (beat, bpm, ramp, and where each sits in ticks, samples and seconds), the meters (bar, beat, sample, time signature), the sample rate and the ticks per beat (1920).", {}));
    list.add (tool ("set_tempo_map", "Replaces the tempo points and/or the meters in one undo step. A value out of range is refused, never clamped, with the reason and the fix, and nothing changes: points strictly increasing in beat, the first at beat 0, bpm 20 to 300; meters strictly increasing in bar, the first at bar 1, numerator 1 to 32, denominator 1, 2, 4, 8, 16 or 32; at most 1000 of each. An omitted list is kept. Beat-locked clips, MIDI clips and markers move with their beats in the same step, and every MIDI clip, locked or not, keeps its length in beats; 'moves' lists each one that moves or changes length (kind clip, midi_clip or marker; track; clip or marker index; from_samples, to_samples; for a MIDI clip whose length changes from_length_samples, to_length_samples). dry_run checks and reports before and after, and the moves, without changing anything.",
                    { { "points", object ({ { "type", "array" }, { "description", "The whole tempo list: [{beat, bpm, ramp?}]; ramp glides linearly to the next point's bpm" },
                                            { "items", object ({ { "type", "object" } }) } }) },
                      { "meters", object ({ { "type", "array" }, { "description", "The whole meter list: [{bar, numerator, denominator}]" },
                                            { "items", object ({ { "type", "object" } }) } }) },
                      { "dry_run", prop ("boolean", "true: check and report, change nothing (no undo step)") } }, {}));
    list.add (tool ("convert_time", "Converts one position through the tempo map to bar and beat, beats, ticks, samples and seconds. Give exactly one of bar (1-based whole bar; with beat, the 1-based beat inside it, fractions allowed), beats, ticks, samples or seconds. Changes nothing.",
                    { { "bar", prop ("number", "1-based bar, a whole number") }, { "beat", prop ("number", "1-based beat inside the bar, fractions allowed; needs bar") },
                      { "beats", prop ("number", "quarter notes from the start of the project") }, { "ticks", prop ("number", "1920 per quarter note") },
                      { "samples", prop ("number", "samples at the session's rate") }, { "seconds", prop ("number", "seconds from the start") } }, {}));
    list.add (tool ("set_time_signature", "Sets the project's time signature.",
                    { { "numerator", prop ("integer", "Beats per bar, 1 to 32") }, { "denominator", prop ("integer", "1, 2, 4, 8, 16 or 32") } }, { "numerator", "denominator" }));
    list.add (tool ("add_marker", "Adds a named marker at a position. Its number is in the answer (added_index).",
                    { { "name", prop ("string", "Default: Marker") }, { "at_seconds", pos ("Where, in seconds") }, { "at_beats", pos ("Where, in quarter notes") },
                      { "lock", prop ("string", "\"beats\": the marker follows its beat when the tempo changes; \"samples\": it stays in samples (the default)") } }, {}));
    list.add (tool ("set_marker", "Moves, renames and/or locks a marker, one undo step. The markers are numbered in time order: 'marker' in the answer is its number afterwards.",
                    { { "marker", markerRef }, { "at_seconds", pos ("Where, in seconds") }, { "at_beats", pos ("Where, in quarter notes") }, { "name", prop ("string", "") },
                      { "lock", prop ("string", "\"beats\": the marker follows its beat when the tempo changes; \"samples\": it stays in samples") } }, { "marker" }));
    list.add (tool ("remove_marker", "Removes a marker.", { { "marker", markerRef } }, { "marker" }));
    list.add (tool ("set_grid", "The grid clips and notes snap to in the window, snapping on or off, and the metronome (heard in the window's playback, never in a render). Give at least one. The metronome is an undo step; the grid and snap are view settings, saved with the project.",
                    { { "grid", prop ("string", "\"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\" or \"1/32\"") }, { "snap", prop ("boolean", "") }, { "metronome", prop ("boolean", "") } }));
    list.add (tool ("get_monitor_chain", "The headphone correction the window plays through (its MONITOR strip), as last saved: the plugins in order, which are bypassed, and whether the whole chain is. It is this computer's, not the project's, and is in no render. Read only: the window owns the chain and would write over a change made here.", {}));
    list.add (tool ("set_loop", "Sets the loop: from start to end (the end must be after the start), on or off (default on).",
                    { { "start_seconds", pos ("in seconds") }, { "start_beats", pos ("in quarter notes") },
                      { "end_seconds", pos ("in seconds") }, { "end_beats", pos ("in quarter notes") }, { "on", prop ("boolean", "Default true") } }, {}));
    list.add (tool ("set_punch", "Sets the punch range: a take recorded with punch on is trimmed to start..end at the stop. Needs layered clips (the session must be layered, or the answer is the reason). The end must be after the start.",
                    { { "start_seconds", pos ("in seconds") }, { "start_beats", pos ("in quarter notes") },
                      { "end_seconds", pos ("in seconds") }, { "end_beats", pos ("in quarter notes") }, { "on", prop ("boolean", "Default true") } }, {}));
    list.add (tool ("set_master", "The master gain: applied to the playback and to mix.wav, never to the stems.",
                    { { "master_db", prop ("number", "-100 to +12 dB") } }, { "master_db" }));
    list.add (tool ("undo", "Undoes the last timeline edit (a clip, the mix, the master, the tempo, a marker, the loop, tracks, or plugins).", {}));
    list.add (tool ("redo", "Redoes the edit that undo took back.", {}));
    list.add (tool ("import_session", "Reads a session file into the open project: a DAWproject file (.dawproject, the open session format of several programs) or an .rpp text session (.rpp, plain text; its audio is referenced where it stands, a missing file is named in skipped, and FX chains, envelopes, sends and folders are named too) as ONE undo step: its audio tracks (with fader, pan and mute) and their audio clips (warp markers become a stretch of the clip, rendered before anything changes), its note tracks with their note clips (one MIDI clip per clip, notes as they are), the volume and pan automation of its tracks (points and their hold or line), its markers, and, only when the project has no tracks yet, its tempo and meter with their changes (before the first meter change the transport's meter runs); its audio is written into 'audio_folder' (default: NAME.import beside the file). Everything it cannot carry over is listed by name in 'skipped' (each name once, the first 500 and then 'and N more'): other automation, plugins, sends, track groups, what the master holds (the master makes no track), loops and fades of clips, disabled clips, audio clips on a note track, audio files outside the project file, a stretch outside 0.25 to 4, stretches past 4 GB of memory together, a tempo outside 20 to 300 bpm, a meter change off the bar line. dry_run reads the file and reports what would come in and what would not, writing nothing; it does not read the audio, so a file that cannot be read, a clip longer than its audio and the 4 GB limit are told only by the import. Not for a project made by Olympus: use open_project for that.",
                    { { "path", prop ("string", "Absolute path of a .dawproject or .rpp file") },
                      { "audio_folder", prop ("string", "Folder for the audio of the file (default NAME.import beside it)") },
                      { "dry_run", prop ("boolean", "true: report what would come in and what would not; write nothing") } }, { "path" }));
    list.add (tool ("import_midi", "Reads a Standard MIDI File (type 0 or 1, in beats) into the timeline as one undo step: one new MIDI track per track of the file, or, with 'track', all its notes into one clip on that MIDI track.",
                    { { "path", prop ("string", "Absolute path, or relative to the working directory, of a .mid file") },
                      { "track", prop ("string", "A MIDI track (number from 0 or name): put the notes in one clip on it. Default: new tracks") },
                      { "at_seconds", pos ("Where the clips begin, in seconds (default 0)") }, { "at_beats", pos ("Where the clips begin, in quarter notes (default 0)") },
                      { "use_file_tempo", prop ("boolean", "Set the project's tempo (from the file's first tempo) and time signature. Default false") } }, { "path" }));
    const auto selectProp = object ({ { "type", "object" }, { "description", "Which notes: any of pitch_min, pitch_max (0-127), velocity_min, velocity_max (1-127), channel (1-16), start_beats_min and start_beats_max (beats from the clip's start; a note starts at or after the first and before the second), indices (a list from describe_midi). All that are given must hold; none: every note" } });
    list.add (tool ("describe_midi", "A MIDI track's clips and their notes as a compact table (index, start_beats and duration_beats from the clip's start, pitch, name (60 is C4), velocity, channel), so notes can be read without a picture. 'select' narrows the notes; 'offset' and 'limit' page them (at most 2000 a call), 'controller_offset' and 'controller_limit' its controllers. Changes nothing.",
                    { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'; default: every clip of the track") },
                      { "select", selectProp }, { "offset", prop ("integer", "First matching note to return; default 0") },
                      { "limit", prop ("integer", "Most notes per clip; default 500, at most 2000") },
                      { "controller_offset", prop ("integer", "First controller event to return; default 0") },
                      { "controller_limit", prop ("integer", "Most controller events per clip; default 500, at most 2000 ('controllers_truncated' says there are more)") } }, { "track" }));
    list.add (tool ("delete_notes", "Deletes notes of a MIDI clip by index, one undo step. The indices are the ones describe_midi gives now; the notes after a deleted one move up. One index that is not there refuses the call.",
                    { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                      { "indices", object ({ { "type", "array" }, { "description", "Note numbers from describe_midi, 1 to 2000 of them" }, { "items", object ({ { "type", "integer" } }) } }) } }, { "track", "clip", "indices" }));
    list.add (tool ("transform_notes", "Edits the notes of one MIDI clip in one undo step, by 'op' on the notes 'select' reaches (none: all). Ops and their settings: quantize (grid \"1 bar\"|\"1/2\"|\"1/4\"|\"1/8\"|\"1/16\"|\"1/32\", default the 1/4; strength 0-1, default 1; swing 0-1, default 0); transpose (semitones); move (delta_beats, delta_pitch); resize (delta_beats); humanize (timing_beats, velocity: the most each note moves, seeded, so the same call gives the same result); velocity (exactly one of set 1-127, add, scale); legato; remove_overlaps; reverse; invert. A setting that does not belong to the op is refused. Returns how many notes were selected and changed, and each changed note before and after (at most 200). dry_run returns the same and changes nothing.",
                    { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") }, { "op", prop ("string", "quantize, transpose, move, resize, humanize, velocity, legato, remove_overlaps, reverse, invert or strum") },
                      { "select", selectProp }, { "grid", prop ("string", "quantize: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\" or \"1/32\"") },
                      { "strength", prop ("number", "quantize: 0 to 1; 1 puts the start on the grid, 0.5 half way") }, { "swing", prop ("number", "quantize: 0 to 1; delays every other grid line by that part of half a step") },
                      { "semitones", prop ("integer", "transpose: up (positive) or down; a note stays inside 0-127") }, { "delta_beats", prop ("number", "move: later (positive) or earlier; resize: longer or shorter") },
                      { "delta_pitch", prop ("integer", "move: semitones") }, { "timing_beats", prop ("number", "humanize: the most a start moves, in beats") },
                      { "velocity", prop ("integer", "humanize: the most a velocity moves (0-127)") }, { "set", prop ("integer", "velocity: every note gets this velocity (1-127)") },
                      { "add", prop ("integer", "velocity: added to each note's velocity") }, { "scale", prop ("number", "velocity: each note's velocity times this") },
                      { "spacing_beats", prop ("number", "strum: the gap between one note of a chord and the next, above 0 and at most 4") },
                      { "direction", prop ("string", "strum: \"down\" (low note first, the default) or \"up\"") },
                      { "dry_run", prop ("boolean", "true: report what would change, change nothing (no undo step)") } }, { "track", "clip", "op" }));
    list.add (tool ("add_notes", "Adds notes to a MIDI clip in one undo step (at most 500 a call): each is {start_beats, duration_beats, pitch, velocity?, channel?}, with times in beats from the clip's start, pitch a number 0-127 or a name (\"C4\" is 60, \"F#3\", \"Bb2\"), velocity 1-127 (default 100) and channel 1-16 (default 1). Nothing is added if one note is refused. The answer names the index of the first note added (describe_midi lists them).",
                    { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                      { "notes", object ({ { "type", "array" }, { "description", "[{start_beats, duration_beats, pitch, velocity?, channel?}]" }, { "items", object ({ { "type", "object" } }) } }) } }, { "track", "clip", "notes" }));
    list.add (tool ("add_controllers", "Adds controller events to a MIDI clip in one undo step (at most 500 a call): each is {beats, cc, value, channel?} for a control change (cc 0-127, value 0-127; the sustain pedal is cc 64), {beats, bend, channel?} for a pitch bend (-8192 to 8191, 0 is centre), {beats, pressure, channel?} for channel pressure (0-127; with 'key', a number or a name like \"C4\", the pressure of that key alone) or {beats, program, channel?} for a program change (0-127), with beats from the clip's start. 'clear' true removes the clip's own first; without 'controllers' it only empties the clip's controllers. They play to the track's plugin or synth with the notes, are kept in the project and in an exported MIDI file; describe_midi lists them.",
                    { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                      { "controllers", object ({ { "type", "array" }, { "description", "[{beats, cc, value, channel?}, {beats, bend, channel?}, {beats, pressure, key?, channel?} (the channel's, or one key's) or {beats, program, channel?}]" }, { "items", object ({ { "type", "object" } }) } }) },
                      { "clear", prop ("boolean", "true: remove the clip's controllers first (default false)") } }, { "track", "clip" }));
    list.add (tool ("step_sequence", "Writes a step pattern into a MIDI clip in one undo step: 'lanes' are [{pitch, pattern, velocity?}] where the pattern is a string of steps, 'x' a hit, 'X' an accent, '.' (or '-') a rest, e.g. {\"pitch\":\"C2\",\"pattern\":\"x...x...x...x...\"}. A step is 'step_beats' long (a grid \"1/16\" or a number of beats; default 1/16); the pattern runs 'repeat' times (default 1) from 'start_beats' (default 0). A hit lasts 'gate' of a step (default 0.5). At most 500 notes; nothing is added if one lane is refused.",
                    { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                      { "lanes", object ({ { "type", "array" }, { "description", "[{pitch, pattern, velocity?}]" }, { "items", object ({ { "type", "object" } }) } }) },
                      { "step_beats", prop ("string", "\"1/16\" (default), \"1/8\", \"1/4\", \"1/32\", \"1/2\", \"1 bar\", or a number of beats") },
                      { "start_beats", prop ("number", "Where the pattern starts, in beats from the clip's start; default 0") }, { "repeat", prop ("integer", "How many times the pattern is written, 1 to 64; default 1") },
                      { "velocity", prop ("integer", "Velocity of a hit, 1-127; default 100") }, { "accent_velocity", prop ("integer", "Velocity of an accent, 1-127; default 127") },
                      { "gate", prop ("number", "How much of a step a hit lasts, above 0 and up to 1; default 0.5") } }, { "track", "clip", "lanes" }));
    list.add (tool ("export_midi", "Writes MIDI clips to a Standard MIDI File (type 1, 960 ticks per quarter note; the tempo map and time signature on track 0). An existing file is refused, with nothing written, unless 'overwrite' is true. Not an undo step.",
                    { { "path", prop ("string", "Absolute path ending in .mid, or relative to the working directory") },
                      { "track", prop ("string", "A MIDI track (number from 0 or name). Default: every MIDI track") },
                      { "clip", prop ("integer", "A MIDI clip number from 0 on 'track': exported alone, from beat 0. Default: all unmuted clips of the track") },
                      { "overwrite", prop ("boolean", "True to replace an existing file; default false") } }, { "path" }));
    list.add (tool ("add_group", "Adds a group of tracks (its links: gain, mute, solo and arm, all on by default, move the members together; a VCA offset is set with set_group). One undo step.",
                    { { "name", prop ("string", "Group name") },
                      { "links", object ({ { "type", "object" },
                                           { "description", "Which links are on: {gain, mute, solo, arm}, each true or false (default true)" },
                                           { "items", object ({ { "type", "object" } }) } }) } }, { "name" }));
    list.add (tool ("set_group", "Changes a group: name, active (the links apply only while it is on), the four links, the VCA offset (vca_db, -100 to +12 dB, added to the fader of every member) and colour. One undo step.",
                    { { "group", prop ("integer", "Group index from 0") }, { "name", prop ("string", "") }, { "active", prop ("boolean", "") },
                      { "gain", prop ("boolean", "Link the faders") }, { "mute", prop ("boolean", "Link the mutes") },
                      { "solo", prop ("boolean", "Link the solos") }, { "arm", prop ("boolean", "Link the arms") },
                      { "vca_db", prop ("number", "VCA offset in dB, -100 to +12") },
                      { "colour", prop ("string", "\"#RRGGBB\" or \"auto\"") } }, { "group" }));
    list.add (tool ("remove_group", "Removes a group: its members are in no group, and the groups after it move down one index. One undo step.",
                    { { "group", prop ("integer", "Group index from 0") } }, { "group" }));
    list.add (tool ("get_engine_stats",
                    "Measures the engine offline: plays the session as the device would (processBlock) over `seconds` from `from_seconds`, in blocks of "
                    "`block_frames`, and reports the load of each block against the time it lasts: the whole block, each track's, bus's and the master chain's "
                    "share (slowest first), the plugins on each, and advice (what to freeze or bypass). A muted track, or one a solo leaves silent, is skipped "
                    "and costs little. Changes no project state: not saved, not undoable. This machine offline is not the audio device; the window's own "
                    "figures from its last play or record are in `window`.",
                    { { "seconds", prop ("number", "Seconds to measure: above 0, at most 60 (default 10)") },
                      { "from_seconds", prop ("number", "Where the measure starts, in seconds from the start: 0 or later (default 0)") },
                      { "block_frames", prop ("integer", "Frames per block, from 16 to 8192 (default 512)") },
                      { "parallel", prop ("boolean", "Whether the tracks run on helper threads for this measure only (default: the setting in Settings.h)") } }));
    addLibraryTools (list);
    addCheckTools (list);
    return list;
}
} // namespace olympus
