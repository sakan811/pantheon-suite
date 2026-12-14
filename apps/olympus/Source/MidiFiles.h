// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Session.h"
#include "Tempo.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

// Standard MIDI Files, read and written with JUCE's juce::MidiFile. Notes are kept in quarter-note beats (MidiNote), the unit the
// session's clips use, so a file's ticks are converted here and nowhere else. The file is written as type 1 at 960 ticks per quarter
// note: the tempo track (track 0) holds every tempo point and the time signature, and each exported track follows it.
namespace olympus
{
// One track of a file that has notes: its beats are from the file's start.
struct ImportedMidiTrack
{
    juce::String name;
    std::vector<MidiNote> notes;
    std::vector<MidiController> controllers; // control changes and pitch bends, at beats from the file's start
};

// One track to write: the notes are at absolute beats (a clip's start beat is already added).
struct ExportMidiTrack
{
    juce::String name;
    std::vector<MidiNote> notes;
    std::vector<MidiController> controllers;
};

inline constexpr int kMidiTicksPerQuarter = 960;
inline constexpr double kMidiMinNoteBeats = 1.0 / 16.0; // a note with no note-off is at least this long

inline const char* kSmpteRefusal = "This MIDI file counts time in SMPTE frames; only files in beats (PPQ) can be read.";

// Every tempo and time-signature event of a file, in beats, in file order (the first one is the earliest).
struct MidiTempoEvent
{
    double beat = 0.0;
    double bpm = 120.0;
};

struct MidiMeterEvent
{
    double beat = 0.0;
    int numerator = 4;
    int denominator = 4;
};

struct MidiTimeInfo
{
    std::vector<MidiTempoEvent> tempos;
    std::vector<MidiMeterEvent> meters;
};

// Reads the file. A track with no notes is skipped. `time` holds every tempo and time-signature event. Returns false, with the
// reason in `error`, for a missing file, a file that is not MIDI, and an SMPTE file.
inline bool readMidiFile (const juce::File& file, std::vector<ImportedMidiTrack>& out, MidiTimeInfo& time, juce::String& error)
{
    out.clear();
    time = MidiTimeInfo();

    if (! file.existsAsFile())
    {
        error = "There is no MIDI file at " + file.getFullPathName() + ".";
        return false;
    }
    juce::FileInputStream in (file);
    if (! in.openedOk())
    {
        error = "The MIDI file " + file.getFullPathName() + " cannot be opened.";
        return false;
    }

    // createMatchingNoteOffs = false: a note with no note-off is ours to end (see below), not JUCE's
    juce::MidiFile midi;
    if (! midi.readFrom (in, false))
    {
        error = file.getFileName() + " is not a Standard MIDI File.";
        return false;
    }

    const short timeFormat = midi.getTimeFormat();
    if (timeFormat < 0)
    {
        error = kSmpteRefusal;
        return false;
    }
    if (timeFormat == 0)
    {
        error = file.getFileName() + " has no time division.";
        return false;
    }
    const double ticksPerQuarter = (double) timeFormat;

    for (int t = 0; t < midi.getNumTracks(); ++t)
    {
        juce::MidiMessageSequence seq (*midi.getTrack (t));
        seq.updateMatchedPairs();

        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto* holder = seq.getEventPointer (i);
            const auto& msg = holder->message;
            if (msg.isTempoMetaEvent() && msg.getTempoSecondsPerQuarterNote() > 0.0)
            {
                // rounded to 1/1000 bpm: a tempo of 90 is stored as microseconds, and that does not come back exactly
                const double bpm = std::round (60.0 / msg.getTempoSecondsPerQuarterNote() * 1000.0) / 1000.0;
                if (std::isfinite (bpm) && bpm > 0.0)
                    time.tempos.push_back ({ msg.getTimeStamp() / ticksPerQuarter, bpm });
            }
            if (msg.isTimeSignatureMetaEvent())
            {
                int n = 0, d = 0;
                msg.getTimeSignatureInfo (n, d);
                if (n > 0 && n <= 32 && TempoMap::validDenominator (d))
                    time.meters.push_back ({ msg.getTimeStamp() / ticksPerQuarter, n, d });
            }
        }

        std::vector<MidiNote> notes;
        juce::String trackName;
        double lastTick = 0.0;

        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto* holder = seq.getEventPointer (i);
            const auto& msg = holder->message;
            lastTick = std::max (lastTick, msg.getTimeStamp());
            if (msg.isTrackNameEvent() && trackName.isEmpty())
                trackName = msg.getTextFromTextMetaEvent().trim();
        }

