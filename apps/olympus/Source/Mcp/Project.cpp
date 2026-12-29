// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: the tools for the project, its files and MIDI.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::callProject (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name == "list_plugins")
    {
        const auto query = a["query"].toString();
        if (query.trim().isNotEmpty())
        {
            juce::Array<juce::var> found;
            for (auto& n : session.catalog.names())
            {
                juce::PluginDescription d;
                if (! session.catalog.describe (n, d))
                    continue;
                const auto profile = session.catalog.profileOf (n);
                if (! profiles::matches (query, d.name, d.manufacturerName, profile))
                    continue;
                found.add (object ({ { "plugin", n }, { "maker", d.manufacturerName }, { "format", d.pluginFormatName }, { "instrument", d.isInstrument },
                                     { "kind", profiles::kindName (profile.kind) }, { "family", juce::String (profile.family) },
                                     { "how_to_choose_a_sound", juce::String (profile.note) }, { "licensed", ! session.catalog.isUnlicensed (n) },
                                     { "sounds_owned", session.catalog.librarySummary (n) } }));
            }
            return object ({ { "matches", found }, { "note", found.isEmpty() ? "No installed plugin matches '" + query + "'. Call list_plugins without 'query', or rescan the plugin folders." : "" } });
        }
        juce::Array<juce::var> names;
        juce::Array<juce::var> unlicensed, partly, notTold;
        for (auto& n : session.catalog.names())
        {
            names.add (n);
            if (session.catalog.isUnlicensed (n)) unlicensed.add (n);
            if (session.catalog.libraryOf (n) != nullptr) partly.add (n);
            else if (session.catalog.soldInParts (n)) notTold.add (n);
        }
        return object ({ { "installed", names }, { "unlicensed", unlicensed }, { "partly_owned", partly }, { "not_told", notTold }, { "note", names.isEmpty() ? "None found: plugins are installed as VST3 bundles (or Audio Units on macOS); see the Olympus README for the folders searched." : "" } });
    }
    if (name == "project_info")
        return session.describe();
    if (name == "plugin_notes")
    {
        juce::Array<juce::var> list;
        for (auto& n : adviceFor (session))
            list.add (object ({ { "severity", n.severity == ui::Severity::warning ? "warning" : "info" }, { "text", juce::String (n.text) } }));
        return object ({ { "guide", guideText() }, { "notes", list } });
    }
    // the window asks Save / Don't save before it replaces a project; the server has nobody to ask, so a project with unsaved changes is refused
    // unless the call says "discard": true
    const auto refuseUnsaved = [&]
    {
        bool dirty = false;
        { const juce::ScopedLock sl (session.lock); dirty = session.dirty && ! session.tracks.empty(); }
        const bool discard = a.hasProperty ("discard") && a["discard"].isBool() && (bool) a["discard"];
        if (! dirty || discard) return false;
        error = "The open project has unsaved changes, and this call would replace it. Save it first (save_project), or give \"discard\": true to throw the changes away.";
        return true;
    };
    if (name == "new_project")
    {
        if (refuseUnsaved()) return {};
        session.newProject (a["name"].toString());
        editor.clearUndo();
        snapshotStore.clear();
        return session.describe();
    }
    if (name == "open_project")
    {
        if (refuseUnsaved()) return {};
        if (! loadProject (resolvePath (a["path"].toString()), error)) return {};
        editor.clearUndo();
        snapshotStore.clear();
        auto d = session.describe();
        juce::Array<juce::var> w;
        for (auto& s : session.warnings) w.add (s);
        d.getDynamicObject()->setProperty ("warnings", w);
        return d;
    }
    if (name == "list_recent")
    {
        refreshShared();
        juce::Array<juce::var> items;
        for (const auto& r : recent)
        {
            const juce::File f (r);
            items.add (object ({ { "path", r }, { "name", f.getFileNameWithoutExtension() }, { "exists", f.existsAsFile() },
                                 { "modified", f.existsAsFile() ? f.getLastModificationTime().toISO8601 (true) : juce::String() } }));
        }
        return object ({ { "recent", items }, { "count", items.size() }, { "settings_file", settingsFile.getFullPathName() } });
    }
    if (name == "set_template_folder")
    {
        if (! a.hasProperty ("path") || a["path"].isVoid() || (a["path"].isString() && a["path"].toString().trim().isEmpty()))
        {
            changeShared ([] (Settings& st) { st.templateFolder = {}; });
            return object ({ { "template_folder", "" } });
        }
        const auto f = a["path"].isString() ? resolvePath (a["path"].toString().trim()) : juce::File();
        if (! f.isDirectory()) { error = "'path' must be an existing folder (got '" + a["path"].toString() + "'). Make it, or give another."; return {}; }
        changeShared ([&f] (Settings& st) { st.templateFolder = f.getFullPathName(); });
        return object ({ { "template_folder", templateFolder } });
    }
    if (name == "list_templates")
    {
        refreshShared();
        const auto dir = a["folder"].isString() && a["folder"].toString().trim().isNotEmpty() ? resolvePath (a["folder"].toString().trim()) : juce::File (templateFolder);
        if (dir == juce::File() || ! dir.isDirectory()) { error = "No template folder: give 'folder', or set_template_folder first."; return {}; }
        juce::Array<juce::var> items;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.olympus"))
        {
            const auto xml = juce::parseXML (f);
            if (xml == nullptr || ! xml->hasTagName ("OlympusProject")) continue;
            items.add (object ({ { "template", f.getFileNameWithoutExtension() }, { "path", f.getFullPathName() }, { "name", xml->getStringAttribute ("name") },
                                 { "tracks", snapshots::summaryOf (*xml)["tracks"] }, { "bytes", (juce::int64) f.getSize() }, { "modified", f.getLastModificationTime().toISO8601 (true) } }));
        }
        return object ({ { "templates", items }, { "count", items.size() }, { "folder", dir.getFullPathName() } });
    }
    if (name == "new_from_template")
    {
        refreshShared();
        auto path = a["path"].isString() ? a["path"].toString().trim() : juce::String();
        if (path.isEmpty() && a["template"].isString() && a["template"].toString().trim().isNotEmpty())
        {
            if (templateFolder.isEmpty()) { error = "No template folder is set: give 'path', or set_template_folder first."; return {}; }
            path = juce::File (templateFolder).getChildFile (a["template"].toString().trim() + ".olympus").getFullPathName();
        }
        if (path.isEmpty()) { error = "Give 'path' (a saved .olympus project) or 'template' (a name from list_templates)."; return {}; }
        juce::String newName;
        if (a.hasProperty ("name") && ! a["name"].isVoid())
        {
            newName = a["name"].isString() ? a["name"].toString().trim() : juce::String();
            if (newName.isEmpty() || newName.length() > 60) { error = "'name' must be text of 1 to 60 characters."; return {}; }
        }
        const auto file = resolvePath (path);
        if (refuseUnsaved()) return {};
        if (! session.load (file, error)) return {};
        {
            // the template is read and let go: the new project has no file, so it cannot be saved over the template
            const juce::ScopedLock sl (session.lock);
            session.projectFile = juce::File();
            session.name = newName.isNotEmpty() ? newName : file.getFileNameWithoutExtension();
            session.dirty = true;
        }
        editor.clearUndo();
        snapshotStore.clear();
        auto d = session.describe();
        juce::Array<juce::var> w;
        for (auto& m : session.warnings) w.add (m);
        d.getDynamicObject()->setProperty ("warnings", w);
        d.getDynamicObject()->setProperty ("template", file.getFullPathName());
        return d;
    }
    if (name == "save_project")
    {
        const auto path = a["path"].toString().trim();
        if (a.hasProperty ("path") && ! a["path"].isVoid() && (! a["path"].isString() || path.isEmpty()))
        { error = "Give 'path': a non-empty project path (or omit 'path' to save to the current file)."; return {}; }
        bool overwrite = false;
        if (a.hasProperty ("overwrite") && ! a["overwrite"].isVoid())
        {
            if (! a["overwrite"].isBool()) { error = "'overwrite' must be true or false."; return {}; }
            overwrite = (bool) a["overwrite"];
        }
        const auto asked = path.isNotEmpty() ? resolvePath (path) : session.projectFile;
        if (asked == juce::File()) { error = "No path: this project has not been saved yet."; return {}; }
        const auto file = withProjectExtension (asked);
        if (! overwrite && file.exists() && file != session.projectFile)
        {
            error = file.getFullPathName() + " exists and is not the open project. Give another path, or \"overwrite\": true to replace it.";
            return {};
        }
        if (! overwrite && file == projectStamp.file && projectStamp.changedSince())
        {
            error = file.getFullPathName() + " was changed on disk (for example in the Olympus window) since this server last read or saved it, and saving would replace that. "
                    "Save to another path, open_project it again, or give \"overwrite\": true to replace it.";
            return {};
        }
        if (! session.save (file, error)) return {};
        projectStamp = FileStamp::of (file);
        return object ({ { "saved", session.projectFile.getFullPathName() } });
    }
    if (name == "add_track")
    {
        juce::String kind = "audio";
        if (a.hasProperty ("kind") && ! a["kind"].isVoid())
        {
            if (! a["kind"].isString())
            { error = "'kind' must be 'audio', 'midi', or 'bus'."; return {}; }
            kind = a["kind"].toString().trim().toLowerCase();
            if (kind != "audio" && kind != "midi" && kind != "bus")
            { error = "Unknown track kind '" + a["kind"].toString() + "'. Use 'audio', 'midi', or 'bus'."; return {}; }
        }
        if (kind == "bus")
        {
            if (editor.addBusTrack (a["name"].toString(), error) < 0) return {};
            return session.describe();
        }
        if (kind == "midi")
        {
            editor.addMidiTrack (a["name"].toString());
            return session.describe();
        }
        if (a.hasProperty ("empty") && a["empty"].isBool() && (bool) a["empty"])
        {
            editor.addEmptyTrack (a["name"].toString());
            return session.describe();
        }
        // the file is named before anything reads it: a missing or a non-string 'file' is the caller's mistake, not " contains no audio."
        if (! a.hasProperty ("file") || a["file"].isVoid())
        { error = "Give 'file' (an audio file path)."; return {}; }
        if (! a["file"].isString() || a["file"].toString().trim().isEmpty())
        { error = "'file' must be the path of an audio file (a string)."; return {}; }
        if (! editor.addTrack (resolvePath (a["file"].toString()), a["name"].toString(), error)) return {};
        return session.describe();
    }

    // the timeline that names no track: the tempo, the time signature, markers, the loop and the master
    if (name == "import_session")
    {
        const auto fail = [&error] (const juce::String& why, const juce::String& fix)
        {
            error = why + " " + fix;
            return object ({ { "why", why }, { "fix", fix } });
        };
        if (! a.hasProperty ("path") || ! a["path"].isString() || a["path"].toString().trim().isEmpty())
            return fail ("Give 'path': the absolute path of a .dawproject or .rpp file.", "Export the session from the other program as DAWproject first.");
        const auto file = resolvePath (a["path"].toString().trim());
        bool dryRun = false;
        if (a.hasProperty ("dry_run") && ! a["dry_run"].isVoid())
        {
            if (! a["dry_run"].isBool()) return fail ("'dry_run' must be true or false.", "Leave it out for false.");
            dryRun = (bool) a["dry_run"];
        }
        juce::File folder = file.getParentDirectory().getChildFile (file.getFileNameWithoutExtension() + ".import");
        if (a.hasProperty ("audio_folder") && ! a["audio_folder"].isVoid())
        {
            if (! a["audio_folder"].isString() || a["audio_folder"].toString().trim().isEmpty()) return fail ("'audio_folder' must be a folder path.", "Leave it out for NAME.import beside the file.");
            folder = resolvePath (a["audio_folder"].toString().trim());
        }
        // the file is read and its changes made by sessionimport::run (the same code as the window's Lib menu), through this server's tools
        const auto result = sessionimport::run (session, editor, file, folder, dryRun, [this] (const juce::String& tool, const juce::var& args, juce::String& callError)
        {
            call (tool, args, callError);
        });
        if (! result.ok)
            return fail (result.why, result.fix);
        juce::Array<juce::var> skippedVar;
        for (const auto& x : result.skipped) skippedVar.add (x);
        if (result.dryRun)
            return object ({ { "dry_run", true }, { "tracks", result.tracks }, { "clips", result.clips }, { "markers", result.markers },
                             { "tempo_bpm", result.tempoBpm }, { "skipped", juce::var (skippedVar) }, { "audio_files", result.audioFiles } });
        juce::Array<juce::var> files;
        for (const auto& f : result.files) files.add (f);
        return object ({ { "imported", true }, { "tracks", result.tracks }, { "clips", result.clips }, { "markers", result.markers },
                         { "tempo_taken", result.tempoTaken }, { "audio_files", juce::var (files) }, { "skipped", juce::var (skippedVar) },
                         { "undo_step", result.undoStep }, { "can_undo", result.canUndo } });
    }
    handled = false;
    return {};
}

