// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [116] Controllers in a MIDI clip (P7): add_controllers puts control changes and pitch bends in a clip as one undo step; they are saved
// (version 14, and a project with none stays as before), played in the block where they fall, written to and read from a MIDI file, and
// every refusal changes nothing.
inline void controllerChecks()
{
    using olympus::Editor;
    using olympus::MidiController;
    using olympus::Session;
    std::printf ("[116] add_controllers: one undo step, the project file (version 14), playback in its block, the MIDI file round trip, refusals that change nothing; 105 tools\n");
    juce::String err;
    const auto root = tempFolder().getChildFile ("controllers");
    root.deleteRecursively();
    root.createDirectory();

    Session s;
    Editor ed (s);
    const int t = s.addMidiTrack ("Keys");
    ed.addMidiClip (t, 0, 96000, "A", err);
    olympus::McpServer server (s);

    // 1. add: sorted by beat, the answer, one undo step
    {
        const auto r = toolCall (server, "add_controllers", "{\"track\":0,\"clip\":0,\"controllers\":[{\"beats\":2,\"cc\":64,\"value\":0},{\"beats\":0,\"cc\":64,\"value\":127},{\"beats\":1,\"bend\":-2048,\"channel\":2}]}");
        const auto& cs = s.tracks[0]->midiClips[0].controllers;
        test::check (! (bool) r["isError"] && (int) toolJson (r)["added"] == 3 && cs.size() == 3 && cs[0].beat == 0.0 && cs[0].number == 64 && cs[0].value == 127
                         && cs[1].kind == MidiController::Kind::Bend && cs[1].value == -2048 && cs[1].channel == 2 && cs[2].value == 0,
                     "three controllers are added, sorted by beat, a bend keeps its channel");
        const auto d = toolJson (toolCall (server, "describe_midi", "{\"track\":0,\"clip\":0}"));
        test::check ((int) d["clips"][0]["controller_count"] == 3 || (int) d["controller_count"] == 3, "describe_midi counts them");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && s.tracks[0]->midiClips[0].controllers.empty(), "one undo takes all three out");
        toolCall (server, "redo", "{}");
        test::check (s.tracks[0]->midiClips[0].controllers.size() == 3, "redo puts them back");
    }

    // 2. the file: version 14 and back; a project with none stays at version 4
    {
        const auto xml = s.toXml (juce::File());
        test::check (xml != nullptr && xml->getIntAttribute ("version") == 14 && xml->toString().contains ("<Controller"), "a project with controllers is version 14");
        Session u;
        juce::String lerr;
        const auto path = root.getChildFile ("c.olympus");
        test::check (s.save (path, lerr) && u.load (path, lerr) && u.tracks.size() == 1 && u.tracks[0]->midiClips[0].controllers.size() == 3
                         && u.tracks[0]->midiClips[0].controllers[1].value == -2048 && u.tracks[0]->midiClips[0].controllers[1].channel == 2,
                     "it saves and loads back with the bend's value and channel: " + lerr);
        Session plain;
        plain.addMidiTrack ("P");
        test::check (plain.toXml (juce::File())->getIntAttribute ("version") == 4, "a project with no controller is written as before");
    }

    // 3. playback: the events fall in the block that holds them, with the notes
    {
        juce::MidiBuffer buf;
        const auto& map = s.tempo;
        const juce::int64 at1 = (juce::int64) std::llround (map.beatsToSamples (1.0));
        olympus::Session::collectMidiEvents (s.tracks[0]->midiClips, map, at1 - 10, 20, buf);
        int bends = 0, ccs = 0;
        for (const auto m : buf)
        {
            bends += m.getMessage().isPitchWheel() ? 1 : 0;
            ccs += m.getMessage().isController() ? 1 : 0;
        }
        test::check (bends == 1 && ccs == 0 && buf.getFirstEventTime() == 10, "the bend at beat 1 is in the block around it, 10 samples in");
        juce::MidiBuffer none;
        olympus::Session::collectMidiEvents (s.tracks[0]->midiClips, map, at1 + 100, 20, none);
        test::check (none.getNumEvents() == 0, "a block with none of them has none");
    }

    // 4. the MIDI file: controllers go out and come back
    {
        int firstNote = 0;
        ed.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 } }, firstNote, err);
        const auto mid = root.getChildFile ("c.mid");
        test::check (ed.exportMidi (mid, 0, 0, err), "the clip exports: " + err);
        std::vector<olympus::ImportedMidiTrack> back;
        olympus::MidiTimeInfo time;
        test::check (olympus::readMidiFile (mid, back, time, err) && back.size() == 1 && back[0].controllers.size() == 3 && back[0].controllers[1].value == -2048
                         && back[0].controllers[0].number == 64,
                     "the file reads back with the three controllers");
    }

    // 5. refusals change nothing
    {
        const auto before = s.tracks[0]->midiClips[0].controllers.size();
        const auto refuse = [&] (const char* args, const char* why)
        {
            const auto r = toolCall (server, "add_controllers", juce::String ("{\"track\":0,\"clip\":0,") + args + "}");
            test::check ((bool) r["isError"] && toolText (r).contains (why) && s.tracks[0]->midiClips[0].controllers.size() == before, juce::String ("refused: ") + why);
        };
        refuse ("\"controllers\":[]", "at least one");
        refuse ("\"controllers\":[{\"beats\":0,\"cc\":200,\"value\":1}]", "'cc'");
        refuse ("\"controllers\":[{\"beats\":0,\"cc\":1,\"value\":128}]", "'value'");
        refuse ("\"controllers\":[{\"beats\":0,\"bend\":9000}]", "'bend'");
        refuse ("\"controllers\":[{\"beats\":0,\"cc\":1,\"value\":1,\"bend\":1}]", "not both");
        refuse ("\"controllers\":[{\"beats\":-1,\"cc\":1,\"value\":1}]", "'beats'");
        refuse ("\"controllers\":[{\"beats\":0,\"cc\":1,\"value\":1,\"channel\":17}]", "'channel'");
        const auto r = toolCall (server, "add_controllers", "{\"track\":0,\"clip\":9,\"controllers\":[{\"beats\":0,\"cc\":1,\"value\":1}]}");
        test::check ((bool) r["isError"], "a clip that is not there is refused");
        // clear replaces
        const auto c = toolCall (server, "add_controllers", "{\"track\":0,\"clip\":0,\"clear\":true,\"controllers\":[{\"beats\":0,\"cc\":1,\"value\":10}]}");
        test::check (! (bool) c["isError"] && s.tracks[0]->midiClips[0].controllers.size() == 1, "clear replaces the clip's controllers");
    }
}
