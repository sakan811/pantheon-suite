// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Dawproject.h"
#include "Edit.h"
#include "OlympusLimits.h"
#include "ReaperProject.h"
#include "Session.h"

#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

// The DAWproject import, shared by import_session (the MCP server) and the Lib menu's "Import DAWproject session...". The file's tracks, faders,
// clips, markers and tempo are made by tool calls, all in one batch, so the import is one undo step and is all or nothing. `call` runs one tool
// (the server's own tool code), on the editor the caller passes: the server passes its editor, the window the editor it owns, so an import lands
// on the undo history of the window it was asked in. Both answers come from here, so they cannot drift apart.
namespace olympus::sessionimport
{
using Call = std::function<void (const juce::String& tool, const juce::var& args, juce::String& error)>;

struct Result
{
    bool ok = false;                    // imported, or (a dry run) checked
    juce::String why, fix;              // refused: what went wrong, and what to do about it
    bool dryRun = false;
    int tracks = 0, clips = 0, markers = 0, audioFiles = 0;
    bool tempoTaken = false;
    double tempoBpm = 0.0;              // a dry run: the tempo the file would set when it takes one, else 0
    juce::StringArray skipped;          // what did not come over, by name
    juce::StringArray files;            // the audio written into the folder
    juce::String undoStep;
    bool canUndo = false;
};

using Pair = std::pair<const char*, juce::var>;
inline juce::var object (std::initializer_list<Pair> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items) o->setProperty (k, v);
    return juce::var (o);
}

