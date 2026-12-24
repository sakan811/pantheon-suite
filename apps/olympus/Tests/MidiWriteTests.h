// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [114] Writing MIDI from the server (P7): add_notes and step_sequence put notes in a clip as one undo step, pitches by number or name, the
// strum op spreads a chord; every refusal changes nothing.
inline void midiWriteChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[114] add_notes, step_sequence and the strum op: pitch names, one undo step, a dry run, limits, refusals that change nothing; 105 tools\n");
    juce::String err;
    const auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-6; };
    const auto setup = [&] (Session& s, Editor& ed)
    {
        const int t = s.addMidiTrack ("Keys");
        ed.addMidiClip (t, 0, 88200, "A", err);
    };

    // 1. pitch names
    {
        using olympus::miditools::parsePitch;
        test::check (parsePitch (juce::var ("C4")) == 60 && parsePitch (juce::var ("F#3")) == 54 && parsePitch (juce::var ("Bb2")) == 46 && parsePitch (juce::var ("c-1")) == 0 && parsePitch (juce::var ("G9")) == 127
                         && parsePitch (juce::var (72)) == 72 && parsePitch (juce::var ("H4")) == -1 && parsePitch (juce::var (128)) == -1 && parsePitch (juce::var ("G#9")) == -1 && parsePitch (juce::var (60.5)) == -1,
                     "pitch names: C4 is 60, F#3 54, Bb2 46, C-1 0, G9 127; H4, 128, G#9 and 60.5 are not pitches");
    }

    // 2. add_notes: one undo step, names and numbers, defaults, the answer
    {
        Session s;
        Editor ed (s);
        setup (s, ed);
        olympus::McpServer server (s);
        const auto r = toolCall (server, "add_notes", "{\"track\":0,\"clip\":0,\"notes\":[{\"start_beats\":0,\"duration_beats\":1,\"pitch\":\"C4\"},{\"start_beats\":0,\"duration_beats\":1,\"pitch\":64,\"velocity\":80},"
                                                      "{\"start_beats\":1,\"duration_beats\":0.5,\"pitch\":\"G4\",\"channel\":2}]}");
        const auto j = toolJson (r);
        const auto& n = s.tracks[0]->midiClips[0].notes;
        test::check (! (bool) r["isError"] && (int) j["added"] == 3 && (int) j["first_index"] == 0 && n.size() == 3 && n[0].pitch == 60 && n[0].velocity == 100 && n[1].velocity == 80 && n[2].pitch == 67 && n[2].channel == 2,
                     "three notes added: names and numbers, velocity 100 and channel 1 by default");
        test::check (toolJson (toolCall (server, "undo", "{}"))["undone"].toString() == "Add MIDI notes" && s.tracks[0]->midiClips[0].notes.empty(), "one undo takes all three away");
        const auto d = toolJson (toolCall (server, "add_notes", "{\"track\":0,\"clip\":0,\"dry_run\":true,\"notes\":[{\"start_beats\":0,\"duration_beats\":1,\"pitch\":60}]}"));
        test::check ((bool) d["dry_run"] && (bool) d["would_change"] && s.tracks[0]->midiClips[0].notes.empty(), "a dry run says it would add a note and adds none");
    }

    // 3. refusals change nothing
    {
        Session s;
        Editor ed (s);
        setup (s, ed);
        s.addEmptyTrack ("Audio");
        olympus::McpServer server (s);
        const auto refuses = [&] (const char* tool, const juce::String& args, const juce::String& needle)
        {
            const auto r = toolCall (server, tool, args);
            test::check ((bool) r["isError"] && toolText (r).contains (needle) && s.tracks[0]->midiClips[0].notes.empty() && r["structuredContent"]["fix"].toString().isNotEmpty(),
                         juce::String (tool).toStdString() + ": " + toolText (r).toStdString());
        };
        const juce::String ok = "{\"start_beats\":0,\"duration_beats\":1,\"pitch\":60}";
        refuses ("add_notes", "{\"track\":0,\"clip\":0,\"notes\":[]}", "at least one entry");
        refuses ("add_notes", "{\"track\":0,\"clip\":0,\"notes\":[" + ok + ",{\"start_beats\":0,\"duration_beats\":1,\"pitch\":\"H9\"}]}", "Note 1: 'pitch'");
        refuses ("add_notes", "{\"track\":0,\"clip\":0,\"notes\":[" + ok + ",{\"start_beats\":0,\"duration_beats\":0,\"pitch\":60}]}", "duration");
        refuses ("add_notes", "{\"track\":0,\"clip\":0,\"notes\":[" + ok + ",{\"start_beats\":0,\"duration_beats\":1,\"pitch\":60,\"velocity\":0}]}", "Note 1: 'velocity'");
        refuses ("add_notes", "{\"track\":0,\"clip\":0,\"notes\":[" + ok + ",{\"start_beats\":0,\"duration_beats\":1,\"pitch\":60,\"channel\":17}]}", "Note 1: 'channel'");
        refuses ("add_notes", "{\"track\":0,\"clip\":4,\"notes\":[" + ok + "]}", "No MIDI clip 4");
        refuses ("add_notes", "{\"track\":1,\"clip\":0,\"notes\":[" + ok + "]}", "not a MIDI track");
        const int cap = olympus::limits::kNotesAddedPerCall;
        juce::String many = "[";
        for (int i = 0; i <= cap; ++i) many << (i > 0 ? "," : "") << ok;
        many << "]";
        refuses ("add_notes", "{\"track\":0,\"clip\":0,\"notes\":" + many + "}", "At most " + juce::String (cap));
        test::check (cap == 500 && (int) toolJson (toolCall (server, "get_capabilities", "{}"))["limits"]["notes_added_per_call"] == cap, "get_capabilities reports the 500-note limit");
        refuses ("step_sequence", "{\"track\":0,\"clip\":0,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x.q.\"}]}", "the pattern has 'q' at step 2");
        refuses ("step_sequence", "{\"track\":0,\"clip\":0,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"....\"}]}", "no hits");
        refuses ("step_sequence", "{\"track\":0,\"clip\":0,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x\"}],\"repeat\":65}", "'repeat'");
        refuses ("step_sequence", "{\"track\":0,\"clip\":0,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x\"}],\"step_beats\":\"1/3\"}", "'step_beats'");
        refuses ("step_sequence", "{\"track\":0,\"clip\":0,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x\"}],\"gate\":2}", "'gate'");
        refuses ("step_sequence", "{\"track\":0,\"clip\":0,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"" + juce::String::repeatedString ("x", 100) + "\"}],\"repeat\":6}", "more than 500");
    }

    // 4. step_sequence: a drum bar, accents, repeat, one undo step
    {
        Session s;
        Editor ed (s);
        setup (s, ed);
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "step_sequence",
            "{\"track\":0,\"clip\":0,\"repeat\":2,\"start_beats\":1,\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x...x...x...x...\"},{\"pitch\":\"F#2\",\"pattern\":\"X.x.X.x.\",\"velocity\":70}],\"accent_velocity\":120}"));
        const auto& n = s.tracks[0]->midiClips[0].notes;
        int kicks = 0, hats = 0, accents = 0;
        for (const auto& x : n) { kicks += x.pitch == 36; hats += x.pitch == 42; accents += x.velocity == 120; }
        test::check ((int) r["added"] == 8 + 8 + 0 && kicks == 8 && hats == 8 && accents == 4 && near (n[0].startBeat, 1.0) && near (n[1].startBeat, 2.0) && near (n[0].durationBeats, 0.125),
                     test::fmt ("16th steps from beat 1, two repeats: 8 kicks, 8 hats, 4 accents at 120, a hit lasts half a step (%d notes)", (int) n.size()));
        test::check (toolJson (toolCall (server, "undo", "{}"))["undone"].toString() == "Add MIDI notes" && n.empty(), "one undo takes the whole pattern away");
        toolCall (server, "step_sequence", "{\"track\":0,\"clip\":0,\"step_beats\":\"1/8\",\"lanes\":[{\"pitch\":60,\"pattern\":\"x-x\"}]}");
        test::check (s.tracks[0]->midiClips[0].notes.size() == 2 && near (s.tracks[0]->midiClips[0].notes[1].startBeat, 1.0) && near (s.tracks[0]->midiClips[0].notes[1].durationBeats, 0.25), "a 1/8 step is half a beat: the second hit starts at beat 1");
    }

    // 5. strum
    {
        Session s;
        Editor ed (s);
        setup (s, ed);
        olympus::McpServer server (s);
        toolCall (server, "add_notes", "{\"track\":0,\"clip\":0,\"notes\":[{\"start_beats\":0,\"duration_beats\":2,\"pitch\":\"C4\"},{\"start_beats\":0,\"duration_beats\":2,\"pitch\":\"E4\"},{\"start_beats\":0,\"duration_beats\":2,\"pitch\":\"G4\"},"
                                                  "{\"start_beats\":2,\"duration_beats\":1,\"pitch\":\"C5\"}]}");
        const auto before = s.tracks[0]->midiClips[0].notes;
        const auto r = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"strum\",\"spacing_beats\":0.1}"));
        const auto& n = s.tracks[0]->midiClips[0].notes;
        test::check ((int) r["changed"] == 2 && near (n[0].startBeat, 0.0) && near (n[1].startBeat, 0.1) && near (n[2].startBeat, 0.2) && near (n[3].startBeat, 2.0),
                     "a down strum: C, E, G start 0.1 beats apart, the single note after it is left alone");
        test::check (near (n[1].startBeat + n[1].durationBeats, 2.0) && near (n[2].startBeat + n[2].durationBeats, 2.0), "each note still ends where it did");
        toolCall (server, "undo", "{}");
        toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"strum\",\"spacing_beats\":0.1,\"direction\":\"up\"}");
        test::check (near (n[2].startBeat, 0.0) && near (n[1].startBeat, 0.1) && near (n[0].startBeat, 0.2), "an up strum: G first, then E, then C");
        toolCall (server, "undo", "{}");
        test::check (s.tracks[0]->midiClips[0].notes.size() == before.size() && near (s.tracks[0]->midiClips[0].notes[1].startBeat, 0.0), "undo puts the chord back");
        const auto bad = toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"strum\"}");
        const auto bad2 = toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"strum\",\"spacing_beats\":0.1,\"direction\":\"sideways\"}");
        const auto bad3 = toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":1,\"spacing_beats\":0.1}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("needs 'spacing_beats'") && (bool) bad2["isError"] && toolText (bad2).contains ("\"down\" or \"up\"") && (bool) bad3["isError"] && toolText (bad3).contains ("does not belong"),
                     "strum without spacing, a bad direction and a stray setting on another op are refused");
    }
}
