// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: reading a call's arguments, and the answers several tools share.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::trackOrder() const
{
    const juce::ScopedLock sl (session.lock);
    juce::Array<juce::var> order;
    for (int i = 0; i < (int) session.tracks.size(); ++i)
        order.add (object ({ { "index", i }, { "name", session.tracks[(size_t) i]->name } }));
    return juce::var (order);
}

juce::var McpServer::monitorChain (juce::String& error) const
{
    const auto file = settingsFile != juce::File() ? Settings::monitorFile (settingsFile) : juce::File();
    std::vector<Session::SavedMonitorPlugin> plugins;
    bool bypassed = false;
    if (! Session::readMonitorFile (file, plugins, bypassed, error)) return {};
    juce::Array<juce::var> list;
    for (const auto& p : plugins)
        list.add (object ({ { "index", list.size() }, { "plugin", p.plugin }, { "bypass", p.bypass }, { "wet", (double) p.wet } }));
    return object ({ { "file", file.getFullPathName() }, { "saved", file.existsAsFile() }, { "bypass", bypassed }, { "plugins", juce::var (list) } });
}

bool McpServer::parsePoint (const juce::var& v, bool& post, juce::String& error)
{
    if (v.isString() && (v.toString() == "pre" || v.toString() == "post"))
    {
        post = v.toString() == "post";
        return true;
    }
    error = "'point' must be \"pre\" or \"post\".";
    return false;
}

bool McpServer::batchable (const juce::String& toolName, const juce::var& args)
{
    static const char* const refused[] = { "import_session", "new_project", "open_project", "new_from_template", "save_project", "render_stems", "export_mix", "export_midi",
                                           "analyze_audio", "get_engine_stats", "set_clip_effects", "save_snapshot", "restore_snapshot", "delete_snapshot", "set_template_folder", "set_library", "set_export_profile", "set_journal_file", "replay_journal", "undo", "redo", "batch",
                                           "check_stems", "check_claims", "list_evidence" };
    for (const char* r : refused)
        if (toolName == r) return false;
    if (listen::Tools::handles (toolName)) return false;   // each renders the song or a plugin: a batch is for edits
    if (toolName == "set_track" && args.isObject() && args.hasProperty ("frozen")) return false; // freezing writes a file
    return true;
}

bool McpServer::finiteNumber (const juce::var& v, double& out) noexcept
{
    if (! (v.isInt() || v.isInt64() || v.isDouble()))
        return false;
    out = (double) v;
    return std::isfinite (out);
}

bool McpServer::wholeNumber (const juce::var& v, int& out) noexcept
{
    if (v.isInt()) { out = (int) v; return true; }
    if (v.isInt64())
    {
        const auto n = (juce::int64) v;
        if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) return false;
        out = (int) n;
        return true;
    }
    if (v.isDouble())
    {
        const double d = (double) v;
        if (! std::isfinite (d) || std::trunc (d) != d
            || d < (double) std::numeric_limits<int>::min() || d > (double) std::numeric_limits<int>::max())
            return false;
        out = (int) d;
        return true;
    }
    return false;
}

bool McpServer::nameOrIndexArg (const juce::var& v, juce::String& out, juce::String& error, const char* prompt)
{
    if (v.isString())
    {
        out = v.toString().trim();
        if (out.isNotEmpty())
            return true;
        error = prompt;
        return false;
    }
    if (v.isInt() || v.isInt64())
    {
        const juce::int64 n = (juce::int64) v;
        if (n < 0 || n > (juce::int64) std::numeric_limits<int>::max())
        {
            error = prompt;
            return false;
        }
        out = juce::String ((int) n);
        return true;
    }
    if (v.isDouble())
    {
        const double d = (double) v;
        if (! std::isfinite (d) || std::trunc (d) != d || d < 0.0 || d > (double) std::numeric_limits<int>::max())
        {
            error = prompt;
            return false;
        }
        out = juce::String ((int) d);
        return true;
    }
    error = prompt;
    return false;
}

std::optional<int> McpServer::parseNonNegativeInt (const juce::String& s)
{
    if (s.isEmpty() || ! s.containsOnly ("0123456789")) return {};
    juce::int64 parsed = 0;
    for (int k = 0; k < s.length(); ++k)
    {
        const int d = (int) (s[k] - '0');
        if (parsed > (std::numeric_limits<int>::max() - d) / 10) return {};
        parsed = parsed * 10 + d;
    }
    return (int) parsed;
}

