// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Json.h"
#include "MidiCheck.h"
#include "MidiRead.h"
#include "StemCheck.h"

#include <functional>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <memory>

// The tools measure_audio, check_stems and check_midi: files (or audio and notes a server hands over) in, StemCheck.h's and MidiCheck.h's findings out as JSON.
namespace pmcp
{
inline constexpr int kStemsPerCall = 64;
inline constexpr double kLongestMinutes = 30.0;

inline juce::String readAudio (const juce::File& file, Audio& out)
{
    if (! file.existsAsFile())
        return "There is no file " + file.getFullPathName() + ".";
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        return file.getFileName() + " is not an audio file this server can read (WAV, AIFF, FLAC, Ogg; MP3 is not).";
    if (reader->sampleRate < 8000.0 || reader->sampleRate > 768000.0 || reader->numChannels < 1 || reader->numChannels > 2)
        return file.getFileName() + " has " + juce::String ((int) reader->numChannels) + " channels at " + juce::String (reader->sampleRate) + " Hz; mono and stereo from 8000 Hz are read.";
    if ((double) reader->lengthInSamples > kLongestMinutes * 60.0 * reader->sampleRate)
        return file.getFileName() + " is longer than " + juce::String (kLongestMinutes, 1) + " minutes.";
    juce::AudioBuffer<float> buffer ((int) reader->numChannels, (int) reader->lengthInSamples);
    if (! reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true))
        return file.getFileName() + " could not be read to its end: it is damaged.";
    out.rate = reader->sampleRate;
    out.bits = (int) reader->bitsPerSample;
    out.isFloat = reader->usesFloatingPointData;
    out.channels.clear();
    for (int c = 0; c < buffer.getNumChannels(); ++c)
        out.channels.emplace_back (buffer.getReadPointer (c), buffer.getReadPointer (c) + buffer.getNumSamples());
    return {};
}

inline juce::var toVar (const Finding& f, bool notes = false)
{
    static constexpr const char* names[] = { "note", "warning", "error" };
    auto out = object ({ { "kind", juce::String (f.kind) }, { "severity", names[(int) f.severity] }, { "suspected", f.suspected }, { "count", f.count } });
    if (! f.unit.empty())
    {
        put (out, "value", f.value);
        put (out, "unit", juce::String (f.unit));
    }
    put (out, "what", juce::String::fromUTF8 (f.text.c_str()));
    juce::Array<juce::var> places;
    for (const auto& p : f.places)
    {
        auto at = object ({});
        if (p.seconds >= 0.0) put (at, "seconds", rounded (p.seconds, 3));
        if (p.endSeconds >= 0.0) put (at, "end_seconds", rounded (p.endSeconds, 3));
        if (notes && p.beat >= 0.0) put (at, "beat", rounded (p.beat, 3));
        if (notes && p.pitch >= 0) { put (at, "pitch", p.pitch); put (at, "note", juce::MidiMessage::getMidiNoteName (p.pitch, true, true, 4)); }
        if (notes && p.track >= 0) put (at, "track", p.track);
        if (p.channel >= 0) put (at, "channel", notes ? juce::var (p.channel) : juce::var (p.channel == 0 ? "left" : "right"));
        if (! propertyNames (at).isEmpty()) places.add (at);
    }
    if (! places.isEmpty())
        put (out, "at", places);
    if (f.count > (int) f.places.size() && f.places.size() == kPlacesListed)
        put (out, "only_first_listed", (int) kPlacesListed);
    return out;
}
inline juce::var toVar (const std::vector<std::string>& texts)
{
    juce::Array<juce::var> list;
    for (const auto& t : texts) list.add (juce::String::fromUTF8 (t.c_str()));
    return list;
}
struct Tally
{
    int errors = 0, warnings = 0, notes = 0;
    void add (const Finding& f) { ++(f.severity == Severity::error ? errors : f.severity == Severity::warning ? warnings : notes); }
    void into (const juce::var& o) const { put (o, "errors", errors); put (o, "warnings", warnings); put (o, "notes", notes); }
};

