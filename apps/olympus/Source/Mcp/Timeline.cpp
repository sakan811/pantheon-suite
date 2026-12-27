// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: the tools for tempo, markers, the loop, the engine, snapshots and batches.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::callTimeline (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name == "set_tempo")
    {
        if (! a.hasProperty ("bpm")) { error = "Give 'bpm' (20 to 300)."; return {}; }
        double bpm = 0.0;
        if (! finiteNumber (a["bpm"], bpm)) { error = "'bpm' must be a number (20 to 300)."; return {}; }
        double beat = 0.0;
        if (a.hasProperty ("beat"))
        {
            if (! finiteNumber (a["beat"], beat) || beat < 0.0)
            { error = "'beat' must be a number 0 or more: quarter notes from the start of the project."; return {}; }
        }
        if (! (bpm >= TempoMap::kMinBpm && bpm <= TempoMap::kMaxBpm)) { error = "'bpm' must be 20 to 300 (got " + juce::String (bpm) + ")."; return {}; }
        if (! editor.setTempo (beat, bpm, error)) return {};
        return session.describe();
    }
    if (name == "get_tempo_map")
    {
        const juce::ScopedLock sl (session.lock);
        return tempoMapJson (session.tempo);
    }
    if (name == "set_tempo_map")
    {
        if (! a.hasProperty ("points") && ! a.hasProperty ("meters"))
            return refuse (TempoMap::Refusal { "Nothing to set: give 'points', 'meters' or both.",
                                               "Give the list you want: points as [{\"beat\":0,\"bpm\":120}], meters as [{\"bar\":1,\"numerator\":4,\"denominator\":4}]; an omitted list is kept." }, error);
        if (a.hasProperty ("dry_run") && ! a["dry_run"].isBool())
            return refuse (TempoMap::Refusal { "'dry_run' must be true or false.", "Give true (check only) or false (apply), or leave it out." }, error);
        const bool dryRun = a.hasProperty ("dry_run") && (bool) a["dry_run"];

        // The lock is held across the read of the omitted lists and the change, so they are not stale when it lands.
        const juce::ScopedLock sl (session.lock);
        std::vector<TempoPoint> points = session.tempo.points;
        std::vector<MeterPoint> meters = session.tempo.meters;
        if (a.hasProperty ("points"))
        {
            if (! a["points"].isArray())
                return refuse (TempoMap::Refusal { "'points' must be a list of {beat, bpm, ramp}.", "Give an array, e.g. [{\"beat\":0,\"bpm\":120}]." }, error);
            points.clear();
            int n = 0;
            for (const auto& item : *a["points"].getArray())
            {
                TempoPoint p;
                if (! item.isObject() || ! finiteNumber (item["beat"], p.beat) || ! finiteNumber (item["bpm"], p.bpm))
                    return refuse (TempoMap::Refusal { "Point " + std::to_string (n) + " needs a 'beat' and a 'bpm' that are numbers.",
                                                       "Give each point as {\"beat\":4,\"bpm\":140}; the beat is in quarter notes from the start." }, error);
                if (item.hasProperty ("ramp"))
                {
                    if (! item["ramp"].isBool())
                        return refuse (TempoMap::Refusal { "Point " + std::to_string (n) + " has a 'ramp' that is not true or false.", "Give \"ramp\":true or \"ramp\":false, or leave it out." }, error);
                    p.ramp = (bool) item["ramp"];
                }
                points.push_back (p);
                ++n;
            }
        }
        if (a.hasProperty ("meters"))
        {
            if (! a["meters"].isArray())
                return refuse (TempoMap::Refusal { "'meters' must be a list of {bar, numerator, denominator}.", "Give an array, e.g. [{\"bar\":1,\"numerator\":4,\"denominator\":4}]." }, error);
            meters.clear();
            int n = 0;
            for (const auto& item : *a["meters"].getArray())
            {
                MeterPoint m;
                if (! item.isObject() || ! wholeNumber (item["bar"], m.bar) || ! wholeNumber (item["numerator"], m.numerator)
                    || ! wholeNumber (item["denominator"], m.denominator))
                    return refuse (TempoMap::Refusal { "Meter " + std::to_string (n) + " needs 'bar', 'numerator' and 'denominator' as whole numbers.",
                                                       "Give each meter as {\"bar\":5,\"numerator\":3,\"denominator\":4}." }, error);
                meters.push_back (m);
                ++n;
            }
        }

        const auto before = tempoMapJson (session.tempo);
        TempoMap::Refusal refusal;
        bool changed = false;
        std::vector<Session::BeatMove> moves;
        if (! editor.setTempoMap (points, meters, refusal, dryRun, changed, &moves)) return refuse (refusal, error);
        juce::Array<juce::var> moveList;
        for (const auto& mv : moves)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("kind", mv.kind);
            if (mv.track >= 0) o->setProperty ("track", mv.track);
            o->setProperty (mv.kind == "marker" ? "marker" : "clip", mv.index);
            o->setProperty ("from_samples", juce::String (mv.from));
            o->setProperty ("to_samples", juce::String (mv.to));
            if (mv.fromLength != mv.toLength)
            {
                o->setProperty ("from_length_samples", juce::String (mv.fromLength));
                o->setProperty ("to_length_samples", juce::String (mv.toLength));
            }
            if (mv.playlist.isNotEmpty()) o->setProperty ("playlist", mv.playlist); // a clip on a playlist that does not play
            moveList.add (juce::var (o));
        }
        juce::var after;
        if (dryRun)
        {
            TempoMap probe = session.tempo;
            probe.points = points;
            probe.meters = meters;
            after = tempoMapJson (probe);
        }
        else
        {
            after = tempoMapJson (session.tempo);
        }
        return object ({ { "before", before }, { "after", after }, { "changed", changed }, { "applied", ! dryRun }, { "moves", juce::var (moveList) } });
    }
    if (name == "convert_time")
    {
        // Exactly one position; a beat only inside a bar. Every refusal says why and what would work, and nothing is changed.
        static constexpr const char* kKeys[] = { "bar", "beats", "ticks", "samples", "seconds" };
        int given = 0;
        const char* key = nullptr;
        for (auto* k : kKeys)
            if (a.hasProperty (k)) { ++given; key = k; }
        const bool hasBeat = a.hasProperty ("beat");
        if (hasBeat && ! a.hasProperty ("bar"))
            return refuse (TempoMap::Refusal { "'beat' is a place inside a bar, so it needs 'bar'.",
                                               "Give {\"bar\":5,\"beat\":2} (both 1-based), or 'beats' for quarter notes from the start of the project." }, error);
        if (given != 1)
            return refuse (TempoMap::Refusal { "Give exactly one position: bar, beats, ticks, samples or seconds (got " + std::to_string (given) + ").",
                                               "Give one, e.g. {\"bar\":5} or {\"seconds\":8}." }, error);

        const juce::ScopedLock sl (session.lock);
        const TempoMap& map = session.tempo;
        if (! (map.sampleRate > 0.0))
            return refuse (TempoMap::Refusal { "The session has no sample rate yet.", "Add an audio file or open a project first, so the rate is set." }, error);

        const std::string k = key;
        double value = 0.0;
        if (! finiteNumber (a[key], value))
            return refuse (TempoMap::Refusal { "'" + k + "' must be a finite number.", "Give a number, not text." }, error);

        double beats = 0.0;
        if (k == "bar")
        {
            if (value < 1.0 || value != std::floor (value) || value > 1.0e7)
                return refuse (TempoMap::Refusal { "'bar' must be a whole bar number from 1 (got " + TempoMap::numText (value) + ").",
                                                   "Give a bar from 1 up; for a place inside the bar, add 'beat' (1-based)." }, error);
            const int bar = (int) value;
            const double start = map.beatOfBar (bar);
            double offset = 0.0;
            if (hasBeat)
            {
                double beat = 0.0;
                if (! finiteNumber (a["beat"], beat) || beat < 1.0)
                    return refuse (TempoMap::Refusal { "'beat' must be a number from 1 (the first beat of the bar).", "Give a beat from 1, e.g. {\"bar\":5,\"beat\":2.5}." }, error);
                const double length = map.beatsPerBarAt (start);
                offset = beat - 1.0;
                if (offset >= length - TempoMap::kGridEps)
                    return refuse (TempoMap::Refusal { "beat " + TempoMap::numText (beat) + " is past the end of bar " + std::to_string (bar) + ", which has "
                                                           + TempoMap::numText (length) + " beats.",
                                                       "Give a beat from 1 up to, not including, " + TempoMap::numText (length + 1) + "; a later beat is in the next bar." }, error);
            }
            beats = start + offset;
        }
        else if (value < 0.0)
        {
            return refuse (TempoMap::Refusal { "'" + k + "' is negative (" + TempoMap::numText (value) + "); a position is 0 or later.",
                                               "Give 0 or a positive value." }, error);
        }
        else if (k == "beats")
            beats = value;
        else if (k == "ticks")
            beats = value / (double) kTicksPerBeat;
        else if (k == "samples")
            beats = map.samplesToBeats (value);
        else
            beats = map.samplesToBeats (value * map.sampleRate);

        if (beats > TempoMap::kMaxBeat)
            return refuse (TempoMap::Refusal { "The position is past beat 10000000 (" + TempoMap::numText (beats) + "), the longest the map holds.",
                                               "Give a position before that." }, error);

        const double sample = map.beatsToSamples (beats);
        const auto bb = map.barBeatAt (sample);
        return object ({ { "bar", bb.bar }, { "beat", bb.beat + bb.fraction }, { "beats", beats },
                         { "ticks", (juce::int64) beatsToTicks (beats) }, { "samples", (juce::int64) std::llround (sample) },
                         { "seconds", sample / map.sampleRate } });
    }
    if (name == "set_layering")
    {
        // layered mode and the crossfade length: each is one undo step (a structural change; they are not grouped in a Gesture)
        if (! a.hasProperty ("layered") && ! a.hasProperty ("crossfade_ms"))
        { error = "Give 'layered' (true or false) and/or 'crossfade_ms' (0 to 2000)."; return {}; }
        bool layeredOn = false;
        if (a.hasProperty ("layered"))
        {
            if (! a["layered"].isBool()) { error = "'layered' must be true or false."; return {}; }
            layeredOn = (bool) a["layered"];
        }
        int crossfade = 0;
        if (a.hasProperty ("crossfade_ms") && (! wholeNumber (a["crossfade_ms"], crossfade) || crossfade < 0 || crossfade > 2000))
        { error = "'crossfade_ms' must be a whole number of milliseconds, 0 to 2000."; return {}; }
        if (a.hasProperty ("layered") && ! editor.setLayered (layeredOn)) return {};
        if (a.hasProperty ("crossfade_ms") && ! editor.setCrossfadeMs (crossfade, error)) return {};
        return session.describe();
    }
    if (name == "set_time_signature")
    {
        int num = 0, den = 0;
        if (! a.hasProperty ("numerator") || ! wholeNumber (a["numerator"], num) || num < 1 || num > 32)
        { error = "'numerator' must be a whole number from 1 to 32 (beats per bar)."; return {}; }
        if (! a.hasProperty ("denominator") || ! wholeNumber (a["denominator"], den)
            || (den != 1 && den != 2 && den != 4 && den != 8 && den != 16 && den != 32))
        { error = "'denominator' must be 1, 2, 4, 8, 16 or 32."; return {}; }
        editor.setSignature (num, den);
        return session.describe();
    }
    if (name == "add_marker")
    {
        const auto at = position (a, "at", error);
        if (! at) return {};
        const auto label = a.hasProperty ("name") ? a["name"].toString().trim() : juce::String();
        if (a.hasProperty ("lock") && (! a["lock"].isString() || (a["lock"].toString() != "beats" && a["lock"].toString() != "samples")))
        { error = "'lock' must be 'beats' or 'samples'."; return {}; }
        const bool beatLocked = a.hasProperty ("lock") && a["lock"].toString() == "beats";
        const int index = editor.addMarker (label.isEmpty() ? juce::String ("Marker") : label, *at, beatLocked);
        auto d = session.describe();
        d.getDynamicObject()->setProperty ("added_index", index);
        return d;
    }
    if (name == "set_marker")
    {
        int marker = indexArg (a, "marker", error);
        if (marker < 0) return {};
        const bool moves = a.hasProperty ("at_seconds") || a.hasProperty ("at_beats"), renames = a.hasProperty ("name"), locks = a.hasProperty ("lock");
        if (! moves && ! renames && ! locks) { error = "Give at least one of 'at_seconds', 'at_beats', 'name' or 'lock'."; return {}; }
        // everything is checked before anything changes
        std::optional<juce::int64> at;
        if (moves)
        {
            at = position (a, "at", error);
            if (! at) return {};
        }
        if (renames && (! a["name"].isString() || a["name"].toString().trim().isEmpty())) { error = "'name' must be text that is not empty."; return {}; }
        if (locks && ! lockArg (a["lock"], error)) return {};
        {
            const juce::ScopedLock sl (session.lock);
            if (marker >= (int) session.markers.size()) { error = "No marker " + juce::String (marker) + " (there are " + juce::String ((int) session.markers.size()) + ")."; return {}; }
        }
        {
            Gesture g (editor, "Edit marker");
            if (renames && ! editor.renameMarker (marker, a["name"].toString(), error)) return {};
            // the lock first: an unlocked marker then lands on the sample asked for, not on the nearest tick
            if (locks && ! editor.setMarkerLock (marker, a["lock"].toString() == "beats", error, &marker)) return {};
            if (at && ! editor.moveMarker (marker, *at, error, &marker)) return {};
        }
        const juce::ScopedLock sl (session.lock);
        const auto& m = session.markers[(size_t) marker];
        return object ({ { "marker", marker }, { "name", m.name }, { "at", placeAt (session.tempo, m.start) }, { "lock", m.beatLocked ? "beats" : "samples" } });
    }
    if (name == "remove_marker")
    {
        const int marker = indexArg (a, "marker", error);
        if (marker < 0) return {};
        return editor.removeMarker (marker, error) ? session.describe() : juce::var();
    }
    if (name == "set_grid")
    {
        for (const char* k : { "snap", "metronome" })
            if (a.hasProperty (k) && ! a[k].isBool()) { error = "'" + juce::String (k) + "' must be true or false."; return {}; }
        std::optional<Grid> grid;
        if (a.hasProperty ("grid"))
        {
            for (const Grid g : kGrids)
                if (a["grid"].isString() && a["grid"].toString().trim().equalsIgnoreCase (gridName (g))) grid = g;
            if (! grid) { error = "'grid' must be one of:"; for (const Grid g : kGrids) error << " \"" << gridName (g) << "\""; return {}; }
        }
        if (! grid && ! a.hasProperty ("snap") && ! a.hasProperty ("metronome")) { error = "Give 'grid', 'snap' or 'metronome'."; return {}; }
        if (grid) editor.setGrid (*grid);
        if (a.hasProperty ("snap")) editor.setSnap ((bool) a["snap"]);
        if (a.hasProperty ("metronome")) editor.setMetronome ((bool) a["metronome"]);
        const juce::ScopedLock sl (session.lock);
        return object ({ { "grid", gridName (session.grid) }, { "snap", session.snapOn }, { "metronome", session.metronomeOn } });
    }
    if (name == "get_monitor_chain")
        return monitorChain (error);
    if (name == "set_loop")
    {
        const auto start = position (a, "start", error);
        if (! start) return {};
        const auto end = position (a, "end", error);
        if (! end) return {};
        if (*end <= *start) { error = "The loop end must be after its start."; return {}; }
        if (a.hasProperty ("on") && ! a["on"].isBool()) { error = "'on' must be true or false."; return {}; }
        editor.setLoop (*start, *end, a.hasProperty ("on") ? (bool) a["on"] : true);
        return session.describe();
    }
    if (name == "set_punch")
    {
        // every argument is checked before the punch is touched: Editor::setPunch refuses with the reason and changes nothing
        if (a.hasProperty ("on") && ! a["on"].isBool()) { error = "'on' must be true or false."; return {}; }
        const auto start = position (a, "start", error);
        if (! start) return {};
        const auto end = position (a, "end", error);
        if (! end) return {};
        if (*end <= *start) { error = "The punch end must be after its start."; return {}; }
        juce::String punchError;
        if (! editor.setPunch (a.hasProperty ("on") ? (bool) a["on"] : true, *start, *end, punchError)) { error = punchError; return {}; }
        return session.describe();
    }
    if (name == "set_master")
    {
        if (! a.hasProperty ("master_db")) { error = "Give 'master_db' (-100 to +12)."; return {}; }
        double db = 0.0;
        if (! finiteNumber (a["master_db"], db)) { error = "'master_db' must be a number (-100 to +12 dB)."; return {}; }
        if (! (db >= -100.0 && db <= 12.0)) { error = "'master_db' must be -100 to +12 dB (got " + juce::String (db) + ")."; return {}; }
        editor.setMasterDb ((float) db);
        return session.describe();
    }
    if (name == "undo" || name == "redo")
    {
        // the same history as the window's Undo and Redo (Editor): the answer names the edit, and both flags say what is left
        const bool undoing = name == "undo";
        const auto label = undoing ? editor.undoLabel() : editor.redoLabel();
        if (undoing ? ! editor.canUndo() : ! editor.canRedo())
        {
            error = undoing ? "Nothing to undo: no edit is in the history."
                            : "Nothing to redo: no edit has been undone.";
            return {};
        }
        if (! (undoing ? editor.undo() : editor.redo()))
        {
            error = "The edit cannot be " + juce::String (undoing ? "undone" : "redone") + ": the number of tracks changed since it was made.";
            return {};
        }
        auto d = session.describe();
        d.getDynamicObject()->setProperty (undoing ? "undone" : "redone", label);
        d.getDynamicObject()->setProperty ("can_undo", editor.canUndo());
        d.getDynamicObject()->setProperty ("can_redo", editor.canRedo());
        return d;
    }
    handled = false;
    return {};
}

