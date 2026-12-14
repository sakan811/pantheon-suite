// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [119] Controllers kept from a recorded take: the sustain pedal (CC 64) and the pitch bends of a MIDI take come into its clip as controllers, at
// the beats the notes are at (shifted by the same latency, placed in the same clip), in arrival order; the pedal still ends the notes as before.
// 120 bpm and 48 kHz, so a beat is 24000 samples and a bar is 96000.
namespace takecontrol
{
inline MidiRecorder::Event evAt (juce::int64 at, int status, int d1, int d2)
{
    MidiRecorder::Event e;
    e.position = at;
    e.bytes[0] = (std::uint8_t) status;
    e.bytes[1] = (std::uint8_t) d1;
    e.bytes[2] = (std::uint8_t) d2;
    e.size = 3;
    return e;
}

// The take of the check: C4 from beat 1 to 2; E4 from beat 1.5, released while the pedal is down (pedal down at 1.25, up at 3.0), so it ends at
// the pedal up; a bend of +4096 at beat 3.5. Channel 1 throughout.
inline std::vector<MidiRecorder::Event> pedalAndBendTake()
{
    return { evAt (24000, 0x90, 60, 100), evAt (30000, 0xB0, 64, 127), evAt (36000, 0x90, 64, 90), evAt (48000, 0x80, 60, 0),
             evAt (60000, 0x80, 64, 0), evAt (72000, 0xB0, 64, 0), evAt (84000, 0xE0, 0, 96) };
}

// A note of the list with this start, length, pitch and velocity (within 1e-4 beat)
inline bool hasNote (const std::vector<MidiNote>& notes, double beat, double dur, int pitch, int velocity)
{
    for (const auto& n : notes)
        if (n.pitch == pitch && n.velocity == velocity && std::abs (n.startBeat - beat) < 1e-4 && std::abs (n.durationBeats - dur) < 1e-4)
            return true;
    return false;
}
}

