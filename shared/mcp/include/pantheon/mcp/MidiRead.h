// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <juce_audio_basics/juce_audio_basics.h>
#include <map>
#include <utility>
#include <vector>

// Reads a .mid file so that a note with no length (a score's grace note) keeps its own note-off. juce::MidiFile puts the note-offs of a tick before its
// note-ons, so such a note would hang, or last until the next one of its pitch.
namespace pmcp
{
// The same events, with a note-off behind the note-on of its tick where it belongs to that one: nothing sounds that it could end, and without it
// the notes that follow would have too few. Right for every file without a stray note-off, and for one with nothing worse; where a pitch has a stray
// one and a hung or a zero-length note as well, the lost order cannot be told and a note may get the wrong end.
inline juce::MidiMessageSequence withNotesOfNoLength (const juce::MidiMessageSequence& in)
{
    struct Key
    {
        int onsLeft = 0, offsLeft = 0, sounding = 0;
        std::vector<juce::MidiMessage> ends; // of nothing yet, at the tick we are at
    };
    std::map<std::pair<int, int>, Key> keys;
    const auto keyOf = [&keys] (const juce::MidiMessage& m) -> Key& { return keys[{ m.getChannel(), m.getNoteNumber() }]; };
    for (const auto* e : in)
    {
        if (e->message.isNoteOn()) ++keyOf (e->message).onsLeft;
        else if (e->message.isNoteOff()) ++keyOf (e->message).offsLeft;
    }
    juce::MidiMessageSequence out;
    const auto release = [&out] (Key& k)
    {
        for (const auto& m : k.ends) out.addEvent (m);
        k.ends.clear();
    };
    for (const auto* e : in)
    {
        const auto& m = e->message;
        if (m.isNoteOff())
        {
            auto& k = keyOf (m);
            --k.offsLeft;
            if (k.sounding > 0) { --k.sounding; out.addEvent (m); }
            else
            {
                if (! k.ends.empty() && k.ends.front().getTimeStamp() < m.getTimeStamp()) release (k);
                k.ends.push_back (m);
            }
        }
        else if (m.isNoteOn())
        {
            auto& k = keyOf (m);
            const bool ownEnd = ! k.ends.empty() && k.ends.back().getTimeStamp() >= m.getTimeStamp() && k.onsLeft + k.sounding > k.offsLeft;
            --k.onsLeft;
            if (ownEnd)
            {
                out.addEvent (m);
                out.addEvent (k.ends.back());
                k.ends.pop_back();
                continue;
            }
            release (k); // they end nothing, and must not end this one
            ++k.sounding;
            out.addEvent (m);
        }
        else out.addEvent (m);
    }
    for (auto& [id, k] : keys) release (k);
    return out;
}

// False when it is not a MIDI file, or a damaged one. A note-off that is missing is not made up.
inline bool readMidiEvents (juce::InputStream& stream, juce::MidiFile& midi)
{
    if (! midi.readFrom (stream, false))
        return false;
    std::vector<juce::MidiMessageSequence> tracks;
    for (int t = 0; t < midi.getNumTracks(); ++t) tracks.push_back (withNotesOfNoLength (*midi.getTrack (t)));
    midi.clear(); // the tracks only: the time format stays
    for (const auto& t : tracks) midi.addTrack (t);
    return true;
}
} // namespace pmcp