bool McpServer::rippleArgs (const juce::var& a, bool& ripple, std::vector<int>& tracks, bool& dryRun, juce::String& error) const
{
    ripple = false;
    if (a.hasProperty ("ripple"))
    {
        if (! a["ripple"].isBool()) { error = "'ripple' must be true or false."; return false; }
        ripple = (bool) a["ripple"];
    }
    if (! dryRunArg (a, dryRun, error)) return false;
    if (! ripple && a.hasProperty ("ripple_tracks")) { error = "'ripple_tracks' needs 'ripple': true."; return false; }
    if (! ripple && a.hasProperty ("dry_run")) { error = "'dry_run' needs 'ripple': true (without ripple this tool has no dry run)."; return false; }
    if (! a.hasProperty ("ripple_tracks")) return true;
    const auto* arr = a["ripple_tracks"].getArray();
    if (arr == nullptr) { error = "Give 'ripple_tracks' as an array of track numbers or names (an empty array means the clip's own track)."; return false; }
    for (const auto& t : *arr)
    {
        const int i = session.findTrack (t, error);
        if (i < 0) return false;
        tracks.push_back (i);
    }
    return true;
}

bool McpServer::lockArg (const juce::var& v, juce::String& error)
{
    if (v.isString() && (v.toString() == "beats" || v.toString() == "samples")) return true;
    error = "'lock' must be 'beats' or 'samples'.";
    return false;
}

bool McpServer::clipIsMidi (int track, const juce::var& a, bool byTrack, bool& midi, juce::String& error) const
{
    if (a.hasProperty ("kind") && ! a["kind"].isVoid())
    {
        const auto kind = a["kind"].isString() ? a["kind"].toString() : juce::String();
        if (kind != "audio" && kind != "midi") { error = "'kind' must be \"audio\" or \"midi\"."; return false; }
        midi = kind == "midi";
        return true;
    }
    const juce::ScopedLock sl (session.lock);
    const auto& t = *session.tracks[(size_t) track];
    midi = (byTrack && t.isMidi) || (t.clips.empty() && (t.isMidi || ! t.midiClips.empty()));
    return true;
}

juce::var McpServer::midiClipJson (int track, int clip) const
{
    const juce::ScopedLock sl (session.lock);
    const auto& mc = session.tracks[(size_t) track]->midiClips[(size_t) clip];
    return object ({ { "track", track }, { "clip", clip }, { "kind", "midi" }, { "name", mc.name }, { "start", placeAt (session.tempo, mc.start) }, { "end", placeAt (session.tempo, mc.end()) },
                     { "note_count", (int) mc.notes.size() } });
}