inline void takeControllerChecks()
{
    using takecontrol::evAt;
    std::printf ("[119] take controllers: CC 64 and pitch bends kept in the MIDI clip at the notes' beats; the notes unchanged; version 14 only with one; latency and the clip's start\n");
    juce::String err;

    // 1. the pedal down and up and a bend: two CC 64 events (127 then 0) and one bend, sorted, at the right beats; the notes are those of the take
    //    without them, and the pedal still ends E4 at the pedal up (1.5 beats long)
    {
        Session s;
        s.adoptRate (48000.0, err);
        const int t = s.addMidiTrack ("Keys");
        const auto events = takecontrol::pedalAndBendTake();
        const auto withCtl = buildRecordedMidi (events, 96000, 0, s.tempo);
        test::check (withCtl.controllers.size() == 3, test::fmt ("the take keeps three controllers (got %zu)", withCtl.controllers.size()));
        test::check (withCtl.notes.size() == 2 && takecontrol::hasNote (withCtl.notes, 1.0, 2.0, 60, 100)
                         && takecontrol::hasNote (withCtl.notes, 1.5, 1.5, 64, 90),
                     "the notes are as before: C4 at beat 1 held by the pedal to its up at 3 (2 beats), E4 at 1.5 for 1.5 beats");

        Editor ed (s);
        {
            Editor::Gesture take (ed, "Record");
            test::check (finishMidiRecording (events, 96000, 0, { t }, s.tempo, ed, err) && err.isEmpty(), "the take becomes its MIDI clip: " + err);
        }
        const auto& clips = s.tracks[(size_t) t]->midiClips;
        test::check (clips.size() == 1, "one MIDI clip on the track");
        if (clips.size() == 1)
        {
            const auto& c = clips[0].controllers;
            test::check (c.size() == 3, "the clip holds the three controllers");
            if (c.size() == 3)
            {
                test::check (c[0].kind == MidiController::Kind::Cc && c[0].number == 64 && c[0].value == 127 && std::abs (c[0].beat - 1.25) < 1e-4
                                 && c[0].channel == 1,
                             test::fmt ("the pedal down: CC 64 value 127 at beat 1.25 (got value %d at %.4f)", c[0].value, c[0].beat));
                test::check (c[1].kind == MidiController::Kind::Cc && c[1].number == 64 && c[1].value == 0 && std::abs (c[1].beat - 3.0) < 1e-4,
                             test::fmt ("the pedal up: CC 64 value 0 at beat 3.0 (got value %d at %.4f)", c[1].value, c[1].beat));
                test::check (c[2].kind == MidiController::Kind::Bend && c[2].value == 4096 && std::abs (c[2].beat - 3.5) < 1e-4 && c[2].channel == 1,
                             test::fmt ("the bend: +4096 at beat 3.5 (got %d at %.4f)", c[2].value, c[2].beat));
                test::check (c[0].beat <= c[1].beat && c[1].beat <= c[2].beat, "the controllers are sorted by beat");
            }
            test::check (clips[0].notes.size() == 2 && takecontrol::hasNote (clips[0].notes, 1.0, 2.0, 60, 100)
                             && takecontrol::hasNote (clips[0].notes, 1.5, 1.5, 64, 90),
                         "the clip's notes are the same as before");
        }
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 14, "a project with a take's controller is version 14");
        test::check (ed.undo() && s.tracks[(size_t) t]->midiClips.empty(), "one undo takes the clip, controllers and notes, out");
    }

    // 2. no pedal and no bend: no controllers and the project stays version 4
    {
        Session s;
        s.adoptRate (48000.0, err);
        const int t = s.addMidiTrack ("Keys");
        const std::vector<MidiRecorder::Event> events { evAt (24000, 0x90, 60, 100), evAt (48000, 0x80, 60, 0) };
        Editor ed (s);
        {
            Editor::Gesture take (ed, "Record");
            test::check (finishMidiRecording (events, 96000, 0, { t }, s.tempo, ed, err) && err.isEmpty(), "a notes-only take is placed: " + err);
        }
        test::check (s.tracks[(size_t) t]->midiClips.size() == 1 && s.tracks[(size_t) t]->midiClips[0].controllers.empty(),
                     "a take with no pedal and no bend has no controllers");
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 4, "and its project is written as version 4");
    }

    // 3. latency: the controllers move earlier by the same samples as the notes (0.2 beat = 4800 samples)
    {
        Session s;
        s.adoptRate (48000.0, err);
        const auto events = takecontrol::pedalAndBendTake();
        const auto r = buildRecordedMidi (events, 96000, 4800, s.tempo);
        test::check (r.notes.size() == 2 && takecontrol::hasNote (r.notes, 0.8, 2.0, 60, 100) && takecontrol::hasNote (r.notes, 1.3, 1.5, 64, 90),
                     "the notes start 0.2 beat earlier (C4 at 0.8 held to the pedal up, 2 beats; E4 at 1.3 for 1.5 beats)");
        test::check (r.controllers.size() == 3 && std::abs (r.controllers[0].beat - 1.05) < 1e-4 && std::abs (r.controllers[1].beat - 2.8) < 1e-4
                         && std::abs (r.controllers[2].beat - 3.3) < 1e-4,
                     test::fmt ("the controllers move by the same 0.2 beat (got %.4f, %.4f, %.4f)", r.controllers.size() > 2 ? r.controllers[0].beat : -1.0,
                                r.controllers.size() > 2 ? r.controllers[1].beat : -1.0, r.controllers.size() > 2 ? r.controllers[2].beat : -1.0));
    }

    // 4. a controller before the clip's start is dropped: the first note is in bar 2, so the clip starts at beat 4; the pedal down at beat 3.5 is
    //    before it and goes, the pedal down at 4.5 and the bend at 9.25 stay, at 0.5 and 5.25 from the clip's start
    {
        Session s;
        s.adoptRate (48000.0, err);
        const std::vector<MidiRecorder::Event> events { evAt (84000, 0xB0, 64, 127), evAt (216000, 0x90, 60, 100), evAt (228000, 0x80, 60, 0),
                                                       evAt (108000, 0xB0, 64, 0), evAt (222000, 0xE0, 0, 0) };
        const auto r = buildRecordedMidi (events, 288000, 0, s.tempo);
        test::check (r.start == 96000 * 1 && r.notes.size() == 1, test::fmt ("the clip starts at beat 4 (sample %lld)", (long long) r.start));
        test::check (r.controllers.size() == 2 && std::abs (r.controllers[0].beat - 0.5) < 1e-4 && r.controllers[0].value == 0
                         && std::abs (r.controllers[1].beat - 5.25) < 1e-4 && r.controllers[1].value == -8192,
                     "the controller before the clip is dropped; the two after its start keep their beats from the clip's start");
    }

    // 5. a punch range keeps the controllers that fall in it, as it keeps the notes: the take's punch is [0, 2.5 beats)
    {
        Session s;
        s.adoptRate (48000.0, err);
        const std::pair<juce::int64, juce::int64> punch { 0, 60000 };
        const auto r = buildRecordedMidi (takecontrol::pedalAndBendTake(), 96000, 0, s.tempo, &punch);
        test::check (r.controllers.size() == 1 && r.controllers[0].kind == MidiController::Kind::Cc && std::abs (r.controllers[0].beat - 1.25) < 1e-4,
                     "with the punch to beat 2.5, only the pedal down at 1.25 stays (the pedal up at 3.0 and the bend at 3.5 are outside it)");
    }
}
