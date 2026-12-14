// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Edit.h"
#include "Session.h"

#include <algorithm>
#include <cmath>
#include <vector>

// The MIDI tools of the server (roadmap P7, slice 1): reading a clip's notes as a compact table an agent can use without a picture, and
// the Editor's note operators behind one selection spec. The operators themselves are the Editor's; this file only selects, calls, and
// says what changed.
namespace olympus::miditools
{
// Which notes an operator reaches. Every condition that is set must hold; none set means every note. Starts are in beats from the clip's start.
struct Selection
{
    int pitchMin = 0, pitchMax = 127;
    int velocityMin = 0, velocityMax = 127;
    int channel = 0;                                   // 0: any
    double startMin = -1.0e18, startMax = 1.0e18;      // start >= startMin and start < startMax
    std::vector<int> indices;
    bool hasIndices = false;
};

inline std::vector<int> select (const MidiClip& mc, const Selection& s)
{
    std::vector<int> out;
    for (int i = 0; i < (int) mc.notes.size(); ++i)
    {
        const auto& n = mc.notes[(size_t) i];
        if (s.hasIndices && std::find (s.indices.begin(), s.indices.end(), i) == s.indices.end()) continue;
        if (n.pitch < s.pitchMin || n.pitch > s.pitchMax) continue;
        if (n.velocity < s.velocityMin || n.velocity > s.velocityMax) continue;
        if (s.channel != 0 && n.channel != s.channel) continue;
        if (n.startBeat < s.startMin || n.startBeat >= s.startMax) continue;
        out.push_back (i);
    }
    return out;
}

// Middle C (60) is C4.
inline juce::String pitchName (int pitch)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int p = juce::jlimit (0, 127, pitch);
    return juce::String (names[p % 12]) + juce::String (p / 12 - 1);
}

// A pitch given as a number 0-127 or a note name ("C4", "F#3", "Bb2"; 60 is C4). Returns -1 when it is neither.
inline int parsePitch (const juce::var& v)
{
    if (v.isInt() || v.isInt64() || v.isDouble())
    {
        const double d = (double) v;
        return (std::trunc (d) == d && d >= 0.0 && d <= 127.0) ? (int) d : -1;
    }
    if (! v.isString()) return -1;
    const auto t = v.toString().trim();
    if (t.length() < 2) return -1;
    static const int base[] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
    const auto letter = juce::CharacterFunctions::toUpperCase (t[0]);
    if (letter < 'A' || letter > 'G') return -1;
    int pitch = base[letter - 'A'];
    int i = 1;
    if (t[i] == '#') { ++pitch; ++i; }
    else if (t[i] == 'b') { --pitch; ++i; }
    const auto octave = t.substring (i);
    if (octave.isEmpty() || ! octave.containsOnly ("-0123456789") || octave.length() > 2) return -1;
    pitch += (octave.getIntValue() + 1) * 12;
    return pitch >= 0 && pitch <= 127 ? pitch : -1;
}

inline juce::var noteVar (const MidiNote& n)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("start_beats", n.startBeat);
    o->setProperty ("duration_beats", n.durationBeats);
    o->setProperty ("pitch", n.pitch);
    o->setProperty ("name", pitchName (n.pitch));
    o->setProperty ("velocity", n.velocity);
    o->setProperty ("channel", n.channel);
    return juce::var (o);
}