juce::var McpServer::callEngine (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name == "get_engine_stats")
    {
        // every argument is checked before anything runs: a refusal measures nothing and changes nothing
        double seconds = 10.0, fromSeconds = 0.0;
        int blockFrames = 512;
        if (a.hasProperty ("seconds") && (! finiteNumber (a["seconds"], seconds) || seconds <= 0.0 || seconds > 60.0))
            return refuse (TempoMap::Refusal { "'seconds' must be a number above 0 and at most 60.", "Give e.g. {\"seconds\":10}, or leave it out for 10 s." }, error);
        if (a.hasProperty ("from_seconds") && (! finiteNumber (a["from_seconds"], fromSeconds) || fromSeconds < 0.0))
            return refuse (TempoMap::Refusal { "'from_seconds' must be a number, 0 or later.", "Give where the measure starts in seconds, e.g. {\"from_seconds\":0}, or leave it out." }, error);
        if (a.hasProperty ("block_frames") && (! wholeNumber (a["block_frames"], blockFrames) || blockFrames < 16 || blockFrames > 8192))
            return refuse (TempoMap::Refusal { "'block_frames' must be a whole number from 16 to 8192.", "Give e.g. {\"block_frames\":512}, or leave it out for 512." }, error);

        if (a.hasProperty ("parallel") && ! a["parallel"].isBool())
            return refuse (TempoMap::Refusal { "'parallel' must be true or false.", "Give e.g. {\"parallel\":true}, or leave it out for the setting." }, error);
        // the setting is changed for this measure only and put back after it; a render holds the engine, so none is changed then
        const bool previousParallel = session.parallelTracks();
        const bool wantParallel = a.hasProperty ("parallel") ? (bool) a["parallel"] : previousParallel;
        if (session.renderRunning())
            return refuse (TempoMap::Refusal { "A render is running, and it holds the engine.", "Wait for the render to finish, or cancel it, then measure." }, error);
        if (wantParallel != previousParallel)
            session.setParallelTracks (wantParallel);
        TempoMap::Refusal refusal;
        const bool measureOk = session.measureEngine (fromSeconds, seconds, blockFrames, refusal);
        const int workersUsed = session.trackWorkers();
        if (wantParallel != previousParallel)
            session.setParallelTracks (previousParallel);
        if (! measureOk)
            return refuse (refusal, error);

        std::vector<Session::EngineNodeReport> nodes;
        juce::int64 blocks = 0, overBudget = 0;
        double loadSum = 0.0, loadPeak = 0.0, rate = 0.0;
        bool projectOpen = false;
        juce::String openProject;
        {
            const juce::ScopedLock sl (session.lock);
            nodes = session.engineNodesLocked();
            blocks = session.engineStats.whole.blocks;
            loadSum = session.engineStats.whole.loadSum;
            loadPeak = session.engineStats.whole.loadPeak;
            overBudget = session.engineStats.overBudget;
            rate = session.sampleRate;
            openProject = session.projectFile.getFullPathName();
        }
        const double averagePercent = blocks > 0 ? 100.0 * loadSum / (double) blocks : 0.0;
        const double peakPercent = 100.0 * loadPeak;
        const auto measuredJson = object ({ { "blocks", blocks }, { "block_frames", blockFrames }, { "sample_rate", rate },
                                        { "load_percent_average", averagePercent }, { "load_percent_peak", peakPercent },
                                        { "over_budget_blocks", overBudget }, { "parallel", wantParallel },
                                        { "workers", wantParallel ? workersUsed : 0 } });
        juce::Array<juce::var> nodeList;
        for (const auto& node : nodes)
            nodeList.add (engineNodeJson (node));

        // the window's own report: read, not waited for; a missing or corrupt one is a note
        juce::var windowJson;
        juce::StringArray advice = engineAdvice (nodes, peakPercent, overBudget, blocks, blockFrames);
        if (windowReport == juce::File())
        {
            windowJson = object ({ { "note", "This server has no window report path, so the window's own figures are not read." } });
            advice.add ("No window report yet: play or record in the Olympus window, and its load, overruns and ring fill are written beside its log.");
        }
        else
        {
            gui::EngineReport win;
            juce::String note;
            if (gui::readEngineReport (windowReport, win, note))
            {
                const auto now = juce::Time::currentTimeMillis();
                windowJson = gui::engineReportToVar (win);   // a var owns its object: the pointer is taken from it, not from a temporary
                auto* o = windowJson.getDynamicObject();
                o->setProperty ("path", windowReport.getFullPathName());
                o->setProperty ("age_seconds", (double) (now - win.writtenAt) / 1000.0);
                o->setProperty ("project_is_open_here", win.project.isNotEmpty() && juce::File (win.project) == juce::File (openProject));
                // only this project's report is compared: another project's (or an unsaved session's) figures say nothing about this one
                if (o->getProperty ("project_is_open_here"))
                    advice.add ("The window's last report (" + juce::String ((now - win.writtenAt) / 1000) + " s old) gives load "
                                + juce::String (win.loadPercentAverage, 1) + "% average and " + juce::String (win.loadPercentPeak, 1) + "% peak, "
                                + juce::String (win.overruns) + " overruns, " + juce::String (win.droppedSamples) + " dropped samples and a ring fill of "
                                + juce::String (win.ringFillPercent, 1) + "%: those are the device's own counts, so trust them over this offline measure.");
                else if (win.project.isEmpty())
                    advice.add ("The window's last report is for an unsaved session, not this project, so it is not compared with this measure.");
                else
                    advice.add ("The window's last report is for another project (" + win.project + "), not this one, so it is not compared with this measure.");
            }
            else
            {
                windowJson = object ({ { "path", windowReport.getFullPathName() }, { "note", note } });
                advice.add ("No window report yet: play or record in the Olympus window, and its load, overruns and ring fill are written beside its log.");
            }
        }
        juce::Array<juce::var> adviceList;
        for (const auto& line : advice)
            adviceList.add (line);
        return object ({ { "measured", measuredJson }, { "nodes", nodeList },
                         { "slowest", nodes.empty() ? juce::var() : engineNodeJson (nodes.front()) },
                         { "advice", adviceList }, { "window", windowJson } });
    }
    if (listen::Tools::handles (name))
        return listen::Tools (session, editor, snapshotStore).call (name, a, error);
    if (name == "analyze_audio")
    {
        const bool hasFile = a.hasProperty ("file") && ! a["file"].isVoid();
        if (hasFile && (! a["file"].isString() || a["file"].toString().trim().isEmpty()))
        {
            error = "Give a valid 'file' path (or omit 'file').";
            return {};
        }
        const bool hasTrack = a.hasProperty ("track") && ! a["track"].isVoid();
        if (hasTrack && a["track"].isString() && a["track"].toString().trim().isEmpty())
        {
            error = "Give 'track' (a track number from 0, or a track name), or omit 'track' to analyze the whole mix.";
            return {};
        }
        if (hasFile && hasTrack)
        {
            error = "Give either 'file' or 'track', not both.";
            return {};
        }

        juce::String target = "modern_pop";
        if (a.hasProperty ("target") && ! a["target"].isVoid())
        {
            const auto t = a["target"].toString().trim();
            if (t.isNotEmpty())
            {
                const auto lower = t.toLowerCase();
                if (lower != "modern_pop" && lower != "pop" && lower != "streaming"
                    && lower != "electronic" && lower != "rock" && lower != "acoustic" && lower != "flat")
                {
                    error = "Unknown 'target' curve '" + t + "'. Use: modern_pop, electronic, rock, acoustic, or flat.";
                    return {};
                }
                target = lower;
            }
        }

        double targetLufs = -14.0;
        if (a.hasProperty ("target_lufs") && ! a["target_lufs"].isVoid())
        {
            if (! (a["target_lufs"].isDouble() || a["target_lufs"].isInt() || a["target_lufs"].isInt64()))
            {
                error = "'target_lufs' must be a number in [-60.0, 0.0].";
                return {};
            }
            const double v = (double) a["target_lufs"];
            if (! std::isfinite (v) || v < -60.0 || v > 0.0)
            {
                error = "'target_lufs' must be between -60.0 and 0.0.";
                return {};
            }
            targetLufs = v;
        }
        listen::Range range;
        if (! range.read (a, error))
            return {};
        bool curve = false;
        if (a.hasProperty ("spectrum_curve") && ! a["spectrum_curve"].isVoid())
        {
            if (! a["spectrum_curve"].isBool()) { error = "'spectrum_curve' must be true or false."; return {}; }
            curve = (bool) a["spectrum_curve"];
        }
        const auto answer = [&] (const analyze::AnalysisResult& result)
        {
            auto v = result.toVar();
            if (range.given) v.getDynamicObject()->setProperty ("start_seconds", range.start);
            if (curve) v["spectrum"].getDynamicObject()->setProperty ("curve", result.curveVar());
            return v;
        };

        if (hasFile)
        {
            juce::AudioBuffer<float> buf;
            double rate = 0.0;
            if (! listen::readSoundFile (resolvePath (a["file"].toString()), buf, rate, error) || ! range.cut (buf, rate, error))
                return {};
            return listen::shortNumbers (answer (analyze::analyzeBuffer (buf, rate, target, targetLufs)));
        }

        struct TempDirGuard
        {
            juce::File dir;
            ~TempDirGuard() { dir.deleteRecursively(); }
        };
        const TempDirGuard tempGuard {
            juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("olympus-analyze-" + juce::Uuid().toString())
        };

        if (hasTrack)
        {
            const int trackIdx = session.findTrack (a["track"], error);
            if (trackIdx < 0)
                return {};
            juce::String trackName;
            {
                const juce::ScopedLock sl (session.lock);
                if (trackIdx < (int) session.tracks.size())
                    trackName = session.tracks[(size_t) trackIdx]->name;
            }

            RenderOptions opts;
            opts.folder = tempGuard.dir;
            opts.writeStems = true;
            opts.writeMix = false;
            opts.bits = 32;
            RenderResult res;
            if (! session.renderStems (opts, res, error))
                return {};

            const juce::String prefix = juce::String (trackIdx + 1).paddedLeft ('0', 2) + "-";
            juce::File stemFile;
            for (const auto& s : res.stems)
            {
                const juce::File f (s.file);
                if (f.getFileName().startsWith (prefix))
                {
                    stemFile = f;
                    break;
                }
            }
            if (! stemFile.existsAsFile())
            {
                error = "Track '" + trackName + "' is muted or not soloed, so it produces no audio.";
                return {};
            }

            juce::AudioBuffer<float> buf;
            double rate = 0.0;
            if (! listen::readSoundFile (stemFile, buf, rate, error) || ! range.cut (buf, rate, error))
                return {};
            return listen::shortNumbers (answer (analyze::analyzeBuffer (buf, rate > 0.0 ? rate : session.sampleRate, target, targetLufs)));
        }

        RenderOptions opts;
        opts.folder = tempGuard.dir;
        opts.writeStems = true;
        opts.writeMix = true;
        opts.bits = 32;
        RenderResult res;
        if (! session.renderStems (opts, res, error))
            return {};

        analyze::AnalysisResult mixAnalysis;
        double effectiveRate = 0.0;
        {
            juce::AudioBuffer<float> mixBuf;
            double mixRate = 0.0;
            if (! listen::readSoundFile (juce::File (res.mixFile), mixBuf, mixRate, error) || ! range.cut (mixBuf, mixRate, error))
                return {};
            effectiveRate = mixRate > 0.0 ? mixRate : session.sampleRate;
            mixAnalysis = analyze::analyzeBuffer (mixBuf, effectiveRate, target, targetLufs);
        }

        std::vector<analyze::TrackSummary> trackSummaries;
        std::vector<std::array<double, pdsp::bands::kCount>> trackBands;
        trackSummaries.reserve (res.stems.size());
        trackBands.reserve (res.stems.size());
        double loudestBandDb = -120.0;
        {
            juce::AudioBuffer<float> sb;
            for (const auto& s : res.stems)
            {
                double sRate = 0.0;
                if (! listen::readSoundFile (juce::File (s.file), sb, sRate, error) || ! range.cut (sb, sRate, error))
                    return {};
                analyze::TrackSummary summary;
                std::array<double, pdsp::bands::kCount> bands {};
                analyze::analyzeTrackForMasking (s.track, sb, effectiveRate, summary, bands, loudestBandDb);
                trackSummaries.push_back (std::move (summary));
                trackBands.push_back (bands);
            }
        }
        const auto masking = analyze::buildMaskingResult (std::move (trackSummaries), trackBands, loudestBandDb);
        const auto maskingVar = masking.toVar();
        const auto trackList = maskingVar["tracks"];
        maskingVar.getDynamicObject()->removeProperty ("tracks");   // said once, beside it
        return listen::shortNumbers (object ({ { "mix", answer (mixAnalysis) },
                                               { "tracks", trackList },
                                               { "masking", maskingVar } }));
    }

    if (name == "render_stems")
    {
        if (! a.hasProperty ("folder") || ! a["folder"].isString() || a["folder"].toString().trim().isEmpty())
        { error = "Give 'folder': a non-empty folder path."; return {}; }
        RenderOptions o;
        o.folder = resolvePath (a["folder"].toString().trim());
        if (a.hasProperty ("tail_seconds"))
        {
            double tail = 0.0;
            if (! finiteNumber (a["tail_seconds"], tail) || tail < 0.0 || tail > limits::kTailSeconds)
            { error = "'tail_seconds' must be a number from 0 to 60."; return {}; }
            o.tailSeconds = tail;
        }
        if (a.hasProperty ("mix"))
        {
            if (! a["mix"].isBool()) { error = "'mix' must be true or false."; return {}; }
            o.writeMix = (bool) a["mix"];
        }
        if (a.hasProperty ("bits"))
        {
            int bits = 0;
            if (! wholeNumber (a["bits"], bits) || (bits != 16 && bits != 24 && bits != 32))
            { error = "'bits' must be 16, 24 or 32."; return {}; }
            o.bits = bits;
        }
        RenderResult r;
        if (! session.renderStems (o, r, error)) return {};
        juce::Array<juce::var> stems;
        for (auto& s : r.stems) stems.add (object ({ { "track", s.track }, { "file", s.file }, { "peak_db", s.peakDb } }));
        return object ({ { "stems", stems }, { "mix", r.mixFile }, { "mix_peak_db", r.mixPeakDb }, { "seconds", r.seconds } });
    }
    handled = false;
    return {};
}