inline juce::var toVar (const Level& l, const Audio& a)
{
    const auto level = [] (double db) { return db <= -200.0 ? juce::var() : juce::var (rounded (db, 2)); }; // null: silence, or too short to have one
    auto out = object ({ { "peak_dbfs", level (l.peakDb) }, { "true_peak_dbtp", level (l.truePeakDb) }, { "rms_dbfs", level (l.rmsDb) }, { "lufs", level (l.lufs) },
                         { "crest_db", l.peakDb > -200.0 ? juce::var (rounded (l.peakDb - l.rmsDb, 2)) : juce::var() } });
    if (a.channels.size() == 2) put (out, "correlation", rounded (l.correlation, 2));
    if (l.firstSound >= 0.0) { put (out, "first_sound_seconds", rounded (l.firstSound, 3)); put (out, "last_sound_seconds", rounded (l.lastSound, 3)); }
    return out;
}
inline juce::var formatVar (const Audio& a)
{
    return object ({ { "seconds", rounded (a.seconds(), 3) }, { "sample_rate", a.rate }, { "channels", (int) a.channels.size() }, { "bits", a.bits }, { "float", a.isFloat } });
}

// One stem of check_stems: where it comes from, and what loads it (empty: it worked).
struct StemSource
{
    juce::String name;
    std::function<juce::String (Audio&)> load;
    bool rendered = false; // from a session, rendered up to the end of its last clip: see kNotInARender
};

// What a render of a session cannot show: it stops with the last clip whatever still sounds, and it has replaced what is not a number.
inline constexpr const char* kNotInARender = "In the session's own tracks: samples that are not numbers (the render makes them silence) and an end cut off inside a sound (the render stops with the last clip). Export the stems and give them as 'files' to check their ends.";

inline juce::var checkStems (const std::vector<StemSource>& sources, juce::String& error)
{
    if (sources.empty() || sources.size() > (size_t) kStemsPerCall)
    {
        error = "Give 1 to " + juce::String (kStemsPerCall) + " stems.";
        return {};
    }
    StemSet set;
    Tally tally;
    juce::Array<juce::var> stems, between;
    for (const auto& source : sources)
    {
        Audio a; // one at a time: a song of stems does not fit in memory
        if (const auto problem = source.load (a); problem.isNotEmpty())
        {
            error = problem + " Nothing was checked.";
            return {};
        }
        auto findings = checkStem (a);
        if (source.rendered)
            findings.erase (std::remove_if (findings.begin(), findings.end(), [] (const Finding& f) { return f.kind == "ends_mid_sound"; }), findings.end());
        juce::Array<juce::var> list;
        for (const auto& f : findings) { tally.add (f); list.add (toVar (f)); }
        set.add (a);
        stems.add (object ({ { "stem", source.name }, { "format", formatVar (a) }, { "level", toVar (measure (a), a) }, { "findings", list } }));
    }
    for (const auto& r : set.between())
    {
        tally.add (r.finding);
        auto f = toVar (r.finding);
        juce::Array<juce::var> who { sources[(size_t) r.first].name };
        if (r.second >= 0) who.add (sources[(size_t) r.second].name);
        put (f, "stems", who);
        between.add (f);
    }
    auto out = object ({});
    tally.into (out);
    put (out, "stems", stems);
    put (out, "between_stems", between);
    put (out, "looked_for", toVar (stemChecks()));
    juce::String notLooked = stemNotChecked();
    if (std::any_of (sources.begin(), sources.end(), [] (const StemSource& x) { return x.rendered; })) notLooked << " " << kNotInARender;
    put (out, "not_looked_for", notLooked);
    return out;
}

inline juce::var measureVar (const juce::File& file, juce::String& error)
{
    Audio a;
    if (error = readAudio (file, a); error.isNotEmpty())
        return {};
    for (auto& c : a.channels)
        for (auto& v : c)
            if (! std::isfinite (v)) { error = file.getFileName() + " holds samples that are not numbers: check_stems says where."; return {}; }
    return object ({ { "file", file.getFullPathName() }, { "format", formatVar (a) }, { "level", toVar (measure (a), a) } });
}

