// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [121] The piano roll's controller lane edits a clip's controller events through Editor::setMidiControllers: a set replaces the list and keeps
// it sorted by beat, one call is one undo step, a Gesture of several calls is one step (a drag), and a refused or unchanged list changes nothing.
inline void controllerEditChecks()
{
    using olympus::Editor;
    using olympus::MidiController;
    using olympus::Session;
    std::printf ("[121] setMidiControllers (the controller lane's edits): replace, sorted by beat, one undo step, a gesture of several sets is one step, refusals and unchanged lists change nothing\n");
    juce::String err;
    const auto cc = [] (double beat, int value, int number = 64)
    {
        MidiController c;
        c.beat = beat;
        c.kind = MidiController::Kind::Cc;
        c.number = number;
        c.value = value;
        c.channel = 1;
        return c;
    };
    const auto bend = [] (double beat, int value)
    {
        MidiController c;
        c.beat = beat;
        c.kind = MidiController::Kind::Bend;
        c.value = value;
        c.channel = 1;
        return c;
    };
    const auto same = [] (const std::vector<MidiController>& a, const std::vector<MidiController>& b)
    {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::abs (a[i].beat - b[i].beat) > 1.0e-9 || a[i].kind != b[i].kind || a[i].number != b[i].number || a[i].value != b[i].value || a[i].channel != b[i].channel)
                return false;
        return true;
    };

    Session s;
    Editor ed (s);
    const int t = s.addMidiTrack ("Keys");
    ed.addMidiClip (t, 0, 96000, "A", err);
    const auto now = [&] () { return s.tracks[0]->midiClips[0].controllers; };
    int added = 0;
    test::check (ed.addMidiControllers (0, 0, { cc (0.0, 10), cc (1.0, 20) }, false, added, err) && added == 2 && now().size() == 2,
                 "two sustain points to start from: " + err.toStdString());

    // 1. a set replaces the list, sorted by beat
    {
        const bool ok = ed.setMidiControllers (0, 0, { cc (3.0, 127), cc (2.0, 5, 7) }, "Edit MIDI controllers", err);
        const auto& c = now();
        test::check (ok && c.size() == 2 && c[0].beat == 2.0 && c[0].number == 7 && c[0].value == 5 && c[1].beat == 3.0 && c[1].value == 127,
                     "a set replaces the two points with the new two, sorted by beat (the earlier ones are gone)");
    }

    // 2. one undo step takes the set back, redo puts it again
    {
        test::check (ed.undoLabel() == "Edit MIDI controllers", "the set is named in the undo history");
        const bool undone = ed.undo();
        test::check (undone && same (now(), { cc (0.0, 10), cc (1.0, 20) }), "one undo gives back the list before the set");
        const bool redone = ed.redo();
        test::check (redone && same (now(), { cc (2.0, 5, 7), cc (3.0, 127) }), "one redo puts the set's list back");
    }

    // 3. refusals change nothing
    {
        const auto before = now();
        const auto label = ed.undoLabel();
        const auto refuses = [&] (const std::vector<MidiController>& list, int track, int clip, const char* needle)
        {
            juce::String e;
            const bool ok = ed.setMidiControllers (track, clip, list, "Edit MIDI controllers", e);
            test::check (! ok && e.contains (needle) && same (now(), before) && ed.undoLabel() == label,
                         juce::String ("refused, nothing changed: ") + e.toStdString());
        };
        refuses ({ cc (-1.0, 10) }, 0, 0, "beat");
        refuses ({ cc (0.0, 128) }, 0, 0, "0-127");
        refuses ({ cc (0.0, 10, 128) }, 0, 0, "0-127");
        refuses ({ bend (0.0, 8192) }, 0, 0, "-8192 to 8191");
        refuses ({ cc (0.0, 10) }, 0, 9, "No MIDI clip 9");
        refuses ({ cc (0.0, 10) }, 7, 0, "No track 7");
        {
            auto bad = cc (0.0, 10);
            bad.channel = 17;
            refuses ({ bad }, 0, 0, "channel is 1-16");
        }
        {
            // a bend at the limit is kept: -8192 and 8191 are the ends of the range
            const bool ok = ed.setMidiControllers (0, 0, { bend (0.0, -8192), bend (1.0, 8191) }, "Edit MIDI controllers", err);
            test::check (ok && now().size() == 2 && now()[0].value == -8192 && now()[1].value == 8191, "a pitch bend at -8192 and at 8191 is kept");
            ed.undo();
        }
    }

    // 4. the same list again is no step: the redo history survives it
    {
        ed.undo();   // the list before the bend check, so the redo history holds a step
        const auto before = now();
        test::check (! ed.redoLabel().isEmpty(), "an undo leaves a redo step to test with");
        test::check (ed.setMidiControllers (0, 0, before, "Edit MIDI controllers", err) && ! ed.redoLabel().isEmpty() && same (now(), before),
                     "a set with the list it already has changes nothing and keeps the redo history");
        ed.redo();
    }

    // 5. a gesture of several sets is one undo step, and its undo gives back the list from before the gesture
    {
        const auto before = now();
        const auto label = ed.undoLabel();
        {
            Editor::Gesture g (ed, "Move MIDI controller");
            test::check (ed.setMidiControllers (0, 0, { cc (2.0, 60, 7), cc (3.0, 127) }, "Move MIDI controller", err), "the first set of a drag is made inside the gesture");
            test::check (ed.setMidiControllers (0, 0, { cc (2.0, 80, 7), cc (3.0, 127) }, "Move MIDI controller", err), "the second set of the drag");
            test::check (ed.setMidiControllers (0, 0, { cc (2.5, 100, 7), cc (3.0, 127) }, "Move MIDI controller", err), "the third set of the drag");
        }
        test::check (ed.undoLabel() == "Move MIDI controller" && now()[0].beat == 2.5 && now()[0].value == 100,
                     "a drag of three sets is one step, named for the gesture, and the list is the drag's last");
        test::check (ed.undo() && same (now(), before) && ed.undoLabel() == label, "one undo takes the whole drag back to the list before it");
        ed.redo();
        test::check (now()[0].value == 100, "one redo puts the drag's end back");
        ed.undo();
    }

    // 6. the other undo steps are as they were: the adds are one step each too
    {
        const auto before = now();
        int more = 0;
        test::check (ed.addMidiControllers (0, 0, { cc (4.0, 1, 1) }, false, more, err) && now().size() == before.size() + 1, "an add is still one step");
        test::check (ed.undo() && same (now(), before), "its undo gives back the list before the add");
    }
}
