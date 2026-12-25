// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [133] Channel pressure, key pressure and program changes in a MIDI clip: from the server, in the project (version 16, only when one is there),
// played, through a MIDI file, kept by a take, and let go when the clip that held a pressure stops playing.
inline void controllerKindChecks()
{
    using olympus::Editor;
    using olympus::MidiController;
    using olympus::Session;
    using Kind = MidiController::Kind;
    std::printf ("[133] Pressure, key pressure and program changes: add_controllers and describe_midi, version 16, playback, the MIDI file, a take, a split, a pressure let go\n");
    juce::String err;
    const auto root = tempFolder().getChildFile ("controller-kinds");
    root.deleteRecursively();
    root.createDirectory();
    const auto same = [] (const MidiController& c, Kind k, int number, int value, int channel) { return c.kind == k && c.number == number && c.value == value && c.channel == channel; };

    Session s;
    Editor ed (s);
    const int t = s.addMidiTrack ("Keys");
    ed.addMidiClip (t, 0, 96000, "A", err);
    olympus::McpServer server (s);

    // 1. the server writes and reads them
    const auto r = toolCall (server, "add_controllers", "{\"track\":0,\"clip\":0,\"controllers\":[{\"beats\":0,\"program\":4},{\"beats\":1,\"pressure\":90,\"channel\":3},{\"beats\":2,\"pressure\":70,\"key\":\"C4\"}]}");
    const auto all = [&] (const std::vector<MidiController>& c) { return c.size() == 3 && same (c[0], Kind::Program, 0, 4, 1) && same (c[1], Kind::Pressure, 0, 90, 3) && same (c[2], Kind::KeyPressure, 60, 70, 1); };
    test::check (! (bool) r["isError"] && all (s.tracks[0]->midiClips[0].controllers), "add_controllers adds a program change, a channel's pressure and a key's");
    const auto listed = toolJson (toolCall (server, "describe_midi", "{\"track\":0,\"clip\":0}"))["clips"][0]["controllers"];
    test::check ((int) listed[0]["program"] == 4 && (int) listed[1]["pressure"] == 90 && ! listed[1].hasProperty ("key") && (int) listed[2]["key"] == 60 && ! listed[2].hasProperty ("cc"), "describe_midi names each kind");
    int refused = 0;
    for (const char* bad : { "{\"beats\":0,\"pressure\":128}", "{\"beats\":0,\"program\":-1}", "{\"beats\":0,\"pressure\":1,\"key\":\"H9\"}", "{\"beats\":0,\"pressure\":1,\"bend\":1}", "{\"beats\":0,\"bend\":1,\"key\":60}" })
        refused += (bool) toolCall (server, "add_controllers", juce::String ("{\"track\":0,\"clip\":0,\"controllers\":[") + bad + "]}")["isError"] ? 1 : 0;
    test::check (refused == 5 && s.tracks[0]->midiClips[0].controllers.size() == 3, test::fmt ("%d of 5 bad ones refused, nothing added", refused));

    // 2. the project file
    {
        const auto path = root.getChildFile ("k.olympus");
        Session u;
        test::check (s.save (path, err) && u.load (path, err) && all (u.tracks[0]->midiClips[0].controllers) && juce::parseXML (path)->getIntAttribute ("version") == 16, "they save as version 16 and load back: " + err);
        Session old;
        Editor oldEd (old);
        oldEd.addMidiClip (old.addMidiTrack ("K"), 0, 96000, "A", err);
        int added = 0;
        oldEd.addMidiControllers (0, 0, { { 0.0, Kind::Cc, 64, 127, 1 }, { 1.0, Kind::Bend, 0, 5, 1 } }, false, added, err);
        test::check (old.toXml (juce::File())->getIntAttribute ("version") == 14, "a clip with control changes and bends alone is version 14, as before");
    }

    // 3. played as the messages they are, and through a MIDI file
    {
        juce::MidiBuffer buf;
        Session::collectMidiEvents (s.tracks[0]->midiClips, s.tempo, 0, 96000, buf);
        int program = -1, pressure = -1, key = -1;
        for (const auto m : buf)
        {
            const auto msg = m.getMessage();
            if (msg.isProgramChange()) program = msg.getProgramChangeNumber();
            if (msg.isChannelPressure() && msg.getChannel() == 3) pressure = msg.getChannelPressureValue();
            if (msg.isAftertouch() && msg.getNoteNumber() == 60) key = msg.getAfterTouchValue();
        }
        test::check (buf.getNumEvents() == 3 && program == 4 && pressure == 90 && key == 70, "they play as a program change, channel pressure and key pressure");
        int first = 0;
        ed.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 } }, first, err);
        const auto mid = root.getChildFile ("k.mid");
        std::vector<olympus::ImportedMidiTrack> back;
        olympus::MidiTimeInfo time;
        test::check (ed.exportMidi (mid, 0, 0, err) && olympus::readMidiFile (mid, back, time, err) && back.size() == 1 && all (back[0].controllers), "a MIDI file carries all three: " + err);
    }

    // 4. a take keeps them, and what else a keyboard sends but the channel mode messages
    {
        Session live;
        live.midiRecorder.start();
        juce::MidiBuffer in;
        in.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        in.addEvent (juce::MidiMessage::channelPressureChange (1, 55), 10);
        in.addEvent (juce::MidiMessage::aftertouchChange (1, 60, 66), 20);
        in.addEvent (juce::MidiMessage::controllerEvent (1, 1, 77), 30);
        in.addEvent (juce::MidiMessage::programChange (1, 9), 40);
        in.addEvent (juce::MidiMessage::controllerEvent (1, 123, 0), 50);
        in.addEvent (juce::MidiMessage::noteOff (1, 60), 60);
        live.captureMidiInput (in, 24000);
        live.midiRecorder.stop();
        std::vector<olympus::MidiRecorder::Event> events;
        live.midiRecorder.drainAll (events);
        const auto take = olympus::buildRecordedMidi (events, 48000, 0, live.tempo);
        test::check (take.notes.size() == 1 && take.controllers.size() == 4 && same (take.controllers[0], Kind::Pressure, 0, 55, 1) && same (take.controllers[1], Kind::KeyPressure, 60, 66, 1)
                         && same (take.controllers[2], Kind::Cc, 1, 77, 1) && same (take.controllers[3], Kind::Program, 0, 9, 1),
                     "a take keeps both pressures, the mod wheel and the program change, and leaves all-notes-off out");
    }

    // 4b. pressure without end cannot push a note out of the take
    {
        auto rec = std::make_unique<olympus::MidiRecorder>();
        rec->start();
        for (int i = 0; i < olympus::MidiRecorder::kCapacity; ++i) rec->push (i, juce::MidiMessage::channelPressureChange (1, i & 127));
        const int lost = (int) rec->lostEvents();
        rec->push (1, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
        rec->push (2, juce::MidiMessage::controllerEvent (1, 64, 127));
        test::check (lost > 0 && (int) rec->lostEvents() == lost, "with the take full of pressure, a note and the pedal still go in");
        rec->stop();
    }

    // 4c. a block finds its own controllers in a long clip (the same as one pass over all of it), and a file's are put in order
    {
        Session dense;
        Editor de (dense);
        const int track = dense.addMidiTrack ("D");
        de.addMidiClip (track, 1234, 480000, "D", err);
        std::vector<MidiController> many;
        for (int i = 0; i < 4000; ++i) many.push_back ({ i * 0.004, i % 3 == 0 ? Kind::Pressure : Kind::Cc, i % 3 == 0 ? 0 : 64 + i % 2, i % 128, 1 + i % 16 });
        int added = 0;
        de.addMidiControllers (track, 0, many, false, added, err);
        juce::MidiBuffer whole;
        Session::collectMidiEvents (dense.tracks[0]->midiClips, dense.tempo, 0, 490000, whole);
        std::vector<std::pair<int, juce::String>> all1, parts;
        const auto text = [] (const juce::MidiMessageMetadata& m) { return juce::String::toHexString (m.data, m.numBytes); };
        for (const auto m : whole) all1.push_back ({ m.samplePosition, text (m) });
        for (int from = 0; from < 490000; from += 511)
        {
            juce::MidiBuffer block;
            Session::collectMidiEvents (dense.tracks[0]->midiClips, dense.tempo, from, juce::jmin (511, 490000 - from), block);
            for (const auto m : block) parts.push_back ({ from + m.samplePosition, text (m) });
        }
        test::check (all1.size() == 4000 && all1 == parts, test::fmt ("4000 controllers in blocks of 511 are the same events (%zu)", parts.size()));
        const auto path = root.getChildFile ("shuffled.olympus");
        std::reverse (dense.tracks[0]->midiClips[0].controllers.begin(), dense.tracks[0]->midiClips[0].controllers.end());
        Session u;
        dense.save (path, err);
        u.load (path, err);
        const auto& read = u.tracks[0]->midiClips[0].controllers;
        test::check (read.size() == 4000 && std::is_sorted (read.begin(), read.end(), [] (const MidiController& a, const MidiController& b) { return a.beat < b.beat; }), "a project file that holds them out of order is read in order");
    }

    // 4d. a transposed note takes its key pressure along, and no other key's
    {
        Session v;
        Editor ve (v);
        ve.addMidiClip (v.addMidiTrack ("V"), 0, 192000, "V", err);
        int first = 0, added = 0;
        ve.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 }, { 1.0, 1.0, 62, 100, 1 } }, first, err);
        ve.addMidiControllers (0, 0, { { 0.5, Kind::KeyPressure, 60, 50, 1 }, { 0.6, Kind::KeyPressure, 60, 50, 2 }, { 1.5, Kind::KeyPressure, 62, 50, 1 }, { 2.5, Kind::KeyPressure, 60, 50, 1 } }, false, added, err);
        const auto keys = [&v] { juce::String k; for (const auto& c : v.tracks[0]->midiClips[0].controllers) k << c.number << " "; return k; };
        ve.transposeMidiNotes (0, 0, {}, 2, err);
        test::check (keys() == "62 60 64 60 ", "up two: each note's own pressure moves once (" + keys() + ")");
        ve.moveMidiNotes (0, 0, { 0 }, 0.0, 3, err);
        test::check (keys() == "65 60 64 60 " && ve.undo() && ve.undo() && keys() == "60 60 62 60 ", "a dragged note's too, and undo puts them back");
    }

    // 5. a cut keeps what is in force, and a clip that goes while it holds a pressure lets it go
    {
        test::check (ed.splitMidiClip (0, 0, (juce::int64) std::llround (s.tempo.beatsToSamples (1.5)), err).valid() && s.tracks[0]->midiClips.size() == 2, "the clip splits: " + err);
        const auto& right = s.tracks[0]->midiClips[1].controllers;
        int program = 0, pressure = 0;
        for (const auto& c : right)
        {
            program += c.kind == Kind::Program && c.value == 4 && c.beat < 1.0e-6 ? 1 : 0;
            pressure += c.kind == Kind::Pressure && c.value == 90 && c.channel == 3 && c.beat < 1.0e-6 ? 1 : 0;
        }
        test::check (program == 1 && pressure == 1, "the right part starts with the program and the pressure in force at the cut");
        const auto held = Session::heldControllers (s.tracks[0]->midiClips, s.tempo, 60000);
        juce::MidiBuffer out;
        Session::restateControllers ({}, s.tempo, 60000, (juce::uint16) (1u << 2), {}, out);
        bool letGo = false;
        for (const auto m : out) letGo = letGo || (m.getMessage().isChannelPressure() && m.getMessage().getChannel() == 3 && m.getMessage().getChannelPressureValue() == 0);
        test::check (held.pressure[2] == 90 && letGo, "a held pressure is known, and with its clip gone it is set to 0");
    }
}
