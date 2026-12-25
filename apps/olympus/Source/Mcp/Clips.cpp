// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: the tools for clips, takes, playlists and stretching.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::callClip (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track)
{
    // clips: numbered from 0 on the track; positions as seconds or beats (see position)
    if (name == "add_clip")
    {
        if (! a.hasProperty ("file") || ! a["file"].isString() || a["file"].toString().trim().isEmpty())
        { error = "Give 'file': the absolute path of an audio file."; return {}; }
        const auto file = resolvePath (a["file"].toString());

        const bool inSeconds = a.hasProperty ("start_seconds");
        const bool inBeats = a.hasProperty ("start_beats");
        if (inSeconds && inBeats) { error = "Give 'start_seconds' or 'start_beats' (exactly one)."; return {}; }
        juce::int64 startSample = 0;
        if (inSeconds || inBeats)
        {
            const std::string key = inSeconds ? "start_seconds" : "start_beats";
            double val = 0.0;
            if (! finiteNumber (a[key.c_str()], val) || val < 0.0)
            { error = juce::String (key.c_str()) + " must be a number 0 or more."; return {}; }
            if (val > 0.0)
            {
                const auto s = samplesOf (a, key, inBeats, error);
                if (! s) return {};
                startSample = *s;
            }
        }

        juce::int64 offset = 0, length = 0;
        if (a.hasProperty ("offset_seconds"))
        {
            double val = 0.0;
            if (! finiteNumber (a["offset_seconds"], val) || val < 0.0)
            { error = "offset_seconds must be a number 0 or more."; return {}; }
            if (val > 0.0)
            {
                const auto v = samplesOf (a, "offset_seconds", false, error);
                if (! v) return {};
                offset = *v;
            }
        }
        if (a.hasProperty ("length_seconds"))
        {
            const auto v = samplesOf (a, "length_seconds", false, error);
            if (! v) return {};
            if (*v == 0) { error = "'length_seconds' must be more than 0 (leave it out to play to the end of the file)."; return {}; }
            length = *v;
        }
        if (! editor.addClip (track, file, startSample, offset, length, error).valid()) return {};
        return session.describe();
    }
    if (name == "move_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const auto start = position (a, "start", error);
        if (! start) return {};
        int to = track;
        if (a.hasProperty ("to_track"))
        {
            to = session.findTrack (a["to_track"], error);
            if (to < 0) return {};
        }
        bool ripple = false, dryRun = false;
        std::vector<int> rippleTracks;
        bool midi = false;
        if (! clipIsMidi (track, a, false, midi, error)) return {};
        if (midi)
        {
            if (a.hasProperty ("ripple") || a.hasProperty ("ripple_tracks")) { error = midiRippleError(); return {}; }
            if (! dryRunArg (a, dryRun, error)) return {};
            if (dryRun) return genericDryRun (name, a, error);
            return editor.moveMidiClipToTrack (track, clip, to, *start, error).valid() ? session.describe() : juce::var();
        }
        if (! rippleArgs (a, ripple, rippleTracks, dryRun, error)) return {};
        if (ripple)
        {
            if (to != track) { error = "A ripple move stays on the clip's track (" + juce::String (track) + "): leave to_track out, or move the clip without ripple to put it on track " + juce::String (to) + "."; return {}; }
            std::vector<Editor::RippleMove> moves;
            if (! editor.rippleMoveClip (track, clip, *start, rippleTracks, dryRun, moves, error)) return {};
            return rippleResult (moves, dryRun);
        }
        if (! editor.moveClipToTrack (track, clip, to, *start, error).valid()) return {};
        return session.describe();
    }
    if (name == "comp_take")
    {
        // every argument is checked before the take is touched: Editor::compTake refuses with the reason and changes nothing
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const auto start = position (a, "start", error);
        if (! start) return {};
        const auto end = position (a, "end", error);
        if (! end) return {};
        if (*end <= *start) { error = "The comp's end must be after its start."; return {}; }
        if (! editor.compTake (track, clip, *start, *end, error).valid()) return {};
        return session.describe();
    }
    if (name == "list_playlists")
    {
        const juce::ScopedLock sl (session.lock);
        const auto& t = *session.tracks[(size_t) track];
        const auto names = t.playlistNames();
        const int playing = t.playlists.empty() ? 0 : t.activePlaylist;
        juce::Array<juce::var> list;
        for (int i = 0; i < names.size(); ++i)
        {
            const bool isPlaying = i == playing;
            const auto& clips = (t.playlists.empty() || isPlaying) ? t.clips : t.playlists[(size_t) i].clips;
            const auto& midi = (t.playlists.empty() || isPlaying) ? t.midiClips : t.playlists[(size_t) i].midiClips;
            juce::int64 end = 0;
            for (const auto& c : clips) end = juce::jmax (end, c.end());
            for (const auto& mc : midi) end = juce::jmax (end, mc.end());
            list.add (object ({ { "name", names[i] }, { "playing", isPlaying }, { "clip_count", (int) clips.size() },
                                { "midi_clip_count", (int) midi.size() },
                                { "end_seconds", session.sampleRate > 0.0 ? (double) end / session.sampleRate : 0.0 } }));
        }
        return object ({ { "track", track }, { "playlists", juce::var (list) } });
    }
    if (name == "new_playlist")
    {
        const auto fromArg = a["from"].toString().trim().toLowerCase();
        const bool fromCurrent = fromArg.isEmpty() || fromArg == "current";
        if (! fromCurrent && fromArg != "empty") { error = "'from' must be \"current\" (a copy of the playing clips, the default) or \"empty\"."; return {}; }
        if (! editor.newPlaylist (track, a["name"].toString(), fromCurrent, error)) return {};
        return session.describe();
    }
    if (name == "switch_playlist")
    {
        if (! editor.switchPlaylist (track, a["name"].toString(), error)) return {};
        return session.describe();
    }
    if (name == "rename_playlist")
    {
        if (! editor.renamePlaylist (track, a["name"].toString(), a["new_name"].toString(), error)) return {};
        return session.describe();
    }
    if (name == "delete_playlist")
    {
        if (! editor.deletePlaylist (track, a["name"].toString(), error)) return {};
        return session.describe();
    }
    if (name == "promote_take")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        if (! editor.promoteTake (track, clip, error)) return {};
        return session.describe();
    }
    if (name == "set_clip_effects")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const auto* arr = a["plugins"].getArray();
        if (arr == nullptr) { error = "Give 'plugins': an array of plugin names or {plugin, state} objects ([] restores the original)."; return {}; }
        if (arr->size() > kMaxEffectsPerClip)
        { error = "A clip's chain takes at most " + juce::String (kMaxEffectsPerClip) + " plugins in one call ('plugins' has " + juce::String (arr->size()) + ")."; return {}; }
        std::vector<Editor::ClipEffectSpec> specs;
        for (const auto& p : *arr)
        {
            Editor::ClipEffectSpec spec;
            if (p.isString())
                spec.plugin = p.toString().trim();
            else if (p.isObject())
            {
                if (! p["plugin"].isString()) { error = "Each object in 'plugins' needs a 'plugin' name (string)."; return {}; }
                spec.plugin = p["plugin"].toString().trim();
                if (p.hasProperty ("state"))
                {
                    if (! p["state"].isString() || ! spec.state.fromBase64Encoding (p["state"].toString().trim()) || spec.state.getSize() == 0)
                    { error = "The 'state' of '" + spec.plugin + "' must be the base64 text from get_plugin_state."; return {}; }
                }
            }
            else { error = "Each entry in 'plugins' must be a plugin name or an object with 'plugin' and 'state'."; return {}; }
            if (spec.plugin.isEmpty()) { error = "A plugin in 'plugins' has no name."; return {}; }
            specs.push_back (std::move (spec));
        }
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return {};
        const auto folder = editor.clipEffectsFolder();
        Editor::ClipEffectsResult res;
        if (! editor.setClipEffects (track, clip, specs, folder, dryRun, res, error)) return {};
        if (dryRun)
        {
            juce::Array<juce::var> names;
            for (const auto& n : res.names) names.add (n);
            const juce::ScopedLock sl (session.lock);
            return object ({ { "track", track }, { "clip", clip }, { "dry_run", true }, { "plugins", juce::var (names) },
                             { "output_samples", (juce::int64) res.samples }, { "output_seconds", session.sampleRate > 0.0 ? (double) res.samples / session.sampleRate : 0.0 } });
        }
        return session.describe();
    }
    if (name == "stretch_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const bool hasRatio = a.hasProperty ("ratio"), hasLength = a.hasProperty ("length_seconds");
        const bool hasFrom = a.hasProperty ("from_bpm"), hasTo = a.hasProperty ("to_bpm");
        const bool hasPitch = a.hasProperty ("pitch_semitones"), hasQuality = a.hasProperty ("quality");
        if (hasFrom != hasTo) { error = "'from_bpm' and 'to_bpm' go together: give both (the ratio is from_bpm / to_bpm)."; return {}; }
        const int forms = (int) hasRatio + (int) hasLength + (int) hasFrom;
        if (forms > 1) { error = "Give one length: 'ratio', 'length_seconds' or 'from_bpm' with 'to_bpm'; they cannot be combined."; return {}; }
        if (forms == 0 && ! hasPitch && ! hasQuality)
        { error = "Nothing to change: give a length ('ratio', 'length_seconds', or 'from_bpm' with 'to_bpm'), 'pitch_semitones' or 'quality'."; return {}; }
        Editor::StretchRequest req;
        double v = 0.0;
        if (hasRatio)
        {
            if (! finiteNumber (a["ratio"], v) || v <= 0.0) { error = "'ratio' must be a positive number (0.25 to 4; a clip twice as long is 2)."; return {}; }
            req.ratio = v;
        }
        if (hasLength)
        {
            if (! finiteNumber (a["length_seconds"], v) || v <= 0.0) { error = "'length_seconds' must be a positive number of seconds."; return {}; }
            req.lengthSeconds = v;
        }
        if (hasFrom)
        {
            double from = 0.0, to = 0.0;
            if (! finiteNumber (a["from_bpm"], from) || ! finiteNumber (a["to_bpm"], to) || from <= 0.0 || to <= 0.0)
            { error = "'from_bpm' and 'to_bpm' must be positive numbers."; return {}; }
            req.fromBpm = from;
            req.toBpm = to;
        }
        if (hasPitch)
        {
            if (! finiteNumber (a["pitch_semitones"], v) || v < -24.0 || v > 24.0) { error = "'pitch_semitones' must be a number from -24 to +24."; return {}; }
            req.pitch = v;
        }
        if (hasQuality)
        {
            if (! a["quality"].isString() || (a["quality"].toString() != "high" && a["quality"].toString() != "fast"))
            { error = "'quality' must be \"high\" or \"fast\"."; return {}; }
            req.fast = a["quality"].toString() == "fast";
        }
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return {};
        Editor::StretchOutcome out;
        if (! editor.stretchClipBy (track, clip, req, dryRun, out, error)) return {};
        const juce::ScopedLock sl (session.lock);
        const double rate = session.sampleRate;
        return object ({ { "track", track }, { "clip", clip }, { "dry_run", dryRun },
                         { "length_before_samples", (juce::int64) out.result.lengthBefore }, { "length_before_seconds", (double) out.result.lengthBefore / rate },
                         { "length_after_samples", (juce::int64) out.result.lengthAfter }, { "length_after_seconds", (double) out.result.lengthAfter / rate },
                         { "ratio", out.result.ratio }, { "pitch_semitones", out.pitch }, { "quality", out.fast ? "fast" : "high" } });
    }
    if (name == "detect_transients")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        double sensitivity = 0.5;
        if (! numberArg (a, "sensitivity", sensitivity, error)) return {};
        if (sensitivity < 0.0 || sensitivity > 1.0) { error = "'sensitivity' must be a number from 0 to 1 (0.5 by default)."; return {}; }
        std::vector<juce::int64> at;
        if (! editor.transientsOf (track, clip, sensitivity, at, error)) return {};
        const juce::ScopedLock sl (session.lock);
        juce::Array<juce::var> list;
        for (const auto s : at)
            list.add (placeAt (session.tempo, s));
        return object ({ { "track", track }, { "clip", clip }, { "sensitivity", sensitivity }, { "count", (int) at.size() }, { "transients", list } });
    }
    if (name == "strip_silence")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        Editor::SilenceParams p;
        if (! numberArg (a, "threshold_db", p.thresholdDb, error) || ! numberArg (a, "min_silence_ms", p.minSilenceMs, error)
            || ! numberArg (a, "pad_ms", p.padMs, error) || ! numberArg (a, "fade_ms", p.fadeMs, error))
            return {};
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return {};
        Editor::SilenceResult res;
        if (! editor.stripSilence (track, clip, p, dryRun, res, error)) return {};
        const juce::ScopedLock sl (session.lock);
        juce::Array<juce::var> regions;
        for (const auto& r : res.regions)
            regions.add (object ({ { "from", placeAt (session.tempo, res.start + r.start) }, { "to", placeAt (session.tempo, res.start + r.end) } }));
        return object ({ { "track", track }, { "clip", clip }, { "dry_run", dryRun }, { "nothing_to_cut", res.nothingToCut },
                         { "regions", regions }, { "clips", (int) session.tracks[(size_t) track]->clips.size() } });
    }
    if (name == "conform_to_tempo")
    {
        Grid grid = Grid::Quarter;
        {
            const juce::ScopedLock sl (session.lock);
            grid = session.grid;
        }
        if (a.hasProperty ("grid"))
        {
            bool found = false;
            for (const Grid g : kGrids)
                if (a["grid"].isString() && a["grid"].toString() == gridName (g)) { grid = g; found = true; }
            if (! found) { error = "'grid' must be one of: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\", \"1/32\"."; return {}; }
        }
        double sensitivity = 0.5;
        if (! numberArg (a, "sensitivity", sensitivity, error)) return {};
        if (sensitivity < 0.0 || sensitivity > 1.0) { error = "'sensitivity' must be a number from 0 to 1 (0.5 by default)."; return {}; }
        bool dryRun = false;
        if (! dryRunArg (a, dryRun, error)) return {};
        std::vector<Editor::ConformClip> plans;
        if (! editor.conformToTempo (track, grid, sensitivity, dryRun, plans, error)) return {};
        const juce::ScopedLock sl (session.lock);
        juce::Array<juce::var> clips;
        for (const auto& p : plans)
        {
            juce::Array<juce::var> moves, skipped;
            for (const auto& m : p.moves)
                moves.add (object ({ { "from", placeAt (session.tempo, m.from) }, { "to", placeAt (session.tempo, m.to) } }));
            for (const auto& s : p.skipped)
                skipped.add (object ({ { "at", placeAt (session.tempo, s.at) }, { "reason", s.why } }));
            const juce::var moved = p.clipMoved ? object ({ { "from", placeAt (session.tempo, p.clipFrom) }, { "to", placeAt (session.tempo, p.clipTo) } }) : juce::var();
            clips.add (object ({ { "clip", p.clip }, { "moved", moved }, { "moves", moves }, { "skipped", skipped }, { "ratio", p.params.ratio } }));
        }
        return object ({ { "track", track }, { "grid", gridName (grid) }, { "sensitivity", sensitivity }, { "dry_run", dryRun }, { "clips", clips } });
    }
    if (name == "split_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const auto at = position (a, "at", error);
        if (! at) return {};
        if (! editor.splitClip (track, clip, *at, error).valid()) return {};
        return session.describe();
    }
    if (name == "trim_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        const bool hasStart = a.hasProperty ("start_seconds") || a.hasProperty ("start_beats");
        const bool hasEnd = a.hasProperty ("end_seconds") || a.hasProperty ("end_beats");
        if (! hasStart && ! hasEnd) { error = "Give the new 'start_seconds' or 'start_beats', or 'end_seconds' or 'end_beats' (or both)."; return {}; }
        std::optional<juce::int64> start, end;
        if (hasStart)
        {
            start = position (a, "start", error);
            if (! start) return {};
        }
        if (hasEnd)
        {
            end = position (a, "end", error);
            if (! end) return {};
        }
        bool midi = false;
        if (! clipIsMidi (track, a, false, midi, error)) return {};
        if (midi) return trimMidiClip (track, clip, start, end, error) ? session.describe() : juce::var();
        Gesture g (editor, "Trim clip");
        juce::int64 oldEnd = 0;
        {
            // the two edges are checked together before either moves: each trim alone clamps to the other edge as it is now
            const juce::ScopedLock sl (session.lock);
            const auto& clips = session.tracks[(size_t) track]->clips;
            if (! juce::isPositiveAndBelow (clip, (int) clips.size())) { error = "No clip " + juce::String (clip) + " on track " + juce::String (track); return {}; }
            const auto& c = clips[(size_t) clip];
            oldEnd = c.end();
            const juce::int64 first = juce::jmax ((juce::int64) 0, c.start - c.offset);
            const juce::int64 last = c.audio != nullptr ? c.start - c.offset + c.audio->getNumSamples() : std::numeric_limits<juce::int64>::max();
            const juce::int64 newStart = start ? juce::jmax (first, *start) : c.start;
            const juce::int64 newEnd = end ? juce::jmin (last, *end) : oldEnd;
            if (newStart >= newEnd)
            {
                const auto at = [this] (juce::int64 sample) { return juce::String ((double) sample / (session.sampleRate > 0.0 ? session.sampleRate : 48000.0), 3) + " s"; };
                error = "The start (" + at (newStart) + ") must be before the clip's end (" + at (newEnd) + ")"
                        + (end && *end > last ? juce::String (": the clip's audio ends there.") : end ? juce::String (".") : juce::String (": give a later end too."));
                return {};
            }
        }
        // a start past the present end needs the new end first; the other way round the start goes first, as an end before it would clamp
        const bool endFirst = start && end && *start >= oldEnd;
        if (endFirst && ! editor.trimEnd (track, clip, *end, error)) return {};
        if (start && ! editor.trimStart (track, clip, *start, error))
        {
            juce::String ignored;
            if (endFirst) editor.trimEnd (track, clip, oldEnd, ignored); // the end only grew, so this is the clip as it was
            return {};
        }
        if (end && ! endFirst && ! editor.trimEnd (track, clip, *end, error)) return {};
        return session.describe();
    }
    if (name == "delete_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        bool ripple = false, dryRun = false;
        std::vector<int> rippleTracks;
        bool midi = false;
        if (! clipIsMidi (track, a, false, midi, error)) return {};
        if (midi)
        {
            if (a.hasProperty ("ripple") || a.hasProperty ("ripple_tracks")) { error = midiRippleError(); return {}; }
            if (! dryRunArg (a, dryRun, error)) return {};
            if (dryRun) return genericDryRun (name, a, error);
            return editor.deleteMidiClip (track, clip, error) ? session.describe() : juce::var();
        }
        if (! rippleArgs (a, ripple, rippleTracks, dryRun, error)) return {};
        if (ripple)
        {
            std::vector<Editor::RippleMove> moves;
            if (! editor.rippleDeleteClip (track, clip, rippleTracks, dryRun, moves, error)) return {};
            return rippleResult (moves, dryRun);
        }
        return editor.deleteClip (track, clip, error) ? session.describe() : juce::var();
    }
    if (name == "set_clip")
    {
        const int clip = indexArg (a, "clip", error);
        if (clip < 0) return {};
        // a MIDI track's clips are MIDI clips: they take 'lock', 'mute' and 'name' (add_notes, transform_notes and delete_notes edit the notes)
        bool midi = false;
        if (! clipIsMidi (track, a, true, midi, error)) return {};
        if (midi)
        {
            if (! (a.hasProperty ("lock") || a.hasProperty ("mute") || a.hasProperty ("name")) || a.hasProperty ("gain_db") || a.hasProperty ("fade_in_seconds")
                || a.hasProperty ("fade_out_seconds") || a.hasProperty ("gain_envelope") || a.hasProperty ("layer"))
            { error = "A MIDI clip takes only 'lock', 'mute' and 'name' here: gain, fades and layer belong to audio clips, and transform_notes changes the velocity of its notes."; return {}; }
            if (a.hasProperty ("lock") && ! lockArg (a["lock"], error)) return {};
            if (a.hasProperty ("mute") && ! a["mute"].isBool()) { error = "'mute' must be true or false."; return {}; }
            if (a.hasProperty ("name") && a["name"].toString().trim().isEmpty()) { error = "The name is empty."; return {}; }
            Gesture g (editor, "MIDI clip settings");
            if (a.hasProperty ("lock") && ! editor.setMidiClipLock (track, clip, a["lock"].toString() == "beats", error)) return {};
            if (a.hasProperty ("mute") && ! editor.setMidiClipMute (track, clip, (bool) a["mute"], error)) return {};
            if (a.hasProperty ("name") && ! editor.renameMidiClip (track, clip, a["name"].toString(), error)) return {};
            return session.describe();
        }
        const bool given = a.hasProperty ("gain_db") || a.hasProperty ("fade_in_seconds") || a.hasProperty ("fade_out_seconds")
                           || a.hasProperty ("mute") || a.hasProperty ("name") || a.hasProperty ("gain_envelope") || a.hasProperty ("layer")
                           || a.hasProperty ("lock");
        if (! given) { error = "Give at least one of 'gain_db', 'fade_in_seconds', 'fade_out_seconds', 'mute', 'name', 'gain_envelope', 'layer' or 'lock'."; return {}; }
        if (a.hasProperty ("lock") && (! a["lock"].isString() || (a["lock"].toString() != "beats" && a["lock"].toString() != "samples")))
        { error = "'lock' must be 'beats' or 'samples'."; return {}; }
        if (a.hasProperty ("layer") && (! a["layer"].isString() || (a["layer"].toString() != "top" && a["layer"].toString() != "bottom")))
        { error = "'layer' must be 'top' or 'bottom'."; return {}; }
        double gainDb = 0.0;
        if (a.hasProperty ("gain_db") && (! finiteNumber (a["gain_db"], gainDb) || ! std::isfinite ((float) gainDb)))
        { error = "'gain_db' must be a finite number."; return {}; }
        if (a.hasProperty ("mute") && ! a["mute"].isBool())
        { error = "'mute' must be true or false."; return {}; }
        if (a.hasProperty ("name") && a["name"].toString().trim().isEmpty()) { error = "The name is empty."; return {}; }

        // every value is read and checked before anything changes
        std::optional<juce::int64> fadeIn, fadeOut;
        if (a.hasProperty ("fade_in_seconds"))
        {
            fadeIn = samplesOf (a, "fade_in_seconds", false, error);
            if (! fadeIn) return {};
        }
        if (a.hasProperty ("fade_out_seconds"))
        {
            fadeOut = samplesOf (a, "fade_out_seconds", false, error);
            if (! fadeOut) return {};
        }
        // the gain line: [seconds from the clip's start, dB] pairs, turned into source samples (the frame `offset` counts in) below
        std::vector<std::pair<double, double>> envelope;
        if (a.hasProperty ("gain_envelope"))
        {
            const auto& points = a["gain_envelope"];
            if (! points.isArray()) { error = "'gain_envelope' must be an array of [seconds, db] pairs ([] clears it)."; return {}; }
            const int count = points.getArray()->size();
            for (int i = 0; i < count; ++i)
            {
                const auto& p = points[i];
                double sec = 0.0, db = 0.0;
                if (! p.isArray() || p.getArray()->size() != 2 || ! finiteNumber (p[0], sec) || ! finiteNumber (p[1], db))
                { error = "gain_envelope point " + juce::String (i) + " must be [seconds, db], two numbers."; return {}; }
                if (sec < 0.0) { error = "gain_envelope point " + juce::String (i) + " is before the clip's start (seconds must be 0 or more)."; return {}; }
                if (db < -60.0 || db > 12.0) { error = "gain_envelope point " + juce::String (i) + ": db must be -60 to +12 (got " + juce::String (db) + ")."; return {}; }
                envelope.push_back ({ sec, db });
            }
        }

        juce::int64 currentIn = 0, currentOut = 0;
        std::vector<std::pair<juce::int64, float>> envelopeSamples;
        {
            const juce::ScopedLock sl (session.lock);
            const auto& clips = session.tracks[(size_t) track]->clips;
            if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
            {
                error = "No clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")";
                return {};
            }
            const auto& c = clips[(size_t) clip];
            currentIn = c.fadeIn;
            currentOut = c.fadeOut;
            if (a.hasProperty ("gain_envelope"))
            {
                if (session.sampleRate <= 0.0) { error = "The session has no sample rate yet, so no gain point can be placed: add a track first."; return {}; }
                const double clipSeconds = (double) c.length / session.sampleRate;
                for (size_t i = 0; i < envelope.size(); ++i)
                {
                    if (envelope[i].first > clipSeconds + 1e-9)
                    {
                        error = "gain_envelope point " + juce::String ((int) i) + " is at " + juce::String (envelope[i].first)
                                + " s, after the clip's end (" + juce::String (clipSeconds) + " s).";
                        return {};
                    }
                    const auto at = c.offset + (juce::int64) std::llround (envelope[i].first * session.sampleRate);
                    envelopeSamples.push_back ({ at, (float) envelope[i].second });
                }
            }
        }

        Gesture g (editor, "Clip settings");
        if (a.hasProperty ("lock") && ! editor.setClipLock (track, clip, a["lock"].toString() == "beats", error)) return {};
        if (a.hasProperty ("gain_db") && ! editor.setClipGain (track, clip, (float) gainDb, error)) return {};
        if ((fadeIn || fadeOut) && ! editor.setClipFades (track, clip, fadeIn ? *fadeIn : currentIn, fadeOut ? *fadeOut : currentOut, error)) return {};
        if (a.hasProperty ("mute") && ! editor.setClipMute (track, clip, (bool) a["mute"], error)) return {};
        if (a.hasProperty ("name") && ! editor.renameClip (track, clip, a["name"].toString(), error)) return {};
        if (a.hasProperty ("gain_envelope"))
        {
            if (! editor.clearClipGain (track, clip, error)) return {};
            for (const auto& p : envelopeSamples)
                if (editor.addClipGainPoint (track, clip, p.first, p.second, error) < 0) return {};
        }
        if (a.hasProperty ("layer"))
        {
            const bool top = a["layer"].toString() == "top";
            if (! (top ? editor.raiseClipToTop (track, clip, error) : editor.lowerClipToBottom (track, clip, error))) return {};
        }
        return session.describe();
    }
    handled = false;
    return {};
}
} // namespace olympus