// One clip: where it is, and its notes as rows under `columns` (units in the column names), from `offset`, at most `limit`.
inline juce::var describeClip (const Session& session, int clipIndex, const MidiClip& mc, const std::vector<int>& indices, int offset, int limit)
{
    auto* o = new juce::DynamicObject();
    const double rate = session.sampleRate > 0.0 ? session.sampleRate : 1.0;
    o->setProperty ("clip", clipIndex);
    o->setProperty ("name", mc.name);
    o->setProperty ("start_seconds", (double) mc.start / rate);
    o->setProperty ("length_seconds", (double) mc.length / rate);
    const double startBeats = session.tempo.samplesToBeats ((double) mc.start);
    o->setProperty ("start_beats", startBeats);
    o->setProperty ("length_beats", session.tempo.samplesToBeats ((double) mc.end()) - startBeats);
    o->setProperty ("muted", mc.mute);
    o->setProperty ("beat_locked", mc.beatLocked);
    o->setProperty ("note_count", (int) mc.notes.size());
    o->setProperty ("controller_count", (int) mc.controllers.size());
    {
        juce::Array<juce::var> ctl;
        for (const auto& c : mc.controllers)
        {
            if (ctl.size() >= 500) break;
            auto* co = new juce::DynamicObject();
            co->setProperty ("beat", c.beat);
            if (c.kind == MidiController::Kind::Bend) co->setProperty ("bend", c.value);
            else { co->setProperty ("cc", c.number); co->setProperty ("value", c.value); }
            co->setProperty ("channel", c.channel);
            ctl.add (juce::var (co));
        }
        o->setProperty ("controllers", juce::var (ctl));
    }
    o->setProperty ("matching_count", (int) indices.size());
    juce::Array<juce::var> columns;
    for (const char* c : { "index", "start_beats", "duration_beats", "pitch", "name", "velocity", "channel" })
        columns.add (juce::String (c));
    o->setProperty ("columns", juce::var (columns));
    juce::Array<juce::var> rows;
    const int from = juce::jlimit (0, (int) indices.size(), offset);
    const int to = juce::jmin ((int) indices.size(), from + limit);
    for (int k = from; k < to; ++k)
    {
        const int i = indices[(size_t) k];
        const auto& n = mc.notes[(size_t) i];
        juce::Array<juce::var> row;
        row.add (i); row.add (n.startBeat); row.add (n.durationBeats); row.add (n.pitch); row.add (pitchName (n.pitch)); row.add (n.velocity); row.add (n.channel);
        rows.add (juce::var (row));
    }
    o->setProperty ("rows", juce::var (rows));
    o->setProperty ("truncated", to < (int) indices.size());
    return juce::var (o);
}

enum class Kind { Quantize, Transpose, Legato, RemoveOverlaps, Humanize, Move, Resize, Velocity, Reverse, Invert, Strum };

struct Op
{
    Kind kind = Kind::Quantize;
    Grid grid = Grid::Quarter;
    double strength = 1.0, swing = 0.0;
    int semitones = 0;
    double deltaBeats = 0.0;
    int deltaPitch = 0;
    double timingBeats = 0.0;
    int velocityRange = 0;          // humanize
    int velocitySet = 0;            // velocity: set (1..127), or 0
    int velocityAdd = 0;
    double velocityScale = 1.0;
    bool scaleVelocity = false;
    double spacingBeats = 0.0;      // strum: the gap between one string of a chord and the next
    bool strumDown = true;          // strum: low string first (true) or high string first
};

// The ops transform_notes takes and the settings each one takes, in one table: the handler checks a call against it and
// `get_capabilities` lists it.
struct OpSpec { const char* name; Kind kind; std::vector<const char*> settings; };
inline const std::vector<OpSpec>& opSpecs()
{
    static const std::vector<OpSpec> specs {
        { "quantize", Kind::Quantize, { "grid", "strength", "swing" } },
        { "transpose", Kind::Transpose, { "semitones" } },
        { "move", Kind::Move, { "delta_beats", "delta_pitch" } },
        { "resize", Kind::Resize, { "delta_beats" } },
        { "humanize", Kind::Humanize, { "timing_beats", "velocity" } },
        { "velocity", Kind::Velocity, { "set", "add", "scale" } },
        { "legato", Kind::Legato, {} },
        { "remove_overlaps", Kind::RemoveOverlaps, {} },
        { "reverse", Kind::Reverse, {} },
        { "invert", Kind::Invert, {} },
        { "strum", Kind::Strum, { "spacing_beats", "direction" } } };
    return specs;
}