// Reads a .mid file: notes paired in the order they were pressed, tempo map applied.
inline juce::String readMidi (const juce::File& file, MidiPart& out, juce::MidiMessageSequence* events = nullptr)
{
    if (! file.existsAsFile())
        return "There is no file " + file.getFullPathName() + ".";
    if (file.getSize() > 32 * 1024 * 1024)
        return file.getFileName() + " is over 32 MB: not a MIDI file of a song.";
    juce::FileInputStream stream (file);
    juce::MidiFile midi;
    if (! stream.openedOk() || ! readMidiEvents (stream, midi))
        return file.getFileName() + " is not a MIDI file, or it is damaged.";
    const int ppq = midi.getTimeFormat();
    out = {};
    out.beatsKnown = ppq > 0;
    out.ticksPerBeat = std::max (0, ppq);
    juce::MidiMessageSequence tempos;
    midi.findAllTempoEvents (tempos);
    for (const auto* e : tempos)
        out.tempos.push_back ({ 0.0, ppq > 0 ? e->message.getTimeStamp() / ppq : 0.0, 60.0 / std::max (1e-6, e->message.getTempoSecondsPerQuarterNote()) });
    std::vector<std::vector<double>> ticks;
    for (int t = 0; t < midi.getNumTracks(); ++t)
    {
        ticks.emplace_back();
        for (const auto* e : *midi.getTrack (t)) ticks.back().push_back (e->message.getTimeStamp());
    }
    midi.convertTimestampTicksToSeconds();
    for (size_t i = 0; i < out.tempos.size(); ++i) // the seconds of a tempo follow from the ones before it
        out.tempos[i].seconds = i == 0 ? out.tempos[0].beat * 0.5 : out.tempos[i - 1].seconds + (out.tempos[i].beat - out.tempos[i - 1].beat) * 60.0 / out.tempos[i - 1].bpm;
    const double end = midi.getLastTimestamp();
    for (int t = 0; t < midi.getNumTracks(); ++t)
    {
        std::map<std::pair<int, int>, std::vector<size_t>> open;
        double lastBeat = 0.0;
        const auto& track = *midi.getTrack (t);
        for (int i = 0; i < track.getNumEvents(); ++i)
        {
            const auto& m = track.getEventPointer (i)->message;
            const double seconds = m.getTimeStamp(), beat = ppq > 0 ? ticks[(size_t) t][(size_t) i] / ppq : 0.0;
            lastBeat = std::max (lastBeat, beat);
            const std::pair<int, int> key { m.getChannel(), m.isNoteOnOrOff() ? m.getNoteNumber() : -1 };
            if (events != nullptr && m.getChannel() > 0) events->addEvent (m);
            if (m.isNoteOn())
            {
                open[key].push_back (out.notes.size());
                out.notes.push_back ({ t, m.getChannel(), m.getNoteNumber(), m.getVelocity(), seconds, end, beat, beat, false });
            }
            else if (m.isNoteOff())
            {
                auto& waiting = open[key];
                if (waiting.empty()) { ++out.strayOffs; continue; }
                auto& n = out.notes[waiting.front()];
                waiting.erase (waiting.begin());
                n.end = seconds;
                n.endBeat = beat;
                n.closed = true;
            }
            else if (m.isPitchWheel()) out.controls.push_back ({ t, m.getChannel(), true, m.getPitchWheelValue(), seconds, beat });
            else if (m.isControllerOfType (64)) out.controls.push_back ({ t, m.getChannel(), false, m.getControllerValue(), seconds, beat });
        }
        for (const auto& [key, waiting] : open)
            for (const auto i : waiting) out.notes[i].endBeat = std::max (out.notes[i].startBeat, lastBeat);
    }
    if (events != nullptr) events->sort();
    return {};
}

inline bool parseKey (const juce::String& text, MidiOptions& o)
{
    const auto t = text.trim();
    const int letter = juce::String ("C D EF G A B").indexOfChar (juce::CharacterFunctions::toUpperCase (t[0]));
    if (t.isEmpty() || t[0] == ' ' || letter < 0)
        return false;
    int root = letter;
    auto rest = t.substring (1);
    if (rest.startsWithChar ('#')) { ++root; rest = rest.substring (1); }
    else if (rest.startsWithChar ('b')) { --root; rest = rest.substring (1); }
    rest = rest.trim();
    if (rest == "m" || rest.equalsIgnoreCase ("minor") || rest.equalsIgnoreCase ("min")) o.minor = true;
    else if (rest.isEmpty() || rest.equalsIgnoreCase ("major") || rest.equalsIgnoreCase ("maj")) o.minor = false;
    else return false;
    o.root = (root + 12) % 12;
    return true;
}
inline juce::String keyName (int root, bool minor)
{
    static constexpr const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[root]) + (minor ? " minor" : " major");
}