// Reads `file` and plans the import into `call`s; a dry run stops there. `folder` receives the audio the file holds (a clip plays it from there).
inline Result run (Session& session, Editor& editor, const juce::File& file, const juce::File& folder, bool dryRun, const Call& call)
{
    Result r;
    const auto refuse = [&r] (const juce::String& why, const juce::String& fix)
    {
        r.ok = false;
        r.why = why;
        r.fix = fix;
        return r;
    };
    // two formats: a DAWproject zip, and an .rpp text session (.rpp), whose audio stays where it is (it is referenced, not copied)
    const bool reaperProject = file.hasFileExtension (".rpp");
    if (! reaperProject && ! file.hasFileExtension (".dawproject"))
        return refuse ("The file " + file.getFileName() + " is not a supported session. Supported: .dawproject (DAWproject) and .rpp (.rpp text session).",
                       "Give a .dawproject file exported from the other program, or an .rpp text session (.rpp).");
    dawproject::Parsed parsed;
    juce::String parseError;
    const bool parsedOk = reaperProject ? reaper::parse (file, parsed, parseError) : dawproject::parse (file, parsed, parseError);
    if (! parsedOk) return refuse (parseError, reaperProject ? "Give an .rpp text session saved as text (.rpp)." : "Give a file exported as DAWproject.");
    int clipCount = 0;
    for (const auto& t : parsed.tracks) clipCount += (int) (t.clips.size() + t.noteClips.size());
    if ((int) parsed.tracks.size() > limits::kBatchCalls * 4 || clipCount > 2000)
        return refuse ("The file holds " + juce::String ((int) parsed.tracks.size()) + " tracks and " + juce::String (clipCount) + " clips, more than one import takes.",
                       "Import a smaller session.");
    bool emptySession;
    int baseTrack;
    { const juce::ScopedLock sl (session.lock); baseTrack = (int) session.tracks.size(); emptySession = baseTrack == 0; }
    const bool takesTempo = emptySession && (parsed.bpm > 0.0 || parsed.numerator > 0);
    juce::StringArray skipped = parsed.skipped;
    if (! emptySession && (parsed.bpm > 0.0 || parsed.numerator > 0))
        skipped.add ("tempo and meter (the project already has tracks; open an empty project to take them)");
    for (const auto& t : parsed.tracks)
        if (t.kind == "other") skipped.add ("track '" + t.name + "' (not an audio or note track)");
    int imported = 0;
    for (const auto& t : parsed.tracks) if (t.kind != "other") ++imported;

    r.tracks = imported;
    r.clips = clipCount;
    r.markers = (int) parsed.markers.size();
    r.audioFiles = (int) parsed.entries.size();
    r.tempoTaken = takesTempo;
    r.skipped = skipped;
    if (dryRun)
    {
        r.ok = true;
        r.dryRun = true;
        r.tempoBpm = takesTempo ? parsed.bpm : 0.0;
        return r;
    }

    // the audio first (files, not the session), then every change as one batch
    // what a refusal removes: the audio this import wrote (never an .rpp session's own files, which are only read)
    std::vector<std::pair<juce::String, juce::File>> extracted;
    const auto discard = [&] { if (! reaperProject) for (auto& x : extracted) x.second.deleteFile(); };
    for (const auto& e : parsed.entries)
    {
        if (reaperProject) { extracted.push_back ({ e, juce::File (e) }); continue; }
        juce::String why;
        const auto out = dawproject::extract (file, e, folder, why);
        if (out == juce::File()) { discard(); return refuse (why, "Nothing was imported."); }
        extracted.push_back ({ e, out });
    }
    const auto pathOf = [&] (const juce::String& entry) -> juce::String
    {
        for (auto& x : extracted) if (x.first == entry) return x.second.getFullPathName();
        return {};
    };
    // an empty session has no rate to place a clip by: it takes the first file's, as the first imported file would (put back if the import is refused)
    bool tookRate = false;
    if (! extracted.empty())
    {
        bool noRate;
        { const juce::ScopedLock sl (session.lock); noRate = ! (session.sampleRate > 0.0); }
        if (noRate)
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (extracted.front().second));
            juce::String rateError;
            tookRate = true;
            if (reader == nullptr || ! session.adoptRate (reader->sampleRate, rateError))
            {
                discard();
                return refuse ("The audio file " + extracted.front().second.getFileName() + " cannot be read" + (rateError.isEmpty() ? juce::String (".") : ": " + rateError),
                               "Nothing was imported.");
            }
        }
    }
    // a step is a tool call, or (`direct`) an Editor change that needs what an earlier step made: a MIDI clip's index, a point's sample
    struct Step { juce::String tool; juce::var args; std::function<bool (juce::String&)> direct; };
    std::vector<Step> steps;
    const auto add = [&steps] (const char* tool, juce::var args) { steps.push_back ({ tool, args, {} }); };
    const auto addDirect = [&steps] (std::function<bool (juce::String&)> fn) { steps.push_back ({ "", juce::var(), std::move (fn) }); };
    if (takesTempo)
    {
        juce::Array<juce::var> points, meters;
        if (parsed.bpm > 0.0) points.add (object ({ { "beat", 0.0 }, { "bpm", parsed.bpm } }));
        if (parsed.numerator > 0 && parsed.denominator > 0) meters.add (object ({ { "bar", 1 }, { "numerator", parsed.numerator }, { "denominator", parsed.denominator } }));
        auto args = object ({});
        if (! points.isEmpty()) args.getDynamicObject()->setProperty ("points", juce::var (points));
        if (! meters.isEmpty()) args.getDynamicObject()->setProperty ("meters", juce::var (meters));
        add ("set_tempo_map", args);
    }
    const double bpm = takesTempo && parsed.bpm > 0.0 ? parsed.bpm : [&] { const juce::ScopedLock sl (session.lock); return session.tempo.bpmAtBeat (0.0); }();
    int next = baseTrack;
    juce::StringArray notes;
    Session* sessionPtr = &session;
    Editor* editorPtr = &editor;
    for (const auto& t : parsed.tracks)
    {
        if (t.kind == "other") continue;
        auto args = object ({ { "name", t.name } });
        if (t.kind == "notes") args.getDynamicObject()->setProperty ("kind", "midi");
        else args.getDynamicObject()->setProperty ("empty", true);
        add ("add_track", args);
        add ("set_track", object ({ { "track", next }, { "gain_db", t.gainDb }, { "pan", t.pan }, { "mute", t.mute } }));
        // a note clip: one MIDI clip with its notes, placed by the tempo in force when the step runs (the batch's tempo step comes before it)
        for (const auto& nc : t.noteClips)
        {
            const int track = next;
            addDirect ([sessionPtr, editorPtr, track, nc] (juce::String& err)
            {
                juce::int64 start = 0, length = 0;
                {
                    const juce::ScopedLock sl (sessionPtr->lock);
                    start = (juce::int64) std::llround (sessionPtr->tempo.beatsToSamples (nc.beat));
                    length = (juce::int64) std::llround (sessionPtr->tempo.beatsToSamples (nc.beat + nc.durationBeats)) - start;
                }
                const auto ref = editorPtr->addMidiClip (track, start, juce::jmax ((juce::int64) 1, length), nc.name, err);
                if (! ref.valid()) return false;
                for (const auto& n : nc.notes)
                    if (editorPtr->addMidiNote (ref.track, ref.clip, n.beat, n.durationBeats, n.key, n.velocity, n.channel, err) < 0)
                        return false;
                return true;
            });
        }
        // the automation of volume and pan: linear gain as the fader's dB, normalised pan as the lane's own 0-1 value, linear pan as -1..1
        for (const auto& au : t.automation)
        {
            const int track = next;
            addDirect ([sessionPtr, editorPtr, track, au] (juce::String& err)
            {
                for (const auto& p : au.points)
                {
                    juce::int64 sample = 0;
                    {
                        const juce::ScopedLock sl (sessionPtr->lock);
                        sample = (juce::int64) std::llround (sessionPtr->tempo.beatsToSamples (p.beat));
                    }
                    float value = 0.0f;
                    if (au.parameter == "volume")
                        value = dbToAutoNorm ((float) juce::Decibels::gainToDecibels ((double) juce::jmax (0.0, p.value), -100.0));
                    else if (au.unit == "normalized")
                        value = (float) juce::jlimit (0.0, 1.0, p.value);
                    else
                        value = (float) (juce::jlimit (-1.0, 1.0, p.value) + 1.0) * 0.5f;
                    if (editorPtr->addAutomationPoint (track, au.parameter, sample, value, AutoCurveType::Linear, err) < 0)
                        return false;
                }
                return true;
            });
        }
        // a notes track whose clips held no note is still named: its MIDI track came over empty
        if (t.kind == "notes" && t.noteClips.empty())
            skipped.add ("the notes of '" + t.name + "' (kept as an empty MIDI track)");
        for (const auto& c : t.clips)
        {
            const double toSeconds = parsed.timeInBeats ? 60.0 / bpm : 1.0;
            // a clip longer than its file (the other program may loop or stretch it) plays what the file holds, and the cut is said
            double length = c.duration * toSeconds;
            const double playStart = c.playStartInBeats ? c.playStart * 60.0 / bpm : c.playStart; // the same tempo as the length
            {
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File (pathOf (c.entry))));
                if (reader != nullptr && reader->sampleRate > 0.0)
                {
                    const double held = (double) reader->lengthInSamples / reader->sampleRate - playStart;
                    if (held <= 0.0) { notes.add ("clip on '" + t.name + "' starts after the end of its audio and was left out"); continue; }
                    if (length > held) { length = held; notes.add ("clip on '" + t.name + "' shortened to the audio's end (" + juce::String (held, 3) + " s)"); }
                }
            }
            auto clipArgs = object ({ { "track", next }, { "file", pathOf (c.entry) }, { "length_seconds", length } });
            if (parsed.timeInBeats) clipArgs.getDynamicObject()->setProperty ("start_beats", c.time);
            else clipArgs.getDynamicObject()->setProperty ("start_seconds", c.time);
            if (playStart > 0.0) clipArgs.getDynamicObject()->setProperty ("offset_seconds", playStart);
            add ("add_clip", clipArgs);
        }
        ++next;
    }
    for (const auto& m : parsed.markers)
        add ("add_marker", object ({ { "name", m.name }, { parsed.timeInBeats ? "at_beats" : "at_seconds", m.time } }));

    juce::String batchError;
    bool changed = false;
    const auto label = "Import " + file.getFileName();
    const bool ok = editor.runBatch (label, [&] (juce::String& err)
    {
        for (size_t i = 0; i < steps.size(); ++i)
        {
            juce::String callError;
            if (steps[i].direct) steps[i].direct (callError);
            else call (steps[i].tool, steps[i].args, callError);
            if (callError.isNotEmpty())
            {
                err = "Call " + juce::String ((int) i) + " (" + steps[i].tool + ") was refused: " + callError;
                return false;
            }
        }
        return true;
    }, false, changed, batchError);
    if (! ok)
    {
        discard();
        if (tookRate)
        {
            const juce::ScopedLock sl (session.lock);
            if (session.tracks.empty()) session.sampleRate = 0.0;
        }
        return refuse (batchError + " Nothing was imported.", "Fix the file or the project and import again; the audio written for it was removed.");
    }
    for (const auto& n : notes) skipped.add (n);
    r.skipped = skipped;
    if (! reaperProject) for (auto& x : extracted) r.files.add (x.second.getFullPathName());
    r.ok = true;
    r.undoStep = label;
    r.canUndo = editor.canUndo();
    return r;
}
} // namespace olympus::sessionimport
