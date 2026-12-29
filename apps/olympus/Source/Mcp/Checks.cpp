// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The checks for anomalies in the song's stems and notes, and what an answer rests on: the evidence number each one gets, and when it goes stale.

#include "../Mcp.h"

#include <pantheon/mcp/FileChecks.h>

namespace olympus
{
namespace
{
// A null argument counts as left out, as in every tool.
bool given (const juce::var& a, const char* name) { return a.hasProperty (name) && ! a[name].isVoid(); }

juce::String nameOf (const Track& t, int index) { return juce::String (index) + ": " + t.name; }

// The notes and controllers of a track where the song plays them: muted clips left out, a note cut where its clip ends.
void addTrack (const Track& t, int index, const TempoMap& map, double rate, pmcp::MidiPart& out)
{
    std::vector<MidiNote> notes;
    std::vector<MidiController> controllers;
    for (const auto& mc : t.midiClips)
        if (! mc.mute) Editor::appendClipNotes (map, mc, true, notes, &controllers);
    const auto seconds = [&] (double beat) { return map.beatsToSamples (beat) / rate; };
    for (const auto& n : notes)
    {
        const double end = n.startBeat + n.durationBeats;
        out.notes.push_back ({ index, n.channel, n.pitch, n.velocity, seconds (n.startBeat), seconds (end), n.startBeat, end, true });
    }
    for (const auto& c : controllers)
    {
        const bool bend = c.kind == MidiController::Kind::Bend;
        if (bend || (c.kind == MidiController::Kind::Cc && c.number == 64))
            out.controls.push_back ({ index, c.channel, bend, bend ? c.value + 8192 : c.value, seconds (c.beat), c.beat });
    }
}
} // namespace

juce::var McpServer::checkMidi (const juce::var& a, juce::String& error)
{
    if (given (a, "file"))
    {
        if (given (a, "track")) error = "Give either 'file' or 'track', not both.";
        return error.isEmpty() ? pmcp::checkMidiFile (a, error) : juce::var();
    }
    pmcp::MidiOptions options;
    if (! pmcp::midiOptions (a, options, error)) return {};
    const int only = given (a, "track") ? session.findTrack (a["track"], error) : -1;
    if (error.isNotEmpty()) return {};
    pmcp::MidiPart part;
    juce::Array<juce::var> checked;
    {
        const juce::ScopedLock sl (session.lock);
        for (int i = 0; i < (int) session.tracks.size(); ++i)
        {
            const auto& t = *session.tracks[(size_t) i];
            if (! t.isMidi || (only >= 0 && i != only)) continue;
            addTrack (t, i, session.tempo, session.sampleRate, part);
            checked.add (nameOf (t, i));
        }
        for (const auto& p : session.tempo.points)
            part.tempos.push_back ({ session.tempo.beatsToSamples (p.beat) / session.sampleRate, p.beat, p.bpm });
    }
    if (checked.isEmpty())
    {
        error = only >= 0 ? "Track " + juce::String (only) + " is not a MIDI track." : "There are no MIDI tracks to check. Give 'file' to check a .mid file.";
        return {};
    }
    auto out = pmcp::midiVar (part, options);
    pmcp::put (out, "tracks_checked", checked);
    return out;
}

juce::var McpServer::checkStems (const juce::var& a, juce::String& error)
{
    if (given (a, "files"))
    {
        if (given (a, "tracks")) error = "Give either 'files' or 'tracks', not both.";
        return error.isEmpty() ? pmcp::checkStemFiles (a, error) : juce::var();
    }
    std::vector<int> wanted;
    if (const auto* list = a["tracks"].getArray())
    {
        for (const auto& t : *list)
        {
            const int index = session.findTrack (t, error);
            if (index < 0) return {};
            if (std::find (wanted.begin(), wanted.end(), index) == wanted.end()) wanted.push_back (index);
        }
        if (wanted.empty()) { error = "'tracks' is empty: name at least one, or leave it out for all."; return {}; }
    }
    {
        // refused before the render, which can take minutes
        const juce::ScopedLock sl (session.lock);
        int toCheck = (int) wanted.size();
        if (wanted.empty())
            for (const auto& name : session.stemNamesLocked())
                if (const int i = name.upToFirstOccurrenceOf ("-", false, false).getIntValue() - 1; juce::isPositiveAndBelow (i, (int) session.tracks.size()) && ! session.tracks[(size_t) i]->isBus()) ++toCheck;
        if (toCheck > pmcp::kStemsPerCall)
            error = "These are " + juce::String (toCheck) + " tracks and one call checks " + juce::String (pmcp::kStemsPerCall) + ": name some of them in 'tracks'.";
        else if ((double) session.length() > pmcp::kLongestMinutes * 60.0 * session.sampleRate)
            error = "The session is longer than " + juce::String (pmcp::kLongestMinutes, 0) + " minutes, the most that is checked.";
    }
    if (error.isNotEmpty()) return {};
    struct Folder { juce::File dir; ~Folder() { dir.deleteRecursively(); } };
    const Folder folder { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-check-" + juce::Uuid().toString()) };
    RenderOptions o;
    o.folder = folder.dir;
    o.writeMix = false;
    RenderResult r;
    if (! session.renderStems (o, r, error)) return {};
    std::vector<pmcp::StemSource> sources;
    std::vector<bool> heard;
    juce::Array<juce::var> left;
    {
        const juce::ScopedLock sl (session.lock);
        heard.resize (session.tracks.size(), false);
        for (const auto& s : r.stems)
        {
            const juce::File file (s.file);
            const int index = file.getFileName().upToFirstOccurrenceOf ("-", false, false).getIntValue() - 1;
            if (! juce::isPositiveAndBelow (index, (int) heard.size())) continue;
            heard[(size_t) index] = true;
            const auto& t = *session.tracks[(size_t) index];
            const bool named = std::find (wanted.begin(), wanted.end(), index) != wanted.end();
            if (wanted.empty() ? ! t.isBus() : named) // a bus is its tracks again: it would be taken for a copy of them
                sources.push_back ({ nameOf (t, index), [file] (pmcp::Audio& out) { return pmcp::readAudio (file, out); }, true });
        }
        for (int i = 0; i < (int) heard.size(); ++i)
        {
            const auto& t = *session.tracks[(size_t) i];
            const bool named = std::find (wanted.begin(), wanted.end(), i) != wanted.end();
            if (! heard[(size_t) i] && (wanted.empty() || named)) left.add (nameOf (t, i) + " (muted, or silenced by a solo)");
            else if (wanted.empty() && t.isBus()) left.add (nameOf (t, i) + " (a bus: name it in 'tracks' to check it)");
        }
    }
    if (sources.empty()) { error = "None of these tracks gives a stem: they are muted, or a solo silences them."; return {}; }
    auto out = pmcp::checkStems (sources, error);
    if (error.isNotEmpty()) return {};
    pmcp::put (out, "not_checked", left);
    return out;
}

juce::var McpServer::callChecks (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name != "check_stems" && name != "check_midi" && ! pmcp::Harness::handles (name))
    {
        handled = false;
        return {};
    }
    if (pmcp::Harness::handles (name))
        return harness.call (name, a, stateText(), error);
    const auto list = baseTools(); // kept: getArray() points into it
    for (const auto& t : *list.getArray())
        if (t["name"].toString() == name) error = pmcp::argumentProblem (t["inputSchema"], a);
    if (error.isNotEmpty()) return {};
    return name == "check_stems" ? checkStems (a, error) : checkMidi (a, error);
}

// Whether an answer says what the user has: project_info does, and so does every edit that answers with the session.
static bool tellsOfLibrary (const juce::var& v)
{
    if (const auto* list = v.getArray()) return std::any_of (list->begin(), list->end(), tellsOfLibrary);
    auto* o = v.getDynamicObject();
    if (o == nullptr) return false;
    if (o->hasProperty ("sounds_owned") || o->hasProperty ("licensed")) return true;
    return std::any_of (o->getProperties().begin(), o->getProperties().end(), [] (const auto& p) { return tellsOfLibrary (p.value); });
}

juce::String McpServer::evidenceFor (const juce::String& name, const juce::var& a, const juce::var& answer)
{
    if (pmcp::Harness::handles (name)) return {};
    // these write a file and leave the song as it was; anything else that is not a read may have changed it
    static constexpr const char* writes[] = { "render_stems", "export_mix", "export_midi" };
    static constexpr const char* keeps[] = { "save_project", "set_journal_file", "set_export_profile", "set_template_folder", "set_library" };
    // these also tell of the project file, the journal, the saved settings and what the user has, which are the second line of the state
    static constexpr const char* books[] = { "project_info", "get_capabilities", "get_journal", "list_templates", "list_recent", "list_library", "detect_library", "list_plugins", "list_presets" };
    const auto among = [&name] (const auto& names) { return std::any_of (std::begin (names), std::end (names), [&name] (const char* n) { return name == n; }); };
    if (! readOnlyTool (name) && ! among (writes) && ! among (keeps))
        ++changes;
    const bool filesOnly = (given (a, "file") || given (a, "files")) && ! given (a, "track") && ! given (a, "snapshot") && readOnlyTool (name);
    const auto state = filesOnly ? juce::String() : among (books) || among (keeps) || tellsOfLibrary (answer) ? stateText() : stateText().upToFirstOccurrenceOf ("\n", false, false);
    return harness.record (name, a, answer, state, among (writes));
}

void McpServer::addCheckTools (juce::Array<juce::var>& list)
{
    list.add (pmcp::tool ("check_stems", juce::String (pmcp::checkStemsAbout()) + " Without 'files' the session's own tracks are rendered and checked, each through its chain and fader; 'not_checked' names the ones left out.",
                          { { "files", pmcp::listOf ("string", "Paths of audio files, 1 to 64, mono or stereo, up to 30 minutes each") },
                            { "tracks", pmcp::object ({ { "type", "array" }, { "description", "Or: these tracks, by number from 0 or by name. Default: every track that sounds, no buses. At most 64 tracks, of up to 30 minutes" } }) } }));
    list.add (pmcp::tool ("check_midi", juce::String (pmcp::checkMidiAbout()) + " Without 'file' the session's MIDI tracks are checked as they play; muted clips are left out.",
                          { { "track", pmcp::object ({ { "description", "Only this MIDI track, by number from 0 or by name. Default: all of them" } }) }, { "file", pmcp::prop ("string", "Or: the path of a .mid file") },
                            { "key", pmcp::prop ("string", "The song's key: 'C major', 'F# minor', 'Bbm'") }, { "lowest_pitch", pmcp::prop ("integer", "The lowest note the instrument plays, 0-127 (60 is C4)") },
                            { "highest_pitch", pmcp::prop ("integer", "The highest note it plays") }, { "free_time", pmcp::prop ("boolean", "true: played freely, do not look for notes off the grid") } }));
    for (const auto& t : pmcp::Harness::tools()) list.add (t);
}
} // namespace olympus