juce::var McpServer::callHistory (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name == "save_snapshot" || name == "list_snapshots" || name == "restore_snapshot" || name == "delete_snapshot")
    {
        const auto fail = [&error] (const juce::String& why, const juce::String& fix)
        {
            error = why + " " + fix;
            return object ({ { "why", why }, { "fix", fix } });
        };
        const auto summaryJson = [] (const juce::XmlElement& xml) { return snapshots::summaryOf (xml); };
        snapshotStore.syncFromDisk (session.projectFile);
        if (name == "list_snapshots")
        {
            const auto now = editor.captureSnapshot();
            juce::Array<juce::var> items;
            for (const auto& sn : snapshotStore.all())
            {
                auto d = summaryJson (*sn.xml);
                d.getDynamicObject()->setProperty ("name", sn.name);
                d.getDynamicObject()->setProperty ("note", sn.note);
                d.getDynamicObject()->setProperty ("created", sn.created);
                d.getDynamicObject()->setProperty ("project", sn.project.getFullPathName());
                d.getDynamicObject()->setProperty ("bytes", sn.bytes);
                d.getDynamicObject()->setProperty ("on_disk", sn.onDisk);
                d.getDynamicObject()->setProperty ("identical_to_now", now != nullptr && sn.project == session.projectFile && now->isEquivalentTo (sn.xml.get(), true));
                items.add (d);
            }
            return object ({ { "snapshots", items }, { "count", snapshotStore.size() }, { "max", snapshots::kMaxSnapshots }, { "not_shown", snapshotStore.numNotShown() } });
        }
        if (! a["name"].isString() || a["name"].toString().trim().isEmpty() || a["name"].toString().trim().length() > snapshots::kMaxNameChars)
            return fail ("'name' must be text of 1 to " + juce::String (snapshots::kMaxNameChars) + " characters.", "Give e.g. {\"name\":\"before the mix\"}.");
        const auto snapName = a["name"].toString().trim();
        const int at = snapshotStore.find (snapName);
        if (name == "save_snapshot")
        {
            bool replace = false;
            if (a.hasProperty ("replace") && ! a["replace"].isVoid())
            {
                if (! a["replace"].isBool()) return fail ("'replace' must be true or false.", "Give {\"replace\":true}, or leave it out.");
                replace = (bool) a["replace"];
            }
            juce::String note;
            if (a.hasProperty ("note") && ! a["note"].isVoid())
            {
                if (! a["note"].isString() || a["note"].toString().length() > snapshots::kMaxNoteChars)
                    return fail ("'note' must be text of at most " + juce::String (snapshots::kMaxNoteChars) + " characters.", "Shorten it, or leave it out.");
                note = a["note"].toString();
            }
            bool toDisk = at >= 0 && snapshotStore.all()[(std::size_t) at].onDisk;
            if (a.hasProperty ("to_disk") && ! a["to_disk"].isVoid())
            {
                if (! a["to_disk"].isBool()) return fail ("'to_disk' must be true or false.", "Give {\"to_disk\":true}, or leave it out.");
                toDisk = (bool) a["to_disk"];
            }
            if (toDisk && session.projectFile == juce::File())
                return fail ("A snapshot can be written to disk only beside a saved project, and this project has no file yet.", "Run save_project first, or leave 'to_disk' out to keep it in memory.");
            if (at >= 0 && ! replace)
                return fail ("A snapshot called '" + snapshotStore.all()[(std::size_t) at].name + "' exists.", "Give {\"replace\":true} to replace it, or another name.");
            if (at < 0 && snapshotStore.size() >= snapshots::kMaxSnapshots)
                return fail ("The server keeps at most " + juce::String (snapshots::kMaxSnapshots) + " snapshots and all are used (" + snapshotStore.names() + ").",
                             "Delete one with delete_snapshot, or replace one with {\"replace\":true}.");
            snapshots::Snapshot sn;
            sn.name = snapName;
            sn.note = note;
            sn.created = juce::Time::getCurrentTime().toISO8601 (true);
            sn.project = session.projectFile;
            sn.xml = editor.captureSnapshot();
            if (sn.xml == nullptr) return fail ("The project could not be captured.", "Try again.");
            sn.bytes = (int) sn.xml->toString().getNumBytesAsUTF8();
            sn.onDisk = toDisk;
            if (toDisk && ! snapshots::Store::writeFile (sn, session.projectFile, error)) return {};
            // the file goes only when it is this project's: after a Save As the other project keeps its own snapshot
            if (! toDisk && at >= 0 && snapshotStore.all()[(std::size_t) at].onDisk && snapshotStore.all()[(std::size_t) at].project == session.projectFile
                && ! snapshots::Store::deleteFileOf (session.projectFile, snapName, error))
                return fail (error, "Check that its folder can be written, or save it with {\"to_disk\":true}.");
            auto d = summaryJson (*sn.xml);
            d.getDynamicObject()->setProperty ("on_disk", toDisk);
            d.getDynamicObject()->setProperty ("saved", snapName);
            d.getDynamicObject()->setProperty ("replaced", at >= 0);
            d.getDynamicObject()->setProperty ("bytes", sn.bytes);
            d.getDynamicObject()->setProperty ("project", sn.project.getFullPathName());
            snapshotStore.put (std::move (sn));
            d.getDynamicObject()->setProperty ("count", snapshotStore.size());
            return d;
        }
        if (at < 0)
            return fail ("No snapshot called '" + snapName + "' (" + snapshotStore.names() + ").", "Use a name from list_snapshots.");
        if (name == "delete_snapshot")
        {
            const auto removed = snapshotStore.all()[(std::size_t) at].name;
            if (snapshotStore.all()[(std::size_t) at].onDisk
                && ! snapshots::Store::deleteFileOf (snapshotStore.all()[(std::size_t) at].project, removed, error))   // beside the project it was taken in
                return fail (error, "Check that its folder can be written, and delete it again.");
            snapshotStore.remove (at);
            return object ({ { "deleted", removed }, { "count", snapshotStore.size() } });
        }
        // restore_snapshot
        bool dryRun = false;
        if (a.hasProperty ("dry_run") && ! a["dry_run"].isVoid())
        {
            if (! a["dry_run"].isBool()) return fail ("'dry_run' must be true or false.", "Give {\"dry_run\":true}, or leave it out.");
            dryRun = (bool) a["dry_run"];
        }
        const auto sn = snapshotStore.all()[(std::size_t) at];   // a copy: the store is not touched while it restores
        if (sn.project != session.projectFile)
            return fail ("The snapshot '" + sn.name + "' was taken in " + (sn.project == juce::File() ? juce::String ("a project that was not saved yet") : sn.project.getFullPathName())
                             + ", and the project now is " + (session.projectFile == juce::File() ? juce::String ("not saved") : session.projectFile.getFullPathName()) + ": its audio paths would point to the wrong folder.",
                         "Save the project to the path the snapshot was taken in (save_project) and restore again, or take a new snapshot here.");
        const auto now = editor.captureSnapshot();
        const bool identical = now != nullptr && now->isEquivalentTo (sn.xml.get(), true);
        if (dryRun)
            return object ({ { "dry_run", true }, { "restored", false }, { "would_change", ! identical }, { "snapshot", summaryJson (*sn.xml) }, { "now", now != nullptr ? summaryJson (*now) : juce::var() } });
        if (! editor.restoreSnapshot (*sn.xml, "Restore snapshot '" + sn.name + "'", error))
            return {};
        auto d = session.describe();
        d.getDynamicObject()->setProperty ("restored", sn.name);
        d.getDynamicObject()->setProperty ("can_undo", editor.canUndo());
        return d;
    }

    if (name == "get_journal" || name == "set_journal_file" || name == "replay_journal")
    {
        const auto fail = [&error] (const juce::String& why, const juce::String& fix)
        {
            error = why + " " + fix;
            return object ({ { "why", why }, { "fix", fix } });
        };
        if (name == "set_journal_file")
        {
            if (! a.hasProperty ("path") || a["path"].isVoid() || (a["path"].isString() && a["path"].toString().trim().isEmpty()))
            {
                journalFile = juce::File();
                return object ({ { "journal_file", "" } });
            }
            if (! a["path"].isString() || ! a["path"].toString().trim().endsWithIgnoreCase (".jsonl"))
                return fail ("'path' must be a file name ending in .jsonl.", "Give e.g. {\"path\":\"/music/song.journal.jsonl\"}, or leave it out to stop.");
            const auto f = resolvePath (a["path"].toString().trim());
            if (! f.getParentDirectory().createDirectory().wasOk())
                return fail ("Cannot make the folder " + f.getParentDirectory().getFullPathName() + ".", "Give a path in a folder that can be written.");
            journalFile = f;
            return object ({ { "journal_file", f.getFullPathName() } });
        }
        if (name == "get_journal")
        {
            int limit = 100;
            if (a.hasProperty ("limit") && (! wholeNumber (a["limit"], limit) || limit < 1 || limit > 1000))
                return fail ("'limit' must be a whole number from 1 to 1000.", "Give e.g. {\"limit\":100}, or leave it out.");
            bool sinceSave = false;
            if (a.hasProperty ("since_last_save") && ! a["since_last_save"].isVoid())
            {
                if (! a["since_last_save"].isBool()) return fail ("'since_last_save' must be true or false.", "Give {\"since_last_save\":true}, or leave it out.");
                sinceSave = (bool) a["since_last_save"];
            }
            const auto from = sinceSave ? afterLastMarker (journal) : 0;
            const int total = (int) journal.size() - from;
            const int first = from + juce::jmax (0, total - limit);
            juce::Array<juce::var> items;
            for (int i = first; i < (int) journal.size(); ++i) items.add (journal[(size_t) i]);
            return object ({ { "entries", items }, { "count", items.size() }, { "total", total }, { "truncated_at_the_start", journalTruncated && ! sinceSave },
                             { "journal_file", journalFile.getFullPathName() } });
        }
        // replay_journal
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return object ({ { "why", error }, { "fix", "Give {\"dry_run\":true}, or leave it out." } });
        std::vector<juce::var> entries;
        if (a.hasProperty ("path") && ! a["path"].isVoid())
        {
            if (! a["path"].isString() || a["path"].toString().trim().isEmpty())
                return fail ("'path' must be the path of a journal file.", "Give the .jsonl file set with set_journal_file, or leave 'path' out.");
            const auto f = resolvePath (a["path"].toString().trim());
            if (! f.existsAsFile()) return fail ("There is no journal file " + f.getFullPathName() + ".", "Give the .jsonl file set with set_journal_file.");
            for (const auto& line : juce::StringArray::fromLines (f.loadFileAsString()))
            {
                juce::var v;
                if (line.trim().isNotEmpty() && juce::JSON::parse (line, v).wasOk() && v.isObject()) entries.push_back (v);
            }
        }
        else
            entries = journal;
        const int from = afterLastMarker (entries);
        std::vector<juce::var> toRun;
        juce::Array<juce::var> skipped;
        for (int i = from; i < (int) entries.size(); ++i)
        {
            const auto& e = entries[(size_t) i];
            if (! (bool) e["ok"]) continue;     // a refused call changed nothing
            const auto t = e["tool"].toString();
            if ((t != "batch" && ! batchable (t, e["arguments"])) || t.endsWith ("_journal") || t == "set_journal_file")
                skipped.add (object ({ { "seq", e["seq"] }, { "tool", t }, { "why", "it writes files, opens or saves a project, or is a journal tool" } }));
            else
                toRun.push_back (e);
        }
        bool changed = false;
        juce::String batchError;
        int ran = 0;
        const bool ok = editor.runBatch ("Replay journal (" + juce::String ((int) toRun.size()) + " calls)", [&] (juce::String& err)
        {
            for (const auto& e : toRun)
            {
                juce::String e2;
                const auto args = e["arguments"].getDynamicObject() != nullptr ? e["arguments"] : object ({});
                call (e["tool"].toString(), args, e2);
                if (e2.isNotEmpty())
                {
                    err = "Entry " + e["seq"].toString() + " (" + e["tool"].toString() + ") was refused when replayed: " + e2;
                    return false;
                }
                ++ran;
            }
            return true;
        }, dryRun, changed, batchError);
        if (! ok)
            return fail (batchError + " Nothing was changed.", "Open the project the journal was recorded from (open_project) and replay again; the journal assumes the state of its last save.");
        return object ({ { "replayed", ran }, { "skipped", skipped }, { "dry_run", dryRun }, { "changed", changed }, { "applied", ! dryRun && changed } });
    }

    if (name == "batch")
    {
        const auto fail = [&error] (const juce::String& why, const juce::String& fix)
        {
            error = why + " " + fix;
            return object ({ { "why", why }, { "fix", fix } });
        };
        if (! a["calls"].isArray() || a["calls"].getArray()->isEmpty())
            return fail ("'calls' must be a list of {tool, arguments} with at least one call.", "Give e.g. {\"calls\":[{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-3}}]}.");
        const auto callList = a["calls"];   // kept: getArray() points into it
        const auto& calls = *callList.getArray();
        if (calls.size() > limits::kBatchCalls)
            return fail ("A batch holds at most " + juce::String (limits::kBatchCalls) + " calls (got " + juce::String (calls.size()) + ").",
                         "Split it into batches of " + juce::String (limits::kBatchCalls) + " or fewer; each is one undo step.");
        bool dryRun = false;
        if (a.hasProperty ("dry_run") && ! a["dry_run"].isVoid())
        {
            if (! a["dry_run"].isBool()) return fail ("'dry_run' must be true or false.", "Give {\"dry_run\":true}, or leave it out.");
            dryRun = (bool) a["dry_run"];
        }
        auto label = "Batch of " + juce::String (calls.size()) + " call" + (calls.size() == 1 ? "" : "s");
        if (a.hasProperty ("label") && ! a["label"].isVoid())
        {
            const auto given = a["label"].isString() ? a["label"].toString().trim() : juce::String();
            if (given.isEmpty() || given.length() > 60) return fail ("'label' must be text of 1 to 60 characters.", "Give a short name for the undo step, or leave it out.");
            label = given;
        }
        // Every call is checked before the first one runs, so a refusal here has changed nothing.
        const auto toolList = tools();   // kept: getArray() points into it
        for (int i = 0; i < calls.size(); ++i)
        {
            const auto& c = calls.getReference (i);
            const auto where = "Call " + juce::String (i) + " ";
            if (! c.isObject() || ! c["tool"].isString())
                return fail (where + "has no 'tool'.", "Each call is {\"tool\":\"<name>\",\"arguments\":{...}}.");
            const auto toolName = c["tool"].toString();
            bool known = false;
            juce::String unknown; // an argument the tool does not have
            if (const auto* list = toolList.getArray())
                for (const auto& t : *list)
                    if (t["name"].toString() == toolName)
                    {
                        known = true;
                        if (c["arguments"].getDynamicObject() != nullptr) unknown = pmcp::unknownArgument (t["inputSchema"], c["arguments"]);
                    }
            if (! known)
                return fail (where + "names '" + toolName + "', which is not a tool.", "Use a name from get_capabilities (tools).");
            if (c.hasProperty ("arguments") && ! c["arguments"].isVoid() && c["arguments"].getDynamicObject() == nullptr) // an array also answers isObject()
                return fail (where + "(" + toolName + ") has 'arguments' that are not an object.", "Give the arguments as an object, or leave them out.");
            if (unknown.isNotEmpty())
                return fail (where + "(" + toolName + "): " + unknown, "Use only the arguments tools/list gives for " + toolName + ".");
            // (call() knows no dry_run for a tool that has none of its own: it would run for real)
            if (const auto inner = c["arguments"]["dry_run"]; inner.isBool() && (bool) inner && ! hasOwnDryRun (toolName) && ! readOnlyTool (toolName))
                return fail (where + "(" + toolName + ") asks for a 'dry_run' of its own.", "Give 'dry_run' to the batch: it runs every call and puts everything back.");
            if (! batchable (toolName, c["arguments"]))
                return fail (where + "(" + toolName + ") cannot run in a batch: it writes files, opens or saves a project, or moves the undo history, and a batch could not take that back.",
                             "Run it on its own, before or after the batch.");
        }
        juce::Array<juce::var> results;
        juce::String failureText;
        juce::var failedCall;
        bool changed = false;
        juce::String batchError;
        const bool ok = editor.runBatch (label, [&] (juce::String& err)
        {
            for (int i = 0; i < calls.size(); ++i)
            {
                const auto toolName = calls.getReference (i)["tool"].toString();
                const auto args = calls.getReference (i)["arguments"];
                juce::String callError;
                auto out = call (toolName, args.getDynamicObject() != nullptr ? args : object ({}), callError);
                if (callError.isNotEmpty())
                {
                    err = "Call " + juce::String (i) + " (" + toolName + ") was refused: " + callError;
                    failedCall = object ({ { "index", i }, { "tool", toolName }, { "error", callError } });
                    return false;
                }
                results.add (object ({ { "index", i }, { "tool", toolName }, { "result", out } }));
            }
            return true;
        }, dryRun, changed, batchError);
        if (! ok)
        {
            // nothing changed: the calls before the refused one are put back too
            error = batchError + " Nothing was changed.";
            auto refusal = object ({ { "why", batchError }, { "fix", "Fix that call and send the batch again; nothing was applied, so nothing needs undoing." },
                                     { "rolled_back", true } });
            if (failedCall.isObject()) refusal.getDynamicObject()->setProperty ("failed_call", failedCall);
            return refusal;
        }
        return object ({ { "applied", ! dryRun && changed }, { "dry_run", dryRun }, { "changed", changed }, { "calls", calls.size() },
                         { "undo_step", (! dryRun && changed) ? label : juce::String() }, { "results", results },
                         { "can_undo", editor.canUndo() } });
    }

    if (name == "get_capabilities")
    {
        const auto numbers = [] (std::initializer_list<std::pair<const char*, juce::var>> items)
        {
            auto* o = new juce::DynamicObject();
            for (const auto& [k, v] : items) o->setProperty (k, v);
            return juce::var (o);
        };
        juce::Array<juce::var> toolNames;
        const auto toolList = tools();   // kept: getArray() points into it
        if (const auto* list = toolList.getArray())
            for (const auto& t : *list) toolNames.add (t["name"]);
        juce::Array<juce::var> profileList;
        for (const auto& p : exportmix::profiles())
            profileList.add (object ({ { "name", p.name }, { "about", p.about }, { "bits", p.bits }, { "dither", p.dither } }));
        refreshShared();
        juce::Array<juce::var> ops;
        for (const auto& sp : miditools::opSpecs())
        {
            juce::Array<juce::var> settings;
            for (const char* k : sp.settings) settings.add (juce::String (k));
            ops.add (object ({ { "op", sp.name }, { "settings", settings } }));
        }
        juce::Array<juce::var> grids;
        for (const Grid g : kGrids)
            grids.add (juce::String (gridName (g)));
        juce::Array<juce::var> formats;
        formats.add ("VST3");
#if JUCE_PLUGINHOST_AU && JUCE_MAC
        formats.add ("AudioUnit");
#endif
        juce::Array<juce::var> missing;
        for (const char* m : { "live playback or recording over MCP (the window plays and records; the server edits and renders)",
                               "a plugin window for a clip's effects" })
            missing.add (juce::String::fromUTF8 (m));
        int trackCount = 0;
        double rate = 0.0;
        {
            const juce::ScopedLock sl (session.lock);
            trackCount = (int) session.tracks.size();
            rate = session.sampleRate;
        }
        return object ({
            { "app", "Olympus" },
            { "tool_count", toolNames.size() },
            { "tools", toolNames },
            { "project", numbers ({ { "version_written", kProjectVersion }, { "oldest_version_read", 1 }, { "max_scenes", kMaxScenes },
                                    { "max_plugins_per_clip_effects", kMaxEffectsPerClip }, { "undo_steps", Editor::maxUndoSteps() },
                                    { "min_sample_rate_hz", kMinValidRate }, { "max_sample_rate_hz", kMaxValidRate } }) },
            { "limits", numbers ({ { "plugins_per_chain", kMaxPluginsPerChain }, { "copy_chain_targets", kMaxChainTargets },
                                   { "render_hours", limits::kRenderHours }, { "export_hours", limits::kExportHours },
                                   { "audio_file_hours", limits::kAudioFileHours }, { "tail_seconds", limits::kTailSeconds },
                                   { "export_ranges", limits::kExportRanges }, { "describe_midi_notes_per_call", limits::kNotesPerCall },
                                   { "transform_notes_changes_listed", limits::kChangesListed }, { "notes_added_per_call", limits::kNotesAddedPerCall }, { "controllers_added_per_call", limits::kControllersPerCall },
                                   { "describe_midi_controllers_per_call", limits::kControllersListed }, { "notes_deleted_per_call", limits::kNotesDeletedPerCall },
                                   { "automation_points_set_per_call", limits::kAutomationPointsSet }, { "automation_points_listed_per_call", limits::kAutomationPointsListed },
                                   { "automation_lanes_listed_per_call", limits::kAutomationLanesListed },
                                   { "batch_calls", limits::kBatchCalls }, { "snapshots", snapshots::kMaxSnapshots },
                                   { "snapshot_name_chars", snapshots::kMaxNameChars },
                                   { "listen_bars", limits::kListenBars }, { "describe_harmony_chords_listed", limits::kChordsListed },
                                   { "describe_sound_seconds", limits::kSoundSeconds },
                                   { "measure_over_time_rows", limits::kTimeRows }, { "shortest_range_seconds", limits::kShortestRange } }) },
            { "export", object ({ { "profiles", profileList }, { "saved_profiles", savedProfilesVar() }, { "sample_rates", juce::Array<juce::var> { 44100, 48000, 88200, 96000, 176400, 192000 } }, { "stems", true }, { "bits", juce::Array<juce::var> { 16, 24, 32 } }, { "file_formats", juce::Array<juce::var> { "wav", "flac", "aiff" } }, { "channel_layouts", juce::Array<juce::var> { "stereo", "mono" } } }) },
            { "midi", object ({ { "ops", ops }, { "grids", grids } }) },
            { "plugin_formats", formats },
            { "session_now", numbers ({ { "tracks", trackCount }, { "sample_rate_hz", rate } }) },
            { "not_available", missing } });
    }
    handled = false;
    return {};
}
} // namespace olympus