// Runs the operator on the chosen notes as one undo step.
inline bool apply (Session& session, Editor& ed, int track, int clip, const std::vector<int>& idx, const Op& op, juce::String& error)
{
    // Every index is checked before anything changes: an empty list means "all" to the operators, and a list made before the notes changed
    // (another edit between selecting and applying) must be refused whole, not applied in part.
    {
        const juce::ScopedLock sl (session.lock);
        if (idx.empty())
        {
            error = "No notes to change.";
            return false;
        }
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())
            || ! juce::isPositiveAndBelow (clip, (int) session.tracks[(size_t) track]->midiClips.size()))
        {
            error = "The clip is no longer there; describe_midi lists the clips.";
            return false;
        }
        const int count = (int) session.tracks[(size_t) track]->midiClips[(size_t) clip].notes.size();
        for (int i : idx)
            if (! juce::isPositiveAndBelow (i, count))
            {
                error = "The notes changed since they were selected (note " + juce::String (i) + " of " + juce::String (count) + "); select again with describe_midi.";
                return false;
            }
    }
    switch (op.kind)
    {
        case Kind::Quantize:       return ed.quantizeMidiNotes (track, clip, idx, op.grid, op.strength, op.swing, error);
        case Kind::Transpose:      return ed.transposeMidiNotes (track, clip, idx, op.semitones, error);
        case Kind::Legato:         return ed.legatoMidiNotes (track, clip, idx, error);
        case Kind::RemoveOverlaps: return ed.removeOverlapsMidiNotes (track, clip, idx, error);
        case Kind::Humanize:       return ed.humanizeMidiNotes (track, clip, idx, op.timingBeats, op.velocityRange, error);
        case Kind::Move:           return ed.moveMidiNotes (track, clip, idx, op.deltaBeats, op.deltaPitch, error);
        case Kind::Resize:         return ed.resizeMidiNotes (track, clip, idx, op.deltaBeats, error);
        case Kind::Reverse:        return ed.reverseMidiNotes (track, clip, idx, error);
        case Kind::Invert:         return ed.invertMidiNotes (track, clip, idx, error);
        case Kind::Strum:          return ed.strumMidiNotes (track, clip, idx, op.spacingBeats, op.strumDown, error);
        case Kind::Velocity:
        {
            std::vector<int> now;
            {
                const juce::ScopedLock sl (session.lock);
                const auto& notes = session.tracks[(size_t) track]->midiClips[(size_t) clip].notes;
                for (int i : idx)
                    now.push_back (notes[(size_t) i].velocity);
            }
            Editor::Gesture g (ed, "MIDI note velocity");
            for (size_t k = 0; k < idx.size(); ++k)
            {
                const int v = op.velocitySet > 0 ? op.velocitySet
                                                 : op.scaleVelocity ? (int) std::lround ((double) now[k] * op.velocityScale)
                                                                    : now[k] + op.velocityAdd;
                if (! ed.setMidiNoteVelocity (track, clip, idx[k], v, error))
                    return false;
            }
            return true;
        }
    }
    return false;
}

// The notes that differ, by index; when the operator added or removed notes the indices are not comparable, and only the counts are said.
inline juce::var changesVar (const std::vector<MidiNote>& before, const std::vector<MidiNote>& after, int cap, int& changedOut)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("note_count_before", (int) before.size());
    o->setProperty ("note_count_after", (int) after.size());
    changedOut = 0;
    if (before.size() != after.size())
    {
        o->setProperty ("reindexed", true);
        o->setProperty ("changes", juce::var (juce::Array<juce::var>()));
        return juce::var (o);
    }
    o->setProperty ("reindexed", false);
    juce::Array<juce::var> list;
    for (size_t i = 0; i < before.size(); ++i)
    {
        const auto& a = before[i];
        const auto& b = after[i];
        const bool same = std::abs (a.startBeat - b.startBeat) < 1.0e-9 && std::abs (a.durationBeats - b.durationBeats) < 1.0e-9
                          && a.pitch == b.pitch && a.velocity == b.velocity && a.channel == b.channel;
        if (same) continue;
        ++changedOut;
        if ((int) list.size() < cap)
        {
            auto* c = new juce::DynamicObject();
            c->setProperty ("index", (int) i);
            c->setProperty ("before", noteVar (a));
            c->setProperty ("after", noteVar (b));
            list.add (juce::var (c));
        }
    }
    o->setProperty ("changes", juce::var (list));
    o->setProperty ("truncated", changedOut > cap);
    return juce::var (o);
}
} // namespace olympus::miditools