        std::vector<MidiController> controllers;
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto& msg = seq.getEventPointer (i)->message;
            MidiController c;
            c.beat = msg.getTimeStamp() / ticksPerQuarter;
            c.channel = msg.getChannel();
            if (msg.isController())
            {
                c.kind = MidiController::Kind::Cc;
                c.number = msg.getControllerNumber();
                c.value = msg.getControllerValue();
            }
            else if (msg.isPitchWheel())
            {
                c.kind = MidiController::Kind::Bend;
                c.value = msg.getPitchWheelValue() - 8192;
            }
            else
                continue;
            if (c.channel >= 1 && c.channel <= 16 && std::isfinite (c.beat))
                controllers.push_back (c);
        }

        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto* holder = seq.getEventPointer (i);
            const auto& msg = holder->message;
            if (! msg.isNoteOn())
                continue;

            MidiNote note;
            note.startBeat = msg.getTimeStamp() / ticksPerQuarter;
            note.pitch = msg.getNoteNumber();
            note.velocity = msg.getVelocity();
            note.channel = msg.getChannel();

            if (holder->noteOffObject != nullptr)
            {
                // a zero-length pair still gets one tick, so the note is not silently dropped on playback
                const double offTick = holder->noteOffObject->message.getTimeStamp();
                note.durationBeats = std::max (offTick - msg.getTimeStamp(), 1.0) / ticksPerQuarter;
            }
            else
            {
                // no note-off: the note runs to the last event of its track
                const double endBeat = std::max (lastTick / ticksPerQuarter, note.startBeat);
                note.durationBeats = std::max (endBeat - note.startBeat, kMidiMinNoteBeats);
            }
            notes.push_back (note);
        }

        if (notes.empty())
            continue;

        std::stable_sort (notes.begin(), notes.end(), [] (const MidiNote& a, const MidiNote& b)
        {
            return a.startBeat < b.startBeat || (a.startBeat == b.startBeat && a.pitch < b.pitch);
        });

        ImportedMidiTrack imported;
        imported.name = trackName.isNotEmpty() ? trackName : "MIDI " + juce::String ((int) out.size() + 1);
        imported.notes = std::move (notes);
        imported.controllers = std::move (controllers);
        out.push_back (std::move (imported));
    }

    // the file's order of events is the track order, so a stable sort keeps the earlier track first on a tie
    std::stable_sort (time.tempos.begin(), time.tempos.end(), [] (const MidiTempoEvent& a, const MidiTempoEvent& b) { return a.beat < b.beat; });
    std::stable_sort (time.meters.begin(), time.meters.end(), [] (const MidiMeterEvent& a, const MidiMeterEvent& b) { return a.beat < b.beat; });
    return true;
}

// The first tempo and time signature only, for callers that need one of each. 0 when the file has none.
inline bool readMidiFile (const juce::File& file, std::vector<ImportedMidiTrack>& out, double& firstBpm, int& num, int& den, juce::String& error)
{
    MidiTimeInfo time;
    firstBpm = 0.0;
    num = 0;
    den = 0;
    if (! readMidiFile (file, out, time, error))
        return false;
    if (! time.tempos.empty())
        firstBpm = time.tempos.front().bpm;
    if (! time.meters.empty())
    {
        num = time.meters.front().numerator;
        den = time.meters.front().denominator;
    }
    return true;
}

// Makes the map's tempo and metre the file's: the tempo points and the meters are replaced by the file's events when it has any
// of each. A meter starts on the bar line of the bar it falls in (floor), since a meter change is always on a bar line.
inline void applyMidiTimeInfo (TempoMap& map, const MidiTimeInfo& time)
{
    if (! time.tempos.empty())
    {
        map.points.assign (1, TempoPoint { 0.0, 120.0, false });
        map.setTempo (0.0, time.tempos.front().bpm);
        for (const auto& t : time.tempos)
            map.setTempo (t.beat, t.bpm);
    }

    if (time.meters.empty())
        return;

    map.meters.assign (1, MeterPoint { 1, 4, 4 });
    map.setSignature (time.meters.front().numerator, time.meters.front().denominator);
    double startBeat = 0.0;
    int startBar = 1;
    double bpb = TempoMap::beatsPerBarOf (map.meters.front());
    for (std::size_t i = 1; i < time.meters.size(); ++i)
    {
        const auto& m = time.meters[i];
        const double bars = std::max (0.0, std::floor ((m.beat - startBeat) / bpb + TempoMap::kGridEps));
        const int bar = startBar + static_cast<int> (std::min (bars, 1.0e6));
        startBeat += bars * bpb;
        startBar = bar;
        map.setMeter (bar, m.numerator, m.denominator);
        bpb = m.numerator * 4.0 / m.denominator;
    }
}