juce::var McpServer::callMidi (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name == "import_midi")
    {
        if (! a.hasProperty ("path") || ! a["path"].isString() || a["path"].toString().trim().isEmpty())
        { error = "Give 'path': the absolute path of a .mid file."; return {}; }
        const auto file = resolvePath (a["path"].toString().trim());
        juce::int64 at = 0;
        if (a.hasProperty ("at_seconds") || a.hasProperty ("at_beats"))
        {
            const auto p = position (a, "at", error);
            if (! p) return {};
            at = *p;
        }
        int intoTrack = -1;
        if (a.hasProperty ("track") && ! a["track"].isVoid())
        {
            intoTrack = session.findTrack (a["track"], error);
            if (intoTrack < 0) return {};
        }
        bool useTempo = false;
        if (a.hasProperty ("use_file_tempo") && ! a["use_file_tempo"].isVoid())
        {
            if (! a["use_file_tempo"].isBool()) { error = "'use_file_tempo' must be true or false."; return {}; }
            useTempo = (bool) a["use_file_tempo"];
        }
        std::vector<int> made;
        if (! editor.importMidiFile (file, at, intoTrack, useTempo, error, &made)) return {};
        juce::Array<juce::var> tracks;
        for (int t : made) tracks.add (t);
        return object ({ { "tracks", tracks }, { "file", file.getFullPathName() } });
    }
    if (name == "add_controllers")
    {
        const auto fail = [&error] (const juce::String& why, const juce::String& fix)
        {
            error = why + " " + fix;
            return object ({ { "why", why }, { "fix", fix } });
        };
        const int track = session.findTrack (a["track"], error);
        if (track < 0) return {};
        int clip = -1;
        if (! wholeNumber (a["clip"], clip)) return fail ("Give 'clip': a MIDI clip number from 0 on the track.", "describe_midi lists the clips.");
        const auto listVar = a["controllers"];
        if (a["clear"].isBool() && (bool) a["clear"] && (listVar.isVoid() || (listVar.getArray() != nullptr && listVar.getArray()->isEmpty())))
        {
            int removed = 0;
            {
                const juce::ScopedLock sl (session.lock);
                const auto& clips = session.tracks[(size_t) track]->midiClips;
                if (juce::isPositiveAndBelow (clip, (int) clips.size())) removed = (int) clips[(size_t) clip].controllers.size();
            }
            if (! editor.setMidiControllers (track, clip, {}, "Clear MIDI controllers", error)) return {};
            return object ({ { "added", 0 }, { "cleared", true }, { "removed", removed }, { "can_undo", editor.canUndo() } });
        }
        if (listVar.getArray() == nullptr || listVar.getArray()->isEmpty())
            return fail ("'controllers' must be a list with at least one entry.", "Give e.g. {\"controllers\":[{\"beats\":0,\"cc\":64,\"value\":127}]}.");
        const auto& list = *listVar.getArray();
        if (list.size() > limits::kControllersPerCall)
            return fail ("At most " + juce::String (limits::kControllersPerCall) + " controller events can be added in one call (got " + juce::String (list.size()) + ").", "Split them over several calls.");
        bool clear = false;
        if (a.hasProperty ("clear") && ! a["clear"].isVoid())
        {
            if (! a["clear"].isBool()) return fail ("'clear' must be true or false.", "Leave it out for false.");
            clear = (bool) a["clear"];
        }
        std::vector<MidiController> events;
        for (int i = 0; i < list.size(); ++i)
        {
            const auto& e = list.getReference (i);
            const auto where = "Controller " + juce::String (i) + ": ";
            if (e.getDynamicObject() == nullptr) return fail (where + "is not an object.", "Each is {beats, cc, value, channel?}, {beats, bend, channel?}, {beats, pressure, key?, channel?} or {beats, program, channel?}.");
            MidiController c;
            if (! finiteNumber (e["beats"], c.beat) || c.beat < 0.0 || c.beat > 1e7) return fail (where + "'beats' must be a number from 0 to 1e7.", "Beats from the clip's start.");
            const bool hasCc = e.hasProperty ("cc"), hasBend = e.hasProperty ("bend"), hasPressure = e.hasProperty ("pressure"), hasProgram = e.hasProperty ("program");
            if ((int) hasCc + (int) hasBend + (int) hasPressure + (int) hasProgram != 1)
                return fail (where + "give one of 'cc' with 'value', 'bend', 'pressure' and 'program', not both and not neither.", "{beats:0, cc:64, value:127}, {beats:0, bend:2048}, {beats:0, pressure:90}, {beats:0, pressure:90, key:\"C4\"} or {beats:0, program:4}.");
            if (e.hasProperty ("key") && ! hasPressure) return fail (where + "'key' goes with 'pressure'.", "Leave it out.");
            if (hasBend)
            {
                c.kind = MidiController::Kind::Bend;
                if (! wholeNumber (e["bend"], c.value) || c.value < -8192 || c.value > 8191) return fail (where + "'bend' must be a whole number from -8192 to 8191.", "0 is centre.");
            }
            else if (hasProgram)
            {
                c.kind = MidiController::Kind::Program;
                if (! wholeNumber (e["program"], c.value) || c.value < 0 || c.value > 127) return fail (where + "'program' must be a whole number from 0 to 127.", "0 is the first program.");
            }
            else if (hasPressure)
            {
                c.kind = e.hasProperty ("key") ? MidiController::Kind::KeyPressure : MidiController::Kind::Pressure;
                if (! wholeNumber (e["pressure"], c.value) || c.value < 0 || c.value > 127) return fail (where + "'pressure' must be a whole number from 0 to 127.", "0 is none.");
                if (e.hasProperty ("key") && (c.number = miditools::parsePitch (e["key"])) < 0) return fail (where + "'key' must be a number 0-127 or a note name like \"C4\".", "Leave it out for the pressure of the whole channel.");
            }
            else
            {
                if (! wholeNumber (e["cc"], c.number) || c.number < 0 || c.number > 127) return fail (where + "'cc' must be a whole number from 0 to 127.", "64 is the sustain pedal, 1 the modulation wheel.");
                if (! wholeNumber (e["value"], c.value) || c.value < 0 || c.value > 127) return fail (where + "'value' must be a whole number from 0 to 127.", "Give the value with 'cc'.");
            }
            if (e.hasProperty ("channel") && (! wholeNumber (e["channel"], c.channel) || c.channel < 1 || c.channel > 16)) return fail (where + "'channel' must be a whole number from 1 to 16.", "Leave it out for 1.");
            events.push_back (c);
        }
        int added = 0;
        if (! editor.addMidiControllers (track, clip, events, clear, added, error)) return {};
        return object ({ { "added", added }, { "cleared", clear }, { "can_undo", editor.canUndo() } });
    }
    if (name == "add_notes" || name == "step_sequence")
    {
        const auto fail = [&error] (const juce::String& why, const juce::String& fix)
        {
            error = why + " " + fix;
            return object ({ { "why", why }, { "fix", fix } });
        };
        const int track = session.findTrack (a["track"], error);
        if (track < 0) return {};
        int clip = -1;
        if (! wholeNumber (a["clip"], clip)) return fail ("Give 'clip': a MIDI clip number from 0 on the track.", "describe_midi lists the clips.");
        {
            const juce::ScopedLock sl (session.lock);
            if (! session.tracks[(size_t) track]->isMidi) return fail ("Track " + juce::String (track) + " is not a MIDI track.", "Use a track made with add_track kind 'midi'.");
            const int clips = (int) session.tracks[(size_t) track]->midiClips.size();
            if (! juce::isPositiveAndBelow (clip, clips))
                return fail ("No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String (clips) + ").", "describe_midi lists them.");
        }
        std::vector<MidiNote> toAdd;
        const auto notesVar = a[name == "add_notes" ? "notes" : "lanes"];
        if (notesVar.getArray() == nullptr || notesVar.getArray()->isEmpty())
            return fail ("'" + juce::String (name == "add_notes" ? "notes" : "lanes") + "' must be a list with at least one entry.", name == "add_notes" ? "Give e.g. {\"notes\":[{\"start_beats\":0,\"duration_beats\":1,\"pitch\":\"C4\"}]}." : "Give e.g. {\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x...x...\"}]}.");
        if (name == "add_notes")
        {
            const auto& list = *notesVar.getArray();
            if (list.size() > limits::kNotesAddedPerCall)
                return fail ("At most " + juce::String (limits::kNotesAddedPerCall) + " notes can be added in one call (got " + juce::String (list.size()) + ").", "Split them over several calls.");
            for (int i = 0; i < list.size(); ++i)
            {
                const auto& n = list.getReference (i);
                const auto where = "Note " + juce::String (i) + ": ";
                if (! n.isObject()) return fail (where + "is not an object.", "Each note is {start_beats, duration_beats, pitch, velocity?, channel?}.");
                MidiNote note;
                double start = 0.0, dur = 0.0;
                if (! finiteNumber (n["start_beats"], start) || ! finiteNumber (n["duration_beats"], dur))
                    return fail (where + "'start_beats' and 'duration_beats' must be numbers.", "Give both, in beats from the clip's start.");
                const int pitch = miditools::parsePitch (n["pitch"]);
                if (pitch < 0) return fail (where + "'pitch' must be a number 0-127 or a note name like \"C4\".", "60 is C4.");
                note.startBeat = start; note.durationBeats = dur; note.pitch = pitch;
                if (n.hasProperty ("velocity") && (! wholeNumber (n["velocity"], note.velocity) || note.velocity < 1 || note.velocity > 127)) return fail (where + "'velocity' must be a whole number from 1 to 127.", "Leave it out for 100.");
                if (n.hasProperty ("channel") && (! wholeNumber (n["channel"], note.channel) || note.channel < 1 || note.channel > 16)) return fail (where + "'channel' must be a whole number from 1 to 16.", "Leave it out for 1.");
                toAdd.push_back (note);
            }
        }
        else
        {
            // The JSON types are read here; the numbers and the pattern are checked by miditools::stepNotes, which the dialog uses too.
            miditools::StepSpec spec;
            if (a.hasProperty ("step_beats") && ! a["step_beats"].isVoid())
            {
                bool found = false;
                for (const Grid g : kGrids)
                    if (a["step_beats"].isString() && a["step_beats"].toString() == gridName (g)) { spec.stepBeats = session.tempo.gridBeats (g, 0.0); found = true; }
                if (! found && ! finiteNumber (a["step_beats"], spec.stepBeats))
                    return fail ("'step_beats' must be a grid (\"1/16\", \"1/8\", ...) or a number of beats above 0 and at most 16.", "Leave it out for 1/16.");
            }
            if (a.hasProperty ("start_beats") && ! finiteNumber (a["start_beats"], spec.startBeats)) return fail ("'start_beats' must be a number, 0 or more.", "Leave it out for 0.");
            if (a.hasProperty ("repeat") && ! wholeNumber (a["repeat"], spec.repeat)) return fail ("'repeat' must be a whole number from 1 to 64.", "Leave it out for 1.");
            if (a.hasProperty ("velocity") && ! wholeNumber (a["velocity"], spec.velocity)) return fail ("'velocity' must be a whole number from 1 to 127.", "Leave it out for 100.");
            if (a.hasProperty ("accent_velocity") && ! wholeNumber (a["accent_velocity"], spec.accentVelocity)) return fail ("'accent_velocity' must be a whole number from 1 to 127.", "Leave it out for 127.");
            if (a.hasProperty ("gate") && ! finiteNumber (a["gate"], spec.gate)) return fail ("'gate' must be a number above 0 and up to 1.", "Leave it out for 0.5.");
            const auto& lanes = *notesVar.getArray();
            std::vector<miditools::StepLane> stepLanes;
            for (int i = 0; i < lanes.size(); ++i)
            {
                const auto& lane = lanes.getReference (i);
                const auto where = "Lane " + juce::String (i) + ": ";
                if (! lane.isObject() || ! lane["pattern"].isString()) return fail (where + "needs a 'pattern' string.", "Each lane is {pitch, pattern, velocity?}, e.g. \"x...x...\".");
                miditools::StepLane sl;
                sl.pitch = miditools::parsePitch (lane["pitch"]);
                if (sl.pitch < 0) return fail (where + "'pitch' must be a number 0-127 or a note name like \"C2\".", "60 is C4.");
                if (lane.hasProperty ("velocity") && (! wholeNumber (lane["velocity"], sl.velocity) || sl.velocity < 1 || sl.velocity > 127)) return fail (where + "'velocity' must be a whole number from 1 to 127.", "Leave it out for the call's velocity.");
                sl.pattern = lane["pattern"].toString();
                stepLanes.push_back (sl);
            }
            miditools::StepRefusal refusal;
            if (! miditools::stepNotes (spec, stepLanes, toAdd, refusal)) return fail (refusal.why, refusal.fix);
        }
        int first = 0;
        if (! editor.addMidiNotes (track, clip, toAdd, first, error)) return {};
        return object ({ { "track", track }, { "clip", clip }, { "added", (int) toAdd.size() }, { "first_index", first }, { "note_count", first + (int) toAdd.size() } });
    }

    if (name == "describe_midi" || name == "transform_notes")
    {
        const int track = session.findTrack (a["track"], error);
        if (track < 0) return {};
        miditools::Selection sel;
        if (a.hasProperty ("select") && ! a["select"].isVoid())
        {
            const auto& sv = a["select"];
            if (! sv.isObject()) { error = "'select' must be an object, e.g. {\"pitch_min\": 60, \"pitch_max\": 71}."; return {}; }
            static const char* const keys[] = { "pitch_min", "pitch_max", "velocity_min", "velocity_max", "channel", "start_beats_min", "start_beats_max", "indices" };
            for (const auto& prop : sv.getDynamicObject()->getProperties())
            {
                bool known = false;
                for (const char* k : keys) known = known || prop.name.toString() == k;
                if (! known) { error = "'select' has no '" + prop.name.toString() + "'. It takes: pitch_min, pitch_max, velocity_min, velocity_max, channel, start_beats_min, start_beats_max, indices."; return {}; }
            }
            const auto whole = [&] (const char* key, int lo, int hi, int& out)
            {
                if (! sv.hasProperty (key)) return true;
                if (! wholeNumber (sv[key], out) || out < lo || out > hi) { error = "select." + juce::String (key) + " must be a whole number from " + juce::String (lo) + " to " + juce::String (hi) + "."; return false; }
                return true;
            };
            const auto real = [&] (const char* key, double& out)
            {
                if (! sv.hasProperty (key)) return true;
                if (! finiteNumber (sv[key], out)) { error = "select." + juce::String (key) + " must be a number."; return false; }
                return true;
            };
            if (! whole ("pitch_min", 0, 127, sel.pitchMin) || ! whole ("pitch_max", 0, 127, sel.pitchMax)
                || ! whole ("velocity_min", 0, 127, sel.velocityMin) || ! whole ("velocity_max", 0, 127, sel.velocityMax)
                || ! whole ("channel", 1, 16, sel.channel) || ! real ("start_beats_min", sel.startMin) || ! real ("start_beats_max", sel.startMax))
                return {};
            if (sel.pitchMin > sel.pitchMax || sel.velocityMin > sel.velocityMax || sel.startMin >= sel.startMax)
            { error = "select: a minimum must be below its maximum."; return {}; }
            if (sv.hasProperty ("indices"))
            {
                const auto* list = sv["indices"].getArray();
                if (list == nullptr) { error = "select.indices must be a list of note numbers (from describe_midi)."; return {}; }
                for (const auto& v : *list)
                {
                    int n = 0;
                    if (! wholeNumber (v, n)) { error = "select.indices must be a list of note numbers (from describe_midi)."; return {}; }
                    sel.indices.push_back (n);
                }
                sel.hasIndices = true;
            }
        }
        int clip = -1;
        if (a.hasProperty ("clip") && ! a["clip"].isVoid())
        {
            if (! wholeNumber (a["clip"], clip)) { error = "'clip' must be a MIDI clip number from 0."; return {}; }
        }
        else if (name == "transform_notes") { error = "Give 'clip': a MIDI clip number from 0 on the track (describe_midi lists them)."; return {}; }

        if (name == "describe_midi")
        {
            int offset = 0, limit = limits::kNotesDefaultPerCall;
            if (a.hasProperty ("offset") && (! wholeNumber (a["offset"], offset))) { error = "'offset' must be a whole number from 0."; return {}; }
            if (a.hasProperty ("limit") && (! wholeNumber (a["limit"], limit) || limit < 1 || limit > limits::kNotesPerCall)) { error = "'limit' must be a whole number from 1 to 2000."; return {}; }
            int controllerOffset = 0, controllerLimit = 500;
            if (a.hasProperty ("controller_offset") && (! wholeNumber (a["controller_offset"], controllerOffset) || controllerOffset < 0)) { error = "'controller_offset' must be a whole number from 0."; return {}; }
            if (a.hasProperty ("controller_limit") && (! wholeNumber (a["controller_limit"], controllerLimit) || controllerLimit < 1 || controllerLimit > limits::kControllersListed))
            { error = "'controller_limit' must be a whole number from 1 to " + juce::String (limits::kControllersListed) + "."; return {}; }
            const juce::ScopedLock sl (session.lock);
            if (! session.tracks[(size_t) track]->isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track."; return {}; }
            const auto& clips = session.tracks[(size_t) track]->midiClips;
            if (clip >= (int) clips.size() || (clip < 0 && a.hasProperty ("clip") && ! a["clip"].isVoid()))
            { error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")."; return {}; }
            juce::Array<juce::var> out;
            for (int c = 0; c < (int) clips.size(); ++c)
                if (clip < 0 || c == clip)
                    out.add (miditools::describeClip (session, c, clips[(size_t) c], miditools::select (clips[(size_t) c], sel), offset, limit, controllerOffset, controllerLimit));
            return object ({ { "track", track }, { "units", object ({ { "start_beats", "beats from the clip's start" }, { "duration_beats", "beats" }, { "pitch", "MIDI note number, 60 is C4" } }) }, { "clips", out } });
        }

        // transform_notes
        std::string opName = a["op"].toString().toStdString();
        const miditools::OpSpec* spec = nullptr;
        for (const auto& sp : miditools::opSpecs()) if (opName == sp.name) spec = &sp;
        if (spec == nullptr)
        { error = "'op' must be one of: quantize, transpose, move, resize, humanize, velocity, legato, remove_overlaps, reverse, invert, strum."; return {}; }
        static const char* const allSettings[] = { "grid", "strength", "swing", "semitones", "delta_beats", "delta_pitch", "timing_beats", "velocity", "set", "add", "scale", "spacing_beats", "direction" };
        for (const char* k : allSettings)
        {
            if (! a.hasProperty (k)) continue;
            bool belongs = false;
            for (const char* own : spec->settings) belongs = belongs || std::string (own) == k;
            if (! belongs)
            { error = "'" + juce::String (k) + "' does not belong to op '" + juce::String (opName) + "'." + (spec->settings.empty() ? juce::String (" It takes no settings.") : juce::String (" Settings for it: ") + [&] { juce::StringArray s2; for (const char* o : spec->settings) s2.add (o); return s2.joinIntoString (", "); }() + "."); return {}; }
        }
        miditools::Op op;
        op.kind = spec->kind;
        if (a.hasProperty ("grid"))
        {
            bool found = false;
            for (const Grid g : kGrids)
                if (a["grid"].isString() && a["grid"].toString() == gridName (g)) { op.grid = g; found = true; }
            if (! found) { error = "'grid' must be one of: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\", \"1/32\"."; return {}; }
        }
        if (! numberArg (a, "strength", op.strength, error) || ! numberArg (a, "swing", op.swing, error)
            || ! numberArg (a, "delta_beats", op.deltaBeats, error) || ! numberArg (a, "timing_beats", op.timingBeats, error)
            || ! numberArg (a, "scale", op.velocityScale, error))
            return {};
        if (op.strength < 0.0 || op.strength > 1.0) { error = "'strength' must be a number from 0 to 1."; return {}; }
        if (op.swing < 0.0 || op.swing > 1.0) { error = "'swing' must be a number from 0 to 1."; return {}; }
        if (op.timingBeats < 0.0) { error = "'timing_beats' must be 0 or more."; return {}; }
        if (a.hasProperty ("scale") && (op.velocityScale <= 0.0 || op.velocityScale > 10.0)) { error = "'scale' must be a number above 0 and up to 10."; return {}; }
        if (a.hasProperty ("semitones") && (! wholeNumber (a["semitones"], op.semitones) || op.semitones < -127 || op.semitones > 127)) { error = "'semitones' must be a whole number from -127 to 127."; return {}; }
        if (a.hasProperty ("delta_pitch") && (! wholeNumber (a["delta_pitch"], op.deltaPitch) || op.deltaPitch < -127 || op.deltaPitch > 127)) { error = "'delta_pitch' must be a whole number from -127 to 127."; return {}; }
        if (a.hasProperty ("velocity") && (! wholeNumber (a["velocity"], op.velocityRange) || op.velocityRange < 0 || op.velocityRange > 127)) { error = "'velocity' must be a whole number from 0 to 127."; return {}; }
        if (a.hasProperty ("set") && (! wholeNumber (a["set"], op.velocitySet) || op.velocitySet < 1 || op.velocitySet > 127)) { error = "'set' must be a whole number from 1 to 127."; return {}; }
        if (a.hasProperty ("add") && (! wholeNumber (a["add"], op.velocityAdd) || op.velocityAdd < -127 || op.velocityAdd > 127)) { error = "'add' must be a whole number from -127 to 127."; return {}; }
        op.scaleVelocity = a.hasProperty ("scale");
        if (! numberArg (a, "spacing_beats", op.spacingBeats, error)) return {};
        if (a.hasProperty ("direction"))
        {
            const auto dir = a["direction"].isString() ? a["direction"].toString() : juce::String();
            if (dir != "down" && dir != "up") { error = "'direction' must be \"down\" or \"up\"."; return {}; }
            op.strumDown = dir == "down";
        }
        if (spec->kind == miditools::Kind::Strum && (! a.hasProperty ("spacing_beats") || op.spacingBeats <= 0.0 || op.spacingBeats > 4.0)) { error = "op 'strum' needs 'spacing_beats', above 0 and at most 4."; return {}; }
        if (spec->kind == miditools::Kind::Velocity)
        {
            const int given = (int) a.hasProperty ("set") + (int) a.hasProperty ("add") + (int) a.hasProperty ("scale");
            if (given != 1) { error = "op 'velocity' needs exactly one of 'set', 'add' or 'scale'."; return {}; }
        }
        if (spec->kind == miditools::Kind::Transpose && ! a.hasProperty ("semitones")) { error = "op 'transpose' needs 'semitones'."; return {}; }
        if (spec->kind == miditools::Kind::Move && ! a.hasProperty ("delta_beats") && ! a.hasProperty ("delta_pitch")) { error = "op 'move' needs 'delta_beats' and/or 'delta_pitch'."; return {}; }
        if (spec->kind == miditools::Kind::Resize && ! a.hasProperty ("delta_beats")) { error = "op 'resize' needs 'delta_beats'."; return {}; }
        if (spec->kind == miditools::Kind::Humanize && ! a.hasProperty ("timing_beats") && ! a.hasProperty ("velocity")) { error = "op 'humanize' needs 'timing_beats' and/or 'velocity'."; return {}; }
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return {};

        std::vector<MidiNote> before;
        std::vector<int> idx;
        {
            const juce::ScopedLock sl (session.lock);
            if (! session.tracks[(size_t) track]->isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track."; return {}; }
            const auto& clips = session.tracks[(size_t) track]->midiClips;
            if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
            { error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + "); describe_midi lists them."; return {}; }
            before = clips[(size_t) clip].notes;
            idx = miditools::select (clips[(size_t) clip], sel);
        }
        std::vector<MidiNote> after = before;
        bool ok = true;
        if (! idx.empty())
        {
            if (dryRun)
                ok = editor.previewMidi (track, clip, [&] (juce::String& e) { return miditools::apply (session, editor, track, clip, idx, op, e); }, after, error);
            else
            {
                ok = miditools::apply (session, editor, track, clip, idx, op, error);
                if (ok)
                {
                    const juce::ScopedLock sl (session.lock);
                    after = session.tracks[(size_t) track]->midiClips[(size_t) clip].notes;
                }
            }
        }
        if (! ok) return {};
        int changed = 0;
        auto diff = miditools::changesVar (before, after, limits::kChangesListed, changed);
        auto* d = diff.getDynamicObject();
        d->setProperty ("track", track);
        d->setProperty ("clip", clip);
        d->setProperty ("op", juce::String (opName));
        d->setProperty ("dry_run", dryRun);
        d->setProperty ("selected", (int) idx.size());
        d->setProperty ("changed", changed);
        if (idx.empty()) d->setProperty ("note", "No note matches 'select', so nothing was done. describe_midi lists the notes.");
        return diff;
    }

    if (name == "export_midi")
    {
        if (! a.hasProperty ("path") || ! a["path"].isString() || a["path"].toString().trim().isEmpty())
        { error = "Give 'path': the absolute path of the .mid file to write."; return {}; }
        const auto file = withMidiExtension (resolvePath (a["path"].toString().trim()));
        int track = -1, clip = -1;
        if (a.hasProperty ("track") && ! a["track"].isVoid())
        {
            track = session.findTrack (a["track"], error);
            if (track < 0) return {};
        }
        if (a.hasProperty ("clip") && ! a["clip"].isVoid())
        {
            if (track < 0) { error = "Give 'track' with 'clip'."; return {}; }
            const auto parsed = parseNonNegativeInt (a["clip"].toString());
            if (! parsed) { error = "'clip' must be a MIDI clip number from 0."; return {}; }
            clip = *parsed;
        }
        if (a.hasProperty ("overwrite") && ! a["overwrite"].isVoid() && ! a["overwrite"].isBool()) { error = "'overwrite' must be true or false."; return {}; }
        if (file.exists() && ! (bool) a["overwrite"])
        {
            error = file.getFullPathName() + " exists. Give another path, or \"overwrite\": true to replace it.";
            return {};
        }
        if (! editor.exportMidi (file, track, clip, error)) return {};
        return object ({ { "exported", file.getFullPathName() } });
    }
    handled = false;
    return {};
}
} // namespace olympus