juce::var McpServer::addMidiClip (int track, const juce::var& a, juce::String& error)
{
    juce::int64 start = 0, length = 0;
    if (a.hasProperty ("start_seconds") || a.hasProperty ("start_beats"))
    {
        const auto at = position (a, "start", error);
        if (! at) return {};
        start = *at;
    }
    if (a.hasProperty ("name") && ! a["name"].isString()) { error = "'name' must be text."; return {}; }
    const bool inBeats = a.hasProperty ("length_beats"), inSeconds = a.hasProperty ("length_seconds");
    if (inBeats && inSeconds) { error = "Give 'length_beats' or 'length_seconds', not both."; return {}; }
    if (inSeconds)
    {
        const auto n = samplesOf (a, "length_seconds", false, error);
        if (! n) return {};
        length = *n;
    }
    double beats = 0.0;
    if (inBeats && (! finiteNumber (a["length_beats"], beats) || beats <= 0.0 || beats > 1e7)) { error = "'length_beats' must be a number above 0 and at most 1e7."; return {}; }
    {
        const juce::ScopedLock sl (session.lock);
        const auto& t = *session.tracks[(size_t) track];
        if (! t.isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track: add one with add_track, kind 'midi'."; return {}; }
        if (t.frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a clip added to it would never be heard. Unfreeze it first."; return {}; }
        if (! inSeconds)
        {
            const double startBeats = session.tempo.samplesToBeats ((double) start);
            const double end = session.tempo.beatsToSamples (startBeats + (inBeats ? beats : session.tempo.beatsPerBarAt (startBeats)));
            if (! std::isfinite (end) || end > (double) kMaxSafeSample) { error = "The clip would end too far out."; return {}; }
            length = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (end) - start);
        }
    }
    if (length < 1) { error = "'length_seconds' must be more than 0."; return {}; }
    const auto made = editor.addMidiClip (track, start, length, a["name"].toString(), error);
    return made.valid() ? midiClipJson (track, made.clip) : juce::var();
}

bool McpServer::trimMidiClip (int track, int clip, std::optional<juce::int64> start, std::optional<juce::int64> end, juce::String& error)
{
    juce::int64 oldStart = 0;
    {
        const juce::ScopedLock sl (session.lock);
        const auto& clips = session.tracks[(size_t) track]->midiClips;
        if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
        { error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")"; return false; }
        const auto& mc = clips[(size_t) clip];
        oldStart = mc.start;
        juce::int64 newStart = mc.start, ticks = mc.beatTicks;
        if (start) session.placeStart (newStart, ticks, mc.beatLocked, *start);
        if (newStart >= (end ? *end : mc.end())) { error = end ? "The start must be before the end." : "The start must be before the clip's end: give a later end too."; return false; }
    }
    Gesture g (editor, "Trim MIDI clip");
    const auto setEnd = [&]
    {
        juce::int64 from = 0;
        {
            const juce::ScopedLock sl (session.lock);
            from = session.tracks[(size_t) track]->midiClips[(size_t) clip].start;
        }
        return editor.resizeMidiClip (track, clip, *end - from, error);
    };
    const bool endFirst = end && *end > oldStart; // an end at or before the present start needs the new start first
    if (endFirst && ! setEnd()) return false;
    if (start && ! editor.resizeMidiClipStart (track, clip, *start, error)) return false;
    return ! end || endFirst || setEnd();
}

juce::var McpServer::automationJson (int track, const juce::var& a, juce::String& error) const
{
    const bool one = a.hasProperty ("target") && ! a["target"].isVoid();
    if (one && ! a["target"].isString()) { error = "'target' must be \"volume\", \"pan\" or \"plugin:<slot>:<param>\"."; return {}; }
    int offset = 0, limit = 500, laneOffset = 0;
    if (a.hasProperty ("offset") && (! wholeNumber (a["offset"], offset) || offset < 0)) { error = "'offset' must be a whole number from 0."; return {}; }
    if (offset > 0 && ! one) { error = "'offset' needs 'target': it counts the points of one lane."; return {}; }
    if (a.hasProperty ("limit") && (! wholeNumber (a["limit"], limit) || limit < 1 || limit > limits::kAutomationPointsListed))
    { error = "'limit' must be a whole number from 1 to " + juce::String (limits::kAutomationPointsListed) + "."; return {}; }
    if (a.hasProperty ("lane_offset") && (! wholeNumber (a["lane_offset"], laneOffset) || laneOffset < 0)) { error = "'lane_offset' must be a whole number from 0."; return {}; }

    const juce::ScopedLock sl (session.lock);
    const auto& t = *session.tracks[(size_t) track];
    const auto& map = session.tempo;
    const double rate = session.sampleRate > 0.0 ? session.sampleRate : 1.0;
    juce::Array<juce::var> lanes;
    int left = limit, seen = 0;
    bool found = false, more = false;
    for (const auto& lane : t.automation)
    {
        if (one ? lane.targetId != a["target"].toString() : seen++ < laneOffset) continue;
        found = true;
        if (lanes.size() >= limits::kAutomationLanesListed) { more = true; break; }
        juce::String label = lane.targetId == "volume" ? "Volume" : lane.targetId == "pan" ? "Pan" : "";
        if (lane.paramIndex >= 0)
        {
            const auto* slot = lane.slotIndex < 0 ? t.instrument.get() : lane.slotIndex < (int) t.chain.size() ? t.chain[(size_t) lane.slotIndex].get() : nullptr;
            if (slot != nullptr)
            {
                label = slot->plugin;
                for (const auto& p : slot->paramNames)
                    if (p.index == lane.paramIndex) label << ": " << p.name;
            }
        }
        juce::Array<juce::var> rows;
        const int total = (int) lane.points.size(), from = juce::jmin (offset, total), to = from + juce::jmin (left, total - from);
        for (int i = from; i < to; ++i)
        {
            const auto& p = lane.points[(size_t) i];
            juce::Array<juce::var> row { i, (double) p.sample / rate, map.samplesToBeats ((double) p.sample), (double) p.value, curveName (p.curve) };
            if (lane.targetId == "volume") row.add ((double) autoNormToDb (p.value));
            else if (lane.targetId == "pan") row.add ((double) p.value * 2.0 - 1.0);
            else row.add (juce::var());
            rows.add (juce::var (row));
        }
        left -= to - from;
        lanes.add (object ({ { "target", lane.targetId }, { "name", label }, { "enabled", lane.enabled }, { "mode", autoModeName (lane.mode) },
                             { "point_count", total }, { "points", juce::var (rows) }, { "truncated", to < total } }));
    }
    if (one && ! found) { error = "No automation lane '" + a["target"].toString() + "' on track " + juce::String (track) + " (get_automation without 'target' lists the lanes)."; return {}; }
    juce::Array<juce::var> columns;
    for (const char* c : { "index", "seconds", "beats", "value", "curve", "stands_for" }) columns.add (juce::String (c));
    return object ({ { "track", track }, { "lane_count", (int) t.automation.size() }, { "columns", juce::var (columns) }, { "lanes", juce::var (lanes) }, { "lanes_truncated", more } });
}

juce::var McpServer::setAutomation (int track, const juce::var& a, juce::String& error)
{
    if (! a["target"].isString()) { error = "Give 'target': \"volume\", \"pan\" or \"plugin:<slot>:<param>\"."; return {}; }
    const auto target = a["target"].toString();
    const bool hasPoints = a.hasProperty ("points"), hasEnabled = a.hasProperty ("enabled");
    if (hasEnabled && ! a["enabled"].isBool()) { error = "'enabled' must be true or false."; return {}; }
    if (a.hasProperty ("delete") && ! a["delete"].isBool()) { error = "'delete' must be true or false."; return {}; }
    if (a["delete"].isBool() && (bool) a["delete"])
    {
        if (hasPoints || hasEnabled) { error = "'delete' goes alone: leave 'points' and 'enabled' out."; return {}; }
        if (! editor.deleteAutomationLane (track, target, error)) return {};
        const juce::ScopedLock sl (session.lock);
        return object ({ { "track", track }, { "target", target }, { "deleted", true }, { "lane_count", (int) session.tracks[(size_t) track]->automation.size() } });
    }
    if (! hasPoints && ! hasEnabled) { error = "Give 'points', 'enabled' or 'delete'."; return {}; }

    std::vector<AutoPoint> points;
    if (hasPoints)
    {
        const auto listVar = a["points"];
        const auto* list = listVar.getArray();
        if (list == nullptr) { error = "'points' must be a list of {at_seconds or at_beats, value, curve?} ([] empties the lane)."; return {}; }
        if (list->size() > limits::kAutomationPointsSet)
        { error = "At most " + juce::String (limits::kAutomationPointsSet) + " points can be set in one call (got " + juce::String (list->size()) + ")."; return {}; }
        for (int i = 0; i < list->size(); ++i)
        {
            const auto& p = list->getReference (i);
            const auto refusal = [&] (const juce::String& why) { error = "Point " + juce::String (i) + ": " + why; return juce::var(); };
            if (p.getDynamicObject() == nullptr) return refusal ("is not an object ({at_seconds or at_beats, value, curve?}).");
            const auto at = position (p, "at", error);
            if (! at) return refusal (error);
            const bool db = p.hasProperty ("db"), pan = p.hasProperty ("pan");
            if ((int) p.hasProperty ("value") + (int) db + (int) pan != 1 || (db && target != "volume") || (pan && target != "pan"))
                return refusal ("give 'value' (0 to 1), or 'db' on the volume lane, or 'pan' on the pan lane; one of them.");
            double v = 0.0;
            if (db)       { if (! finiteNumber (p["db"], v) || v < -100.0 || v > 12.0) return refusal ("'db' must be a number from -100 to 12."); v = (v + 100.0) / 112.0; }
            else if (pan) { if (! finiteNumber (p["pan"], v) || v < -1.0 || v > 1.0) return refusal ("'pan' must be a number from -1 to 1."); v = (v + 1.0) * 0.5; }
            else if (! finiteNumber (p["value"], v) || v < 0.0 || v > 1.0) return refusal ("'value' must be a number from 0 to 1.");
            AutoPoint point { *at, (float) v, AutoCurveType::Linear };
            if (p.hasProperty ("curve"))
            {
                const auto curve = p["curve"].toString();
                if (curve == "step") point.curve = AutoCurveType::Step;
                else if (curve == "smooth") point.curve = AutoCurveType::Smooth;
                else if (curve != "linear") return refusal ("'curve' must be linear, step or smooth.");
            }
            points.push_back (point);
        }
    }
    else
    {
        // a switch makes no lane: there is nothing to switch
        const juce::ScopedLock sl (session.lock);
        const auto& lanes = session.tracks[(size_t) track]->automation;
        if (std::none_of (lanes.begin(), lanes.end(), [&target] (const AutomationLane& l) { return l.targetId == target; }))
        { error = "No automation lane '" + target + "' on track " + juce::String (track) + ": give 'points' to make it."; return {}; }
    }
    {
        Gesture g (editor, "Set automation");
        if (hasPoints && ! editor.replaceAutomationPoints (track, target, std::move (points), error)) return {};
        if (hasEnabled && ! editor.setAutomationLaneEnabled (track, target, (bool) a["enabled"], error)) return {};
    }
    const juce::ScopedLock sl (session.lock);
    for (const auto& lane : session.tracks[(size_t) track]->automation)
        if (lane.targetId == target)
            return object ({ { "track", track }, { "target", target }, { "enabled", lane.enabled }, { "mode", autoModeName (lane.mode) }, { "point_count", (int) lane.points.size() } });
    return {};
}

juce::var McpServer::rippleResult (const std::vector<Editor::RippleMove>& moves, bool dryRun) const
{
    juce::Array<juce::var> list;
    for (const auto& mv : moves)
        list.add (object ({ { "track", mv.track }, { "kind", mv.kind }, { "index", mv.index },
                            { "from_samples", juce::String (mv.from) }, { "to_samples", juce::String (mv.to) } }));
    if (dryRun)
        return object ({ { "moves", juce::var (list) }, { "dry_run", true } });
    auto out = session.describe();
    if (auto* o = out.getDynamicObject()) o->setProperty ("moves", juce::var (list));
    return out;
}

int McpServer::indexArg (const juce::var& a, const char* key, juce::String& error)
{
    if (! a.hasProperty (key)) { error = juce::String ("Give '") + key + "' (a number, from 0)."; return -1; }
    const auto& v = a[key];
    if (v.isInt())
    {
        const int i = (int) v;
        if (i < 0) { error = juce::String ("'") + key + "' must be 0 or more (numbered from 0)."; return -1; }
        return i;
    }
    if (v.isInt64())
    {
        const juce::int64 n = (juce::int64) v;
        if (n < 0) { error = juce::String ("'") + key + "' must be 0 or more (numbered from 0)."; return -1; }
        if (n > (juce::int64) std::numeric_limits<int>::max()) { error = juce::String ("'") + key + "' is too large."; return -1; }
        return (int) n;
    }
    if (v.isDouble())
    {
        const double d = (double) v;
        if (! std::isfinite (d) || std::trunc (d) != d) { error = juce::String ("'") + key + "' must be a whole number, from 0."; return -1; }
        if (d < 0.0) { error = juce::String ("'") + key + "' must be 0 or more (numbered from 0)."; return -1; }
        if (d > (double) std::numeric_limits<int>::max()) { error = juce::String ("'") + key + "' is too large."; return -1; }
        return (int) d;
    }
    error = juce::String ("'") + key + "' must be a number, from 0.";
    return -1;
}

std::optional<juce::int64> McpServer::samplesOf (const juce::var& a, const std::string& name, bool beats, juce::String& error) const
{
    const auto& v = a[name.c_str()];
    if (! (v.isInt() || v.isInt64() || v.isDouble())) { error = juce::String (name.c_str()) + " must be a number."; return {}; }
    const double value = (double) v;
    if (! std::isfinite (value) || value < 0.0) { error = juce::String (name.c_str()) + " must be 0 or more."; return {}; }
    const juce::ScopedLock sl (session.lock);
    if (session.sampleRate <= 0.0) { error = "The session has no sample rate yet, so no time can be placed: add a track first."; return {}; }
    constexpr double kMaxSamples = (double) (std::numeric_limits<juce::int64>::max() / 4);
    if (! std::isfinite (value * session.sampleRate) || std::abs (value * session.sampleRate) > kMaxSamples)
    {
        error = juce::String (name.c_str()) + " is too large.";
        return {};
    }
    double samples = 0.0;
    if (! beats)
    {
        samples = value * session.sampleRate;
    }
    else
    {
        TempoMap map = session.tempo;
        map.sampleRate = session.sampleRate;
        samples = map.beatsToSamples (value);
    }
    if (! std::isfinite (samples) || std::abs (samples) > kMaxSamples)
    {
        error = juce::String (name.c_str()) + " is too large.";
        return {};
    }
    return (juce::int64) std::llround (samples);
}

std::optional<juce::int64> McpServer::position (const juce::var& a, const std::string& key, juce::String& error) const
{
    const bool inSeconds = a.hasProperty ((key + "_seconds").c_str());
    const bool inBeats = a.hasProperty ((key + "_beats").c_str());
    if (inSeconds == inBeats) { error = juce::String (("Give '" + key + "_seconds' or '" + key + "_beats' (exactly one).").c_str()); return {}; }
    return inSeconds ? samplesOf (a, key + "_seconds", false, error) : samplesOf (a, key + "_beats", true, error);
}

juce::String McpServer::idOf (const juce::AudioProcessorParameter& p)
{
    if (auto* withId = dynamic_cast<const juce::HostedAudioProcessorParameter*> (&p)) return withId->getParameterID();
    return juce::String (p.getParameterIndex());
}
} // namespace olympus
