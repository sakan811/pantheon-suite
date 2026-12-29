// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: the tools for the mix down, groups, scenes and a track's settings.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::callMix (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name == "export_mix")
    {
        if (! a.hasProperty ("folder") || ! a["folder"].isString() || a["folder"].toString().trim().isEmpty())
        { error = "Give 'folder': a non-empty folder path."; return {}; }
        exportmix::Options o;
        o.folder = resolvePath (a["folder"].toString().trim());
        if (! exportSettings (a, o, error)) return {};
        if (a.hasProperty ("tail_seconds"))
        {
            double tail = 0.0;
            if (! finiteNumber (a["tail_seconds"], tail) || tail < 0.0 || tail > limits::kTailSeconds)
            { error = "'tail_seconds' must be a number from 0 to 60."; return {}; }
            o.tailSeconds = tail;
        }
        if (a.hasProperty ("ranges"))
        {
            const auto* list = a["ranges"].getArray();
            if (list == nullptr || list->isEmpty())
            { error = "'ranges' must be a non-empty list of {name?, start_seconds, end_seconds}; leave it out for the whole mix."; return {}; }
            if (list->size() > limits::kExportRanges)
            { error = "At most 64 ranges in one export; split the list across two calls."; return {}; }
            for (int i = 0; i < list->size(); ++i)
            {
                const auto& r = list->getReference (i);
                exportmix::Options::Range range;
                if (! r.isObject() || ! finiteNumber (r["start_seconds"], range.startSeconds) || ! finiteNumber (r["end_seconds"], range.endSeconds))
                { error = "Range " + juce::String (i + 1) + " must be an object with numbers 'start_seconds' and 'end_seconds' (and optionally a 'name')."; return {}; }
                if (r.hasProperty ("name"))
                {
                    if (! r["name"].isString()) { error = "Range " + juce::String (i + 1) + ": 'name' must be text."; return {}; }
                    range.name = r["name"].toString().trim();
                }
                o.ranges.push_back (range);
            }
        }
        if (! dryRunArg (a, o.dryRun, error)) return {};
        exportmix::Result r;
        if (! exportmix::run (session, o, r, error)) return {};
        return exportmix::toVar (r);
    }

    if (name == "set_export_profile")
    {
        refreshShared();
        const auto wanted = a["name"].isString() ? a["name"].toString().trim() : juce::String();
        if (wanted.isEmpty()) { error = "Give 'name': the profile's name."; return {}; }
        if (a.hasProperty ("delete") && ! a["delete"].isBool()) { error = "'delete' must be true or false."; return {}; }
        juce::String problem;
        if ((bool) a["delete"])
        {
            if (findSaved (exportProfiles, wanted) == nullptr) { error = "There is no saved profile '" + wanted + "' (get_capabilities lists them; the ones Olympus has cannot be deleted)."; return {}; }
            changeShared ([&wanted] (Settings& st) { std::erase_if (st.exportProfiles, [&wanted] (const SavedExportProfile& p) { return p.name.equalsIgnoreCase (wanted); }); });
        }
        else
        {
            exportmix::Options o;
            SavedExportProfile saved;
            if (! exportSettings (a, o, error) || ! exportmix::toSaved (wanted, o, saved, error)) return {};
            changeShared ([&saved, &problem] (Settings& st) { exportmix::keepSaved (st.exportProfiles, saved, problem); });
            if (problem.isNotEmpty()) { error = problem; return {}; }
        }
        return object ({ { "saved_profiles", savedProfilesVar() } });
    }

    // groups: an index from 0 as describe() lists them; every value is checked before anything is applied
    if (name == "add_group")
    {
        if (! a.hasProperty ("name") || ! a["name"].isString() || a["name"].toString().trim().isEmpty())
        { error = "Give 'name' (the group's name)."; return {}; }
        if (a.hasProperty ("links") && ! a["links"].isObject())
        { error = "'links' must be an object: {gain, mute, solo, arm}, each true or false."; return {}; }
        TrackGroup links;
        if (! linkFlag (a["links"], "gain", links.gain, error) || ! linkFlag (a["links"], "mute", links.mute, error)
            || ! linkFlag (a["links"], "solo", links.solo, error) || ! linkFlag (a["links"], "arm", links.arm, error))
            return {};
        if (editor.addGroup (a["name"].toString(), error, links) < 0) return {};
        return session.describe();
    }
    if (name == "set_group" || name == "remove_group")
    {
        int group = -1;
        if (! a.hasProperty ("group") || ! wholeNumber (a["group"], group)) { error = "Give 'group' (a group index from 0)."; return {}; }
        int count = 0;
        { const juce::ScopedLock sl (session.lock); count = (int) session.groups.size(); }
        if (! juce::isPositiveAndBelow (group, count)) { error = "No group " + juce::String (group) + "."; return {}; }
        if (name == "remove_group")
        {
            if (! editor.removeGroup (group, error)) return {};
            return session.describe();
        }
        TrackGroup value;
        { const juce::ScopedLock sl (session.lock); value = session.groups[(size_t) group]; }
        if (a.hasProperty ("name"))
        {
            if (! a["name"].isString() || a["name"].toString().trim().isEmpty()) { error = "'name' must be a non-empty string."; return {}; }
            value.name = a["name"].toString().trim();
        }
        if (a.hasProperty ("active") && ! a["active"].isBool()) { error = "'active' must be true or false."; return {}; }
        if (a.hasProperty ("active")) value.active = (bool) a["active"];
        if (! linkFlag (a, "gain", value.gain, error) || ! linkFlag (a, "mute", value.mute, error)
            || ! linkFlag (a, "solo", value.solo, error) || ! linkFlag (a, "arm", value.arm, error))
            return {};
        if (a.hasProperty ("vca_db"))
        {
            double vca = 0.0;
            if (! finiteNumber (a["vca_db"], vca) || ! std::isfinite ((float) vca)) { error = "'vca_db' must be a finite number (-100 to +12)."; return {}; }
            value.vcaDb = (float) vca;
        }
        if (a.hasProperty ("colour") && ! parseColour (a["colour"], value.colour, error)) return {};
        if (! editor.setGroup (group, value, error)) return {};
        return session.describe();
    }

    if (name == "list_scenes")
    {
        const juce::ScopedLock sl (session.lock);
        juce::Array<juce::var> list;
        for (const auto& scene : session.scenes)
            list.add (object ({ { "name", scene->name }, { "track_count", scene->recordedCount() }, { "master_db", (double) scene->masterDb } }));
        return object ({ { "scenes", juce::var (list) } });
    }
    if (name == "save_scene")
    {
        if (! a["name"].isString()) { error = "Give 'name': the scene's name (text)."; return {}; }
        if (a.hasProperty ("overwrite") && ! a["overwrite"].isBool()) { error = "'overwrite' must be true or false."; return {}; }
        const auto sceneName = a["name"].toString().trim();
        bool replaced = false;
        if (! editor.saveScene (sceneName, (bool) a["overwrite"], error, &replaced)) return {};
        const juce::ScopedLock sl (session.lock);
        return object ({ { "saved", sceneName }, { "overwritten", replaced }, { "scene_count", (int) session.scenes.size() } });
    }
    if (name == "recall_scene" || name == "delete_scene")
    {
        if (! a["scene"].isString()) { error = "Give 'scene': a scene's name (list_scenes names them)."; return {}; }
        const auto sceneName = a["scene"].toString().trim();
        if (name == "delete_scene")
        {
            if (! editor.deleteScene (sceneName, error)) return {};
            const juce::ScopedLock sl (session.lock);
            return object ({ { "deleted", sceneName }, { "scene_count", (int) session.scenes.size() } });
        }
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return {};
        Editor::SceneRecall recall;
        if (! editor.recallScene (sceneName, dryRun, recall, error)) return {};
        juce::Array<juce::var> skipped, automation;
        for (const auto& s : recall.skipped)
        {
            auto entry = object ({ { "where", s.where }, { "item", s.item }, { "reason", s.reason } });
            if (s.track >= 0) entry.getDynamicObject()->setProperty ("track", s.track);
            skipped.add (entry);
        }
        for (const auto& line : recall.automation) automation.add (line);
        return object ({ { "scene", sceneName }, { "dry_run", dryRun }, { "applied", ! dryRun }, { "changes", sceneChangesJson (recall.changes) },
                         { "skipped", juce::var (skipped) }, { "automation", juce::var (automation) } });
    }
    if (name == "rename_scene")
    {
        if (! a["scene"].isString()) { error = "Give 'scene': a scene's name (list_scenes names them)."; return {}; }
        if (! a["new_name"].isString()) { error = "Give 'new_name': the scene's new name (text)."; return {}; }
        if (! editor.renameScene (a["scene"].toString(), a["new_name"].toString(), error)) return {};
        return object ({ { "renamed", a["scene"].toString().trim() }, { "name", a["new_name"].toString().trim() } });
    }
    if (name == "diff_scenes")
    {
        if (! a["a"].isString()) { error = "Give 'a': a scene's name (list_scenes names them)."; return {}; }
        std::optional<juce::String> other;
        if (a.hasProperty ("b") && ! a["b"].isVoid())
        {
            if (! a["b"].isString()) { error = "'b' must be a scene's name; leave it out to compare with the current mix."; return {}; }
            other = a["b"].toString().trim();
        }
        std::vector<Editor::SceneChange> changes;
        if (! editor.diffScenes (a["a"].toString(), other, changes, error)) return {};
        return object ({ { "a", a["a"].toString().trim() }, { "b", other ? *other : juce::String ("current mix") },
                         { "differences", sceneChangesJson (changes) } });
    }
    handled = false;
    return {};
}

