// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>
#include <map>

// [129] Editor::splitMidiClip: the halves keep every start and end, a note over the cut is struck again in the right half, and the pedal and
// bend in force at the cut are stated there; the identity, one undo step, a beat lock and the refusals.
inline void midiSplitChecks()
{
    using olympus::Editor;
    using olympus::MidiClip;
    using olympus::MidiController;
    using olympus::MidiNote;
    using olympus::Session;
    std::printf ("[129] splitMidiClip: a note over the cut goes on in the right half, the pedal and bend at the cut are stated there, one undo step, a beat lock, refusals\n");
    juce::String err;
    const auto sameNotes = [] (const std::vector<MidiNote>& a, const std::vector<MidiNote>& b)
    {
        bool ok = a.size() == b.size();
        for (size_t i = 0; ok && i < a.size(); ++i)
            ok = std::abs (a[i].startBeat - b[i].startBeat) < 1.0e-9 && std::abs (a[i].durationBeats - b[i].durationBeats) < 1.0e-9
                 && a[i].pitch == b[i].pitch && a[i].velocity == b[i].velocity && a[i].channel == b[i].channel;
        return ok;
    };
    const auto sameControllers = [] (const std::vector<MidiController>& a, const std::vector<MidiController>& b)
    {
        bool ok = a.size() == b.size();
        for (size_t i = 0; ok && i < a.size(); ++i)
            ok = std::abs (a[i].beat - b[i].beat) < 1.0e-9 && a[i].kind == b[i].kind && a[i].number == b[i].number && a[i].value == b[i].value && a[i].channel == b[i].channel;
        return ok;
    };
    constexpr auto cc = MidiController::Kind::Cc;
    constexpr auto bend = MidiController::Kind::Bend;

    Session s;
    Editor ed (s);
    test::check (s.adoptRate (48000.0, err) && s.addMidiTrack ("Keys") == 0 && ed.addMidiClip (0, 24000, 96000, "Riff", err).valid(), "(a clip of 4 beats at beat 1, 120 bpm)");
    const std::vector<MidiNote> notes { { 0.0, 1.0, 60, 100, 1 }, { 1.5, 1.0, 64, 90, 2 }, { 2.0, 1.0, 67, 80, 1 }, { 3.0, 0.5, 72, 70, 1 }, { 0.5, 3.5, 48, 60, 1 } };
    const std::vector<MidiController> controllers { { 0.5, cc, 64, 127, 1 }, { 1.0, bend, 0, 500, 1 }, { 1.0, cc, 1, 40, 1 }, { 1.5, bend, 0, 2000, 1 }, { 2.0, cc, 7, 80, 1 }, { 3.0, cc, 64, 0, 1 } };
    int first = 0, added = 0;
    test::check (ed.addMidiNotes (0, 0, notes, first, err) && ed.addMidiControllers (0, 0, controllers, false, added, err) && ed.setMidiClipMute (0, 0, true, err), "(notes, controllers, muted)");
    auto& clips = s.tracks[0]->midiClips;
    const auto identity = clips[0].identity;
    const int depth = ed.undoDepthForTest();

    const auto right = ed.splitMidiClip (0, 0, 72000, err);
    test::check (right.track == 0 && right.clip == 1 && clips.size() == 2 && clips[0].start == 24000 && clips[0].length == 48000 && clips[1].start == 72000 && clips[1].length == 48000,
                 "a split at beat 3 gives two clips of 2 beats that meet there: " + err.toStdString());
    if (clips.size() != 2) return;
    test::check (clips[0].identity == identity && ! (clips[1].identity == identity), "the left half is the clip it was, the right one another");
    test::check (clips[1].name == "Riff" && clips[0].name == "Riff" && clips[0].mute && clips[1].mute && ! clips[1].beatLocked, "both keep the name and the mute");
    test::check (sameNotes (clips[0].notes, { { 0.0, 1.0, 60, 100, 1 }, { 1.5, 0.5, 64, 90, 2 }, { 0.5, 1.5, 48, 60, 1 } }), "the notes that start before the cut stay, the two over it end there");
    test::check (sameNotes (clips[1].notes, { { 0.0, 0.5, 64, 90, 2 }, { 0.0, 1.0, 67, 80, 1 }, { 1.0, 0.5, 72, 70, 1 }, { 0.0, 2.0, 48, 60, 1 } }),
                 "they go on from the right half's start for the 0.5 and 2 beats that were left, a note on the cut is the right half's");
    test::check (sameControllers (clips[0].controllers, { controllers[0], controllers[1], controllers[2], controllers[3] }), "the controllers before the cut stay");
    test::check (sameControllers (clips[1].controllers, { { 0.0, cc, 64, 127, 1 }, { 0.0, bend, 0, 2000, 1 }, { 0.0, cc, 1, 40, 1 }, { 0.0, cc, 7, 80, 1 }, { 1.0, cc, 64, 0, 1 } }),
                 "the right half starts with the held pedal, the last bend and the wheel, then has its own");
    test::check (ed.undoDepthForTest() == depth + 1 && ed.undoLabel() == "Split MIDI clip" && ed.undo() && clips.size() == 1 && clips[0].length == 96000 && clips[0].identity == identity
                     && sameNotes (clips[0].notes, notes) && sameControllers (clips[0].controllers, controllers),
                 "one undo gives back the clip, its notes and controllers");
    test::check (ed.redo() && clips.size() == 2 && clips[1].notes.size() == 4, "redo splits it again");
    ed.undo();

    // a pedal that is up and a wheel at rest are not stated; one set on the cut itself is there once
    test::check (ed.setMidiControllers (0, 0, { { 0.0, cc, 64, 127, 1 }, { 0.0, bend, 0, 900, 1 }, { 0.0, cc, 64, 127, 2 }, { 1.0, cc, 64, 0, 1 }, { 1.0, bend, 0, 0, 1 }, { 2.0, cc, 64, 0, 2 } }, "Set", err)
                     && ed.splitMidiClip (0, 0, 72000, err).valid() && sameControllers (clips[1].controllers, { { 0.0, cc, 64, 0, 2 } }),
                 "a pedal up and a bend at rest are not stated, and a pedal lifted on the cut is only lifted");
    ed.undo();

    // refusals
    const auto refused = [&] (int track, int clip, juce::int64 at, const char* why)
    {
        err.clear();
        const int before = ed.undoDepthForTest();
        test::check (! ed.splitMidiClip (track, clip, at, err).valid() && err.contains (why) && clips.size() == 1 && ed.undoDepthForTest() == before, "refused: " + err.toStdString());
    };
    refused (0, 0, 24000, "inside the clip");
    refused (0, 0, 120000, "inside the clip");
    refused (0, 3, 72000, "No MIDI clip 3");
    s.tracks[0]->frozen = true;
    refused (0, 0, 72000, "frozen");
    s.tracks[0]->frozen = false;

    // a beat-locked clip: the right half lands on its own tick, and the halves meet there
    test::check (ed.setMidiClipLock (0, 0, true, err) && ed.splitMidiClip (0, 0, 60007, err).valid() && clips[1].beatLocked && clips[1].start == s.lockedSample (clips[1].beatTicks)
                     && clips[0].beatLocked && clips[0].end() == clips[1].start && clips[1].end() == 120000,
                 "a beat-locked clip's halves are both locked and meet on the right one's tick");
    ed.undo();

    // At a tempo whose beats are no whole samples: what sounds at every sample, and every controller's sample, as before the split.
    {
        Session t;
        Editor et (t);
        t.adoptRate (44100.0, err);
        t.addMidiTrack ("Odd");
        et.setTempo (0.0, 97.3, err);
        et.addMidiClip (0, 12347, 200000, "Odd", err);
        std::vector<MidiNote> many;
        for (int i = 0; i < 28; ++i) many.push_back ({ i * 0.25, 0.25 + (i % 5) * 0.3, 40 + i, 100, 1 });
        et.addMidiNotes (0, 0, many, first, err);
        std::vector<MidiController> wheel;
        for (int i = 0; i < 14; ++i) wheel.push_back ({ i * 0.5, bend, 0, 100 + i, 1 });
        et.addMidiControllers (0, 0, wheel, false, added, err);
        struct Heard { std::map<int, std::pair<int, int>> spans; std::map<int, int> bends; bool operator== (const Heard&) const = default; };
        const auto play = [&]
        {
            Heard h;
            juce::MidiBuffer out;
            Session::collectMidiEvents (t.tracks[0]->midiClips, t.tempo, 0, 300000, out);
            std::map<int, int> open;
            std::vector<std::pair<int, int>> ends; // (pitch, sample)
            for (const auto meta : out)
            {
                const auto m = meta.getMessage();
                const int pitch = m.isNoteOnOrOff() ? m.getNoteNumber() : 0;
                if (m.isPitchWheel()) h.bends[meta.samplePosition] = m.getPitchWheelValue();
                else if (m.isNoteOff()) h.spans[pitch].second = meta.samplePosition;
                else if (m.isNoteOn() && h.spans.count (pitch) == 0) h.spans[pitch] = { meta.samplePosition, 0 };
                else if (m.isNoteOn() && h.spans[pitch].second != meta.samplePosition) h.spans[pitch] = { -1, -1 }; // a gap between the halves
            }
            return h;
        };
        const auto whole = play();
        bool same = whole.spans.size() > 20 && whole.bends.size() > 10;
        int cuts = 0;
        for (const double beat : { 0.5, 1.0, 2.5, 3.0, 3.1, 4.75, 5.5 })
        {
            const double at = t.tempo.beatsToSamples (t.tempo.samplesToBeats (12347.0) + beat);
            for (const auto cut : { (juce::int64) std::floor (at), (juce::int64) std::llround (at), (juce::int64) std::ceil (at) })
            {
                if (! et.splitMidiClip (0, 0, cut, err).valid()) continue;
                ++cuts;
                auto now = play();
                // the bend stated at the cut is no other sound: it is the one in force
                if (whole.bends.count ((int) cut) == 0 && now.bends.count ((int) cut) != 0)
                {
                    same = same && now.bends[(int) cut] == std::prev (whole.bends.lower_bound ((int) cut))->second;
                    now.bends.erase ((int) cut);
                }
                same = same && now == whole;
                et.undo();
            }
        }
        test::check (same && cuts == 21, test::fmt ("at 97.3 bpm and 44.1 kHz %d cuts on and beside a note's sample leave every note's first and last sample and every bend where they were", cuts));
    }

    // split while it plays: the note over the cut stays held, with its pedal and bend, and ends where it ended; a start at the cut has the pedal and bend too
    {
        Session t;
        insertcheck::prepare (t);
        Editor et (t);
        const int k = et.addMidiTrack ("Live");
        et.addMidiClip (k, 0, 48000, "Live", err);
        et.addMidiNote (k, 0, 0.0, 1.5, 60, 100, err);
        et.addMidiControllers (k, 0, { { 0.0, cc, 64, 127, 1 }, { 0.0, bend, 0, 3000, 1 } }, false, added, err);
        et.setTrackInstrument (k, "Test Note", err);
        auto* plugin = dynamic_cast<insertcheck::NotePlugin*> (t.tracks[(size_t) k]->instrument->instance.get());
        juce::AudioBuffer<float> block (2, 512);
        juce::int64 pos = 0;
        const auto until = [&] (juce::int64 end) { for (; pos < end; pos += 512) { block.clear(); t.processBlock (block, pos); } };
        until (12000);
        const bool split = et.splitMidiClip (k, 0, 24000, err).valid();
        until (13000);
        const int soon = plugin->held;
        until (30000);
        test::check (split && soon == 1 && plugin->held == 1 && plugin->pedal == 127 && plugin->bend == 3000, test::fmt ("split while it plays, the note over the cut is held once before and after it (%d, %d)", soon, plugin->held));
        until (40000);
        test::check (plugin->held == 0, "and ends at beat 1.5");
        plugin->pedal = 0;
        plugin->bend = 0;
        pos = 24000;
        t.requestDelayClear (true);
        until (26000);
        test::check (plugin->held == 1 && plugin->pedal == 127 && plugin->bend == 3000, "a start at the cut hears the note, the pedal and the bend");
    }
}