// Writes a type 1 file: track 0 holds the tempo map and the time signature, then one track per entry of `tracks`. Note-offs go
// before note-ons at the same tick. The file is written beside the target and then moved over it, so a failed write leaves
// the old file as it was.
inline bool writeMidiFile (const juce::File& target, const std::vector<ExportMidiTrack>& tracks, const TempoMap& map, juce::String& error)
{
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote (kMidiTicksPerQuarter);
    const auto tick = [] (double beats) { return (juce::int64) std::llround (std::max (0.0, beats) * kMidiTicksPerQuarter); };

    // A ramp has no tempo event of its own in a file, so it is written as one tempo event on every beat it covers.
    juce::MidiMessageSequence tempoTrack;
    const auto addTempo = [&] (double beat, double bpm)
    {
        tempoTrack.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::llround (60000000.0 / std::max (1.0, bpm))), (double) tick (beat));
    };
    for (std::size_t i = 0; i < map.points.size(); ++i)
    {
        const auto& p = map.points[i];
        addTempo (p.beat, p.bpm);
        if (! p.ramp || i + 1 >= map.points.size())
            continue;
        for (double beat = p.beat + 1.0; beat < map.points[i + 1].beat - TempoMap::kBeatEps; beat += 1.0)
            addTempo (beat, map.bpmAtBeat (beat));
    }
    for (const auto& m : map.meters)
        tempoTrack.addEvent (juce::MidiMessage::timeSignatureMetaEvent (m.numerator, m.denominator), (double) tick (map.beatOfBar (m.bar)));
    tempoTrack.sort();
    midi.addTrack (tempoTrack);

    for (const auto& t : tracks)
    {
        struct Event { juce::int64 tick; bool on; juce::MidiMessage msg; };
        std::vector<Event> events;
        events.push_back ({ 0, true, juce::MidiMessage::textMetaEvent (0x03, t.name.isNotEmpty() ? t.name : juce::String ("MIDI")) });
        for (const auto& n : t.notes)
        {
            if (! std::isfinite (n.startBeat) || ! std::isfinite (n.durationBeats) || n.durationBeats <= 0.0)
                continue;
            const int channel = juce::jlimit (1, 16, n.channel);
            const int pitch = juce::jlimit (0, 127, n.pitch);
            const auto on = tick (n.startBeat);
            const auto off = std::max (on + 1, tick (n.startBeat + n.durationBeats));
            const auto velocity = (juce::uint8) juce::jlimit (1, 127, n.velocity);
            events.push_back ({ on, true, juce::MidiMessage::noteOn (channel, pitch, velocity) });
            events.push_back ({ off, false, juce::MidiMessage::noteOff (channel, pitch) });
        }
        for (const auto& c : t.controllers)
        {
            if (! std::isfinite (c.beat)) continue;
            const int channel = juce::jlimit (1, 16, c.channel);
            events.push_back ({ tick (c.beat), true, c.kind == MidiController::Kind::Bend
                                                         ? juce::MidiMessage::pitchWheel (channel, juce::jlimit (0, 16383, c.value + 8192))
                                                         : juce::MidiMessage::controllerEvent (channel, juce::jlimit (0, 127, c.number), juce::jlimit (0, 127, c.value)) });
        }
        // at one tick: note-offs first, so a repeated pitch ends before it starts again
        std::stable_sort (events.begin(), events.end(), [] (const Event& a, const Event& b)
        {
            if (a.tick != b.tick) return a.tick < b.tick;
            return ! a.on && b.on;
        });

        juce::MidiMessageSequence seq;
        for (const auto& e : events)
            seq.addEvent (e.msg, (double) e.tick);
        midi.addTrack (seq);
    }

    const auto folder = target.getParentDirectory();
    if (! folder.isDirectory() && ! folder.createDirectory())
    {
        error = "The folder " + folder.getFullPathName() + " cannot be made.";
        return false;
    }

    juce::TemporaryFile temp (target);
    {
        juce::FileOutputStream out (temp.getFile());
        if (! out.openedOk())
        {
            error = "Cannot write " + target.getFullPathName() + ".";
            return false;
        }
        const bool written = midi.writeTo (out);
        out.flush();
        if (! written || out.getStatus().failed())
        {
            error = "Writing " + target.getFullPathName() + " failed.";
            return false;
        }
    }
    if (! temp.overwriteTargetFileWithTemporary())
    {
        error = "Cannot replace " + target.getFullPathName() + ".";
        return false;
    }
    return true;
}
} // namespace olympus