juce::var McpServer::callOnTrack (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    // everything below names a track: verify tool name before resolving track
    const bool isCopyChain = (name == "copy_chain");
    const bool isChainTool = name == "add_plugin" || name == "set_chain" || name == "move_plugin"
                             || name == "remove_plugin" || name == "bypass_plugin" || name == "set_plugin_wet" || name == "set_plugin_point" || name == "route_sidechain"
                             || name == "list_parameters" || name == "set_parameter"
                             || name == "get_plugin_state" || name == "set_plugin_state"
                             || name == "list_presets" || name == "load_preset";
    const bool isTrackTool = isCopyChain || isChainTool
                             || name == "remove_track" || name == "move_track" || name == "duplicate_track" || name == "set_track" || name == "set_automation_mode"
                             || name == "add_clip" || name == "move_clip" || name == "split_clip"
                             || name == "trim_clip" || name == "delete_clip" || name == "set_clip"
                             || name == "comp_take" || name == "promote_take"
                             || name == "list_playlists" || name == "new_playlist" || name == "switch_playlist"
                             || name == "rename_playlist" || name == "delete_playlist"
                             || name == "stretch_clip" || name == "detect_transients" || name == "strip_silence" || name == "conform_to_tempo"
                             || name == "set_clip_effects"
                             || name == "add_midi_clip" || name == "duplicate_clip" || name == "relink_clip" || name == "delete_notes"
                             || name == "get_automation" || name == "set_automation" || name == "set_instrument";
    if (! isTrackTool)
    {
        error = "Unknown tool '" + name + "'.";
        return {};
    }

    const auto trackArg = isCopyChain ? (a.hasProperty ("from_track") ? a["from_track"] : a["track"]) : a["track"];
    if (trackArg.isVoid())
    {
        error = isCopyChain ? "Give 'from_track' (a track number from 0, or a track name)."
                            : (isChainTool ? "Give 'track' (a track number from 0, a track name, or 'master')."
                                           : "Give 'track' (a track number from 0, or a track name).");
        return {};
    }
    if (isCopyChain)
    {
        const int from = session.findTrack (trackArg, error);
        if (from < 0) return {};
        const auto* arr = a["to_tracks"].getArray();
        if (arr == nullptr) { error = "Give 'to_tracks' (an array of track numbers or names)."; return {}; }
        if (arr->isEmpty()) { error = "Give at least one target track in 'to_tracks'."; return {}; }
        if (arr->size() > kMaxChainTargets)
        { error = "copy_chain writes at most " + juce::String (kMaxChainTargets) + " tracks in one call ('to_tracks' has " + juce::String (arr->size()) + ")."; return {}; }
        std::vector<int> to;
        for (auto& t : *arr)
        {
            const int i = session.findTrack (t, error);
            if (i < 0) return {};
            to.push_back (i);
        }
        juce::StringArray dropped;
        if (! editor.copyChain (from, to, error, &dropped)) return {};
        auto d = session.describe();
        juce::Array<juce::var> lines;
        for (const auto& line : dropped) lines.add (line);
        d.getDynamicObject()->setProperty ("sidechains_dropped", lines);
        return d;
    }
    const bool isMaster = isChainTool && trackArg.isString() && trackArg.toString().trim().equalsIgnoreCase ("master");
    const int track = isMaster ? -1 : session.findTrack (trackArg, error);
    if (! isMaster && track < 0) return {};

    auto result = callTrack (name, a, error, handled, track);
    if (handled) return result;
    handled = true;
    result = callClip (name, a, error, handled, track);
    if (handled) return result;
    handled = true;
    result = callChain (name, a, error, handled, track, isMaster);
    if (handled) return result;
    handled = true;
    return callSlot (name, a, error, handled, track, isMaster);
}