// The options every check_midi takes; false: `error` says what is wrong.
inline bool midiOptions (const juce::var& args, MidiOptions& o, juce::String& error)
{
    o.lowest = args.hasProperty ("lowest_pitch") ? (int) args["lowest_pitch"] : 0;
    o.highest = args.hasProperty ("highest_pitch") ? (int) args["highest_pitch"] : 127;
    if (o.lowest < 0 || o.highest > 127 || o.lowest > o.highest) error = "'lowest_pitch' and 'highest_pitch' go from 0 to 127 (60 is C4), the lowest first.";
    if (args.hasProperty ("key") && ! parseKey (args["key"].toString(), o)) error = "'key' has to be like 'C major', 'F# minor' or 'Bbm'.";
    if (args.hasProperty ("free_time")) o.timing = ! (bool) args["free_time"];
    return error.isEmpty();
}

inline juce::var midiVar (const MidiPart& part, const MidiOptions& o)
{
    const auto report = checkMidi (part, o);
    Tally tally;
    juce::Array<juce::var> findings;
    for (const auto& f : report.findings) { tally.add (f); findings.add (toVar (f, true)); }
    auto out = object ({ { "notes_checked", (int) part.notes.size() } });
    tally.into (out);
    put (out, "key", report.root >= 0 ? object ({ { "name", keyName (report.root, report.minor) }, { "guessed", o.root < 0 }, { "share_of_notes_in_it", rounded (report.inKey, 3) } }) : juce::var ("none fits well enough to judge"));
    put (out, "grid", report.gridBeats > 0.0 ? juce::var (rounded (report.gridBeats, 4)) : juce::var ("none: timing was not judged"));
    put (out, "findings", findings);
    put (out, "looked_for", toVar (midiChecks()));
    put (out, "not_looked_for", midiNotChecked());
    return out;
}
inline juce::var checkMidiFile (const juce::var& args, juce::String& error)
{
    MidiOptions o;
    MidiPart part;
    if (! midiOptions (args, o, error)) return {};
    const auto file = fileAt (args["file"].toString());
    if (error = readMidi (file, part); error.isNotEmpty()) return {};
    auto out = midiVar (part, o);
    put (out, "file", file.getFullPathName());
    return out;
}

// The descriptions, so that every server says the same of the same tool.
inline const char* checkStemsAbout()
{
    return "Finds what is wrong with stems as audio: clipping, clicks, dropouts, silence, DC, hum, a dead, inverted or copied channel, cut-off starts and ends; and between stems: copies, inverted and delayed copies, sample rates and lengths that do not match. "
           "Give all stems of a song in one call. Each finding has a kind, a severity, whether it is only suspected, how many, and where in seconds. 'looked_for' is all that was checked.";
}
inline const char* checkMidiAbout()
{
    return "Finds what is wrong with MIDI notes: hung notes, doubles, overlaps, ghost notes, notes far off in pitch, time or velocity, notes outside the key or the instrument's range, a pedal or pitch bend left on, odd tempos. "
           "Give the song's key and the instrument's range when you know them: a guessed key only gives notes, not warnings. 'looked_for' is all that was checked.";
}
inline juce::var checkMidiTool()
{
    return tool ("check_midi", checkMidiAbout(),
                 { { "file", prop ("string", "Path of the .mid file") }, { "key", prop ("string", "The song's key: 'C major', 'F# minor', 'Bbm'") }, { "lowest_pitch", prop ("integer", "The lowest note the instrument plays, 0-127 (60 is C4)") },
                   { "highest_pitch", prop ("integer", "The highest note it plays") }, { "free_time", prop ("boolean", "true: played freely, do not look for notes off the grid") } }, { "file" });
}
inline juce::var checkStemsTool() { return tool ("check_stems", checkStemsAbout(), { { "files", listOf ("string", "Paths of the audio files, 1 to 64, mono or stereo, up to 30 minutes each") } }, { "files" }); }
inline juce::var checkStemFiles (const juce::var& args, juce::String& error)
{
    std::vector<StemSource> sources;
    for (const auto& path : *args["files"].getArray())
    {
        const auto file = fileAt (path.toString());
        sources.push_back ({ file.getFullPathName(), [file] (Audio& a) { return readAudio (file, a); } });
    }
    return checkStems (sources, error);
}
} // namespace pmcp