juce::var McpServer::callTrack (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track)
{
    if (name == "set_automation_mode")
    {
        // writing needs live playback in the window: this server sets the mode and the window writes while the transport plays
        if (! a.hasProperty ("target") || ! a["target"].isString()) { error = "Give 'target': \"volume\", \"pan\" or \"plugin:<slot>:<param>\"."; return {}; }
        AutoMode mode = AutoMode::Read;
        if (! a.hasProperty ("mode") || ! a["mode"].isString() || ! parseAutoMode (a["mode"].toString(), mode))
        { error = "'mode' must be read, touch, latch or write."; return {}; }
        if (! editor.setAutomationMode (track, a["target"].toString(), mode, error)) return {};
        return session.describe();
    }
    if (name == "get_automation")
        return automationJson (track, a, error);
    if (name == "set_automation")
        return setAutomation (track, a, error);
    if (name == "set_instrument")
    {
        if (! a["plugin"].isString() || a["plugin"].toString().trim().isEmpty()) { error = "Give 'plugin': the name of an installed plugin (list_plugins)."; return {}; }
        if (! session.tracks[(size_t) track]->isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track: only a MIDI track has an instrument."; return {}; }
        int lanesRemoved = 0;
        if (! editor.setTrackInstrument (track, a["plugin"].toString().trim(), error, &lanesRemoved)) return {};
        const juce::ScopedLock sl (session.lock);
        return object ({ { "track", track }, { "instrument", session.tracks[(size_t) track]->instrument->plugin }, { "automation_lanes_removed", lanesRemoved },
                         { "licensed", ! session.catalog.isUnlicensed (session.tracks[(size_t) track]->instrument->plugin) },
                         { "sounds_owned", session.catalog.librarySummary (session.tracks[(size_t) track]->instrument->plugin) } });
    }
    if (name == "add_midi_clip")
        return addMidiClip (track, a, error);
    if (name == "duplicate_clip")
    {
        const int clip = indexArg (a, "clip", error);
        bool midi = false;
        if (clip < 0 || ! clipIsMidi (track, a, false, midi, error)) return {};
        if (midi)
        {
            const auto copy = editor.duplicateMidiClip (track, clip, error);
            return copy.valid() ? midiClipJson (track, copy.clip) : juce::var();
        }
        const auto copy = editor.duplicateClip (track, clip, error);
        if (! copy.valid()) return {};
        const juce::ScopedLock sl (session.lock);
        const auto& c = session.tracks[(size_t) track]->clips[(size_t) copy.clip];
        return object ({ { "track", track }, { "clip", copy.clip }, { "kind", "audio" }, { "name", c.name }, { "start", placeAt (session.tempo, c.start) }, { "end", placeAt (session.tempo, c.end()) } });
    }
    if (name == "relink_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        if (! a["file"].isString() || a["file"].toString().trim().isEmpty()) { error = "Give 'file': the absolute path of an audio file."; return {}; }
        {
            const juce::ScopedLock sl (session.lock);
            const auto& clips = session.tracks[(size_t) track]->clips;
            if (clip < (int) clips.size() && clips[(size_t) clip].audio != nullptr)
            { error = "Clip " + juce::String (clip) + " has its audio (" + clips[(size_t) clip].file.getFullPathName() + "): only a clip whose file is missing is relinked."; return {}; }
        }
        const auto file = resolvePath (a["file"].toString().trim());
        int relinked = 0;
        if (! editor.relinkClipAudio (track, clip, file, error, &relinked)) return {};
        return object ({ { "track", track }, { "clip", clip }, { "file", file.getFullPathName() }, { "relinked", relinked } });
    }
    if (name == "delete_notes")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const auto listVar = a["indices"];
        const auto* list = listVar.getArray();
        if (list == nullptr || list->isEmpty()) { error = "Give 'indices': a list of note numbers from describe_midi, with at least one."; return {}; }
        if (list->size() > limits::kNotesDeletedPerCall)
        { error = "At most " + juce::String (limits::kNotesDeletedPerCall) + " notes can be deleted in one call (got " + juce::String (list->size()) + ")."; return {}; }
        std::vector<int> notes;
        for (const auto& v : *list)
        {
            int n = 0;
            if (! wholeNumber (v, n)) { error = "'indices' must be whole numbers from 0 (describe_midi numbers the notes)."; return {}; }
            notes.push_back (n);
        }
        int deleted = 0;
        if (! editor.deleteMidiNotes (track, clip, notes, deleted, error)) return {};
        const juce::ScopedLock sl (session.lock);
        return object ({ { "track", track }, { "clip", clip }, { "deleted", deleted }, { "note_count", (int) session.tracks[(size_t) track]->midiClips[(size_t) clip].notes.size() } });
    }
    if (name == "remove_track")
    {
        if (! editor.removeTrack (track, error)) return {};
        editor.clearClipboard(); // as the window does: the clipboard remembers the copy's track by number, and the tracks after this one have moved up
        return session.describe();
    }
    if (name == "move_track")
    {
        const auto place = a["to"];
        if (place.isVoid() || (place.isString() && place.toString().trim().isEmpty()))
        { error = "Give 'to' (the place it takes: a track number from 0, or a track name)."; return {}; }
        const int to = session.findTrack (place, error);
        if (to < 0 || ! editor.moveTrack (track, to, error)) return {};
        return object ({ { "moved", track != to }, { "from", track }, { "to", to }, { "tracks", trackOrder() } });
    }
    if (name == "duplicate_track")
    {
        if (a.hasProperty ("name") && (! a["name"].isString() || a["name"].toString().trim().isEmpty())) { error = "'name' must be text that is not empty; leave it out for a name of its own."; return {}; }
        juce::StringArray problems;
        const int copy = editor.duplicateTrack (track, a["name"].toString(), error, &problems);
        if (copy < 0) return {};
        juce::Array<juce::var> lines;
        for (const auto& line : problems) lines.add (line);
        return object ({ { "track", copy }, { "copied_from", track }, { "tracks", trackOrder() }, { "problems", lines } });
    }
    if (name == "set_track")
    {
        // every value is checked before anything is applied: a call that fails changes nothing and pushes no undo step
        double gainDb = 0.0, pan = 0.0;
        if (a.hasProperty ("gain_db") && (! finiteNumber (a["gain_db"], gainDb) || ! std::isfinite ((float) gainDb)))
        { error = "'gain_db' must be a finite number."; return {}; }
        if (a.hasProperty ("pan") && (! finiteNumber (a["pan"], pan) || ! std::isfinite ((float) pan)))
        { error = "'pan' must be a finite number (-1 to 1)."; return {}; }
        double width = 1.0;
        if (a.hasProperty ("width") && (! finiteNumber (a["width"], width) || ! std::isfinite ((float) width) || width < -1.0 || width > 1.0))
        { error = "'width' must be a finite number from -1 to 1."; return {}; }
        if (a.hasProperty ("mute") && ! a["mute"].isBool())
        { error = "'mute' must be true or false."; return {}; }
        if (a.hasProperty ("solo") && ! a["solo"].isBool())
        { error = "'solo' must be true or false."; return {}; }
        if (a.hasProperty ("mute_pre_sends") && ! a["mute_pre_sends"].isBool())
        { error = "'mute_pre_sends' must be true or false."; return {}; }
        if (a.hasProperty ("solo_isolate") && ! a["solo_isolate"].isBool())
        { error = "'solo_isolate' must be true or false."; return {}; }
        if (a.hasProperty ("solo_safe") && ! a["solo_safe"].isBool())
        { error = "'solo_safe' must be true or false."; return {}; }
        const bool clearingSafe = a.hasProperty ("solo_safe") && ! (bool) a["solo_safe"];
        if (a.hasProperty ("solo") && ! clearingSafe)
        {
            const juce::ScopedLock sl (session.lock);
            const auto& t = *session.tracks[(size_t) track];
            if (t.soloSafe && t.solo != (bool) a["solo"]) { error = Editor::soloSafeError (track); return {}; }
        }
        if (a.hasProperty ("frozen") && ! a["frozen"].isBool())
        { error = "'frozen' must be true or false."; return {}; }
        if (a.hasProperty ("frozen") && (bool) a["frozen"])
        {
            const juce::ScopedLock sl (session.lock);
            const auto& t = *session.tracks[(size_t) track];
            if (! t.frozen && t.hasPostFader())
            { error = "Track '" + t.name + "' has a post-fader plugin: freeze bakes the chain before the fader. Set it to pre-fader (set_plugin_point) or remove it first."; return {}; }
        }
        const bool renaming = a.hasProperty ("name") && a["name"].toString().isNotEmpty();
        if (renaming && a["name"].toString().trim().isEmpty()) { error = "The name is empty."; return {}; }
        juce::uint32 colour = 0;
        if (a.hasProperty ("colour") && ! parseColour (a["colour"], colour, error)) return {};
        if (a.hasProperty ("polarity") && ! a["polarity"].isBool()) { error = "'polarity' must be true or false."; return {}; }
        MonitorMode monitor = MonitorMode::Off;
        const bool monitorGiven = a.hasProperty ("monitor");
        if (monitorGiven && (! a["monitor"].isString() || ! parseMonitorMode (a["monitor"].toString(), monitor)))
        { error = "'monitor' must be \"off\", \"auto\" or \"in\"."; return {}; }
        if (monitorGiven)
        {
            const juce::ScopedLock sl (session.lock);
            if (session.tracks[(size_t) track]->isBus() || session.tracks[(size_t) track]->isMidi)
            { error = "Track " + juce::String (track) + " has no input to monitor: 'monitor' is for audio tracks."; return {}; }
        }
        const bool armGiven = a.hasProperty ("armed"), inputGiven = a.hasProperty ("input_left") || a.hasProperty ("input_right");
        int inputLeft = 0, inputRight = 1;
        if (armGiven && ! a["armed"].isBool()) { error = "'armed' must be true or false."; return {}; }
        if (armGiven || inputGiven)
        {
            const juce::ScopedLock sl (session.lock);
            const auto& t = *session.tracks[(size_t) track];
            if (t.isBus()) { error = "Track " + juce::String (track) + " is a bus: it records nothing, so it has no input and is not armed."; return {}; }
            if (inputGiven && t.isMidi) { error = "Track " + juce::String (track) + " is a MIDI track: it records every MIDI input, so it has no input to choose."; return {}; }
            inputLeft = t.inputLeft;
            inputRight = t.inputRight;
        }
        if (a.hasProperty ("input_left") && (! wholeNumber (a["input_left"], inputLeft) || inputLeft < 0))
        { error = "'input_left' must be a device input from 0."; return {}; }
        if (a.hasProperty ("input_right") && (! wholeNumber (a["input_right"], inputRight) || inputRight < -1))
        { error = "'input_right' must be a device input from 0, or -1 for a mono input."; return {}; }
        int group = -2; // -2: not given
        if (a.hasProperty ("group"))
        {
            int g = -2;
            if (! wholeNumber (a["group"], g) || g < -1) { error = "'group' must be -1 (none) or a group index from 0."; return {}; }
            const juce::ScopedLock sl (session.lock);
            if (g >= (int) session.groups.size()) { error = "No group " + juce::String (g) + "."; return {}; }
            group = g;
        }

        std::optional<int> nextOutputTrack;
        if (a.hasProperty ("outputTrack"))
        {
            const auto& ov = a["outputTrack"];
            int outIdx = -1;
            if (wholeNumber (ov, outIdx))
            {
                if (outIdx < -1) { error = "'outputTrack' must be -1 (Master) or a bus track index."; return {}; }
                if (outIdx >= 0)
                {
                    const juce::ScopedLock sl (session.lock);
                    if (! juce::isPositiveAndBelow (outIdx, (int) session.tracks.size()))
                    { error = "No bus track " + juce::String (outIdx); return {}; }
                    if (! session.tracks[(size_t) outIdx]->isBus())
                    { error = "Target track '" + session.tracks[(size_t) outIdx]->name + "' is not a bus."; return {}; }
                }
                nextOutputTrack = outIdx;
            }
            else if (ov.isString())
            {
                const auto s = ov.toString().trim();
                if (s == "-1" || s.equalsIgnoreCase ("master"))
                    nextOutputTrack = -1;
                else
                {
                    const int resolved = session.findTrack (ov, error);
                    if (resolved < 0) return {};
                    nextOutputTrack = resolved;
                }
            }
            else
            {
                error = "'outputTrack' must be -1 (Master) or a bus track index/name.";
                return {};
            }
        }

        std::optional<std::vector<AuxSend>> nextSends;
        if (a.hasProperty ("sends"))
        {
            const auto* arr = a["sends"].getArray();
            if (arr == nullptr)
            { error = "'sends' must be an array of {targetTrack, levelDb, preFader, mute}."; return {}; }
            std::vector<AuxSend> parsed;
            parsed.reserve ((size_t) arr->size());
            for (const auto& item : *arr)
            {
                if (! item.isObject())
                { error = "Each entry in 'sends' must be an object."; return {}; }
                if (! item.hasProperty ("targetTrack"))
                { error = "Each send must specify 'targetTrack'."; return {}; }
                const int targetIdx = session.findTrack (item["targetTrack"], error);
                if (targetIdx < 0) return {};
                {
                    const juce::ScopedLock sl (session.lock);
                    if (targetIdx == track) { error = "A track cannot send to itself."; return {}; }
                    if (! session.tracks[(size_t) targetIdx]->isBus())
                    { error = "Target track '" + session.tracks[(size_t) targetIdx]->name + "' is not a bus."; return {}; }
                }
                double lvl = 0.0;
                if (item.hasProperty ("levelDb") && (! finiteNumber (item["levelDb"], lvl) || ! std::isfinite ((float) lvl)))
                { error = "Send 'levelDb' must be a finite number."; return {}; }
                if (item.hasProperty ("preFader") && ! item["preFader"].isBool())
                { error = "Send 'preFader' must be true or false."; return {}; }
                if (item.hasProperty ("mute") && ! item["mute"].isBool())
                { error = "Send 'mute' must be true or false."; return {}; }
                AuxSend snd;
                snd.targetTrack = targetIdx;
                snd.levelDb = juce::jlimit (-100.0f, 12.0f, (float) lvl);
                snd.preFader = item.hasProperty ("preFader") ? (bool) item["preFader"] : false;
                snd.mute = item.hasProperty ("mute") ? (bool) item["mute"] : false;
                parsed.push_back (snd);
            }
            nextSends = std::move (parsed);
        }

        // the changes are applied in this order; a refusal at any step puts back what the earlier ones did when more than one kind of change is given
        const auto applyChanges = [&] (juce::String& err) -> bool
        {
            if (nextOutputTrack && ! editor.setTrackOutput (track, *nextOutputTrack, err))
                return false;
            if (nextSends && ! editor.setTrackSends (track, *nextSends, err))
                return false;

            if (a.hasProperty ("frozen"))
            {
                if ((bool) a["frozen"])
                {
                    juce::File folder;
                    juce::String trackName;
                    {
                        const juce::ScopedLock sl (session.lock);
                        const auto projName = juce::File::createLegalFileName (session.name.isNotEmpty() ? session.name : "Untitled");
                        folder = session.projectFile != juce::File()
                                     ? session.projectFile.getParentDirectory().getChildFile (projName + " Frozen")
                                     : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Olympus Frozen");
                        if (juce::isPositiveAndBelow (track, (int) session.tracks.size()))
                            trackName = session.tracks[(size_t) track]->name;
                    }
                    const auto trackLegal = juce::File::createLegalFileName (trackName.isNotEmpty() ? trackName : ("Track " + juce::String (track + 1)));
                    const auto targetWav = folder.getNonexistentChildFile (juce::String (track + 1).paddedLeft ('0', 2) + "-" + trackLegal + "-frozen", ".wav", false);
                    if (! editor.freezeTrack (track, targetWav, err))
                        return false;
                }
                else
                {
                    if (! editor.unfreezeTrack (track, err))
                        return false;
                }
            }
            // each of these is an undo step of its own: a structure change inside the Gesture below would drop that gesture's step
            if (a.hasProperty ("colour") && ! editor.setTrackColour (track, colour, err)) return false;
            if (a.hasProperty ("polarity") && ! editor.setTrackPolarity (track, (bool) a["polarity"], err)) return false;
            if (group != -2 && ! editor.setTrackGroup (track, group, err)) return false;
            if (monitorGiven && ! editor.setTrackMonitor (track, monitor, err)) return false;
            if (inputGiven && ! session.setTrackInput (track, inputLeft, inputRight, err)) return false;
            if (armGiven && ! session.setTrackArm (track, (bool) a["armed"], err)) return false;
            if (a.hasProperty ("gain_db") || a.hasProperty ("pan") || a.hasProperty ("width") || a.hasProperty ("mute") || a.hasProperty ("solo")
                || a.hasProperty ("mute_pre_sends") || a.hasProperty ("solo_isolate") || a.hasProperty ("solo_safe") || renaming)
            {
                // one gesture: the settings given are one undo step
                Gesture g (editor, "Track settings");
                if (a.hasProperty ("gain_db") && ! editor.setTrackGain (track, (float) gainDb, err)) return false;
                if (a.hasProperty ("pan") && ! editor.setTrackPan (track, (float) pan, err)) return false;
                if (a.hasProperty ("width") && ! editor.setTrackWidth (track, (float) width, err)) return false;
                // the safe flag is cleared before the solo and set after it, so one call can do both
                if (clearingSafe && ! editor.setTrackSoloSafe (track, false, err)) return false;
                if (a.hasProperty ("solo_isolate") && ! editor.setTrackSoloIsolate (track, (bool) a["solo_isolate"], err)) return false;
                if (a.hasProperty ("mute_pre_sends") && ! editor.setTrackMutePreSends (track, (bool) a["mute_pre_sends"], err)) return false;
                if (a.hasProperty ("mute") && ! editor.setTrackMute (track, (bool) a["mute"], err)) return false;
                if (a.hasProperty ("solo") && ! editor.setTrackSolo (track, (bool) a["solo"], err)) return false;
                if (a.hasProperty ("solo_safe") && ! clearingSafe && ! editor.setTrackSoloSafe (track, true, err)) return false;
                if (renaming && ! editor.renameTrack (track, a["name"].toString(), err)) return false;
            }

            return true;
        };
        const int kinds = (nextOutputTrack ? 1 : 0) + (nextSends ? 1 : 0) + (a.hasProperty ("frozen") ? 1 : 0) + (a.hasProperty ("colour") ? 1 : 0)
                          + (a.hasProperty ("polarity") ? 1 : 0) + (group != -2 ? 1 : 0) + (monitorGiven ? 1 : 0) + (inputGiven ? 1 : 0) + (armGiven ? 1 : 0)
                          + ((a.hasProperty ("gain_db") || a.hasProperty ("pan") || a.hasProperty ("width") || a.hasProperty ("mute") || a.hasProperty ("solo")
                              || a.hasProperty ("mute_pre_sends") || a.hasProperty ("solo_isolate") || a.hasProperty ("solo_safe") || renaming) ? 1 : 0);
        if (kinds >= 2)
        {
            bool changed = false;
            if (! editor.runBatch ("Track settings", applyChanges, false, changed, error)) return {};
        }
        else if (! applyChanges (error))
            return {};
        return session.describe();
    }
    handled = false;
    return {};
}
} // namespace olympus
