// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [106] The MIDI tools (P7 slice 1): describe_midi reads a clip's notes as a table with units and names; transform_notes runs the Editor's
// operators on the notes a selection reaches, as one undo step, and its dry run changes nothing (not the notes, the undo history or the dirty
// flag). Every refusal names the reason and changes nothing.
namespace miditoolcheck
{
// A MIDI track "Lead" with one 4-beat clip and the notes 0.1 (C4), 0.9 (E4), 1.2 (G4, quiet) and 2.0 (C5), each half a beat long.
inline void build (olympus::Session& s, olympus::Editor& ed)
{
    juce::String err;
    const int t = s.addMidiTrack ("Lead");
    ed.addMidiClip (t, 0, 88200, "A", err);
    ed.addMidiNote (t, 0, 0.1, 0.5, 60, 100, err);
    ed.addMidiNote (t, 0, 0.9, 0.5, 64, 90, err);
    ed.addMidiNote (t, 0, 1.2, 0.5, 67, 40, err);
    ed.addMidiNote (t, 0, 2.0, 0.5, 72, 100, err);
}

inline const std::vector<olympus::MidiNote>& notes (olympus::Session& s) { return s.tracks[0]->midiClips[0].notes; }
inline bool near (double a, double b) { return std::abs (a - b) < 1.0e-6; }
} // namespace miditoolcheck

inline void midiToolChecks()
{
    using namespace miditoolcheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[106] MIDI tools: describe_midi's table, units, names, select and paging; transform_notes: quantize by strength, selection, "
                 "velocity, legato, one undo step, a dry run that changes nothing, refusals that change nothing\n");
    juce::String err;

    // 1. describe_midi: the table, the names and the paging
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        const auto d = toolJson (toolCall (server, "describe_midi", "{\"track\":0}"));
        const auto& clip = d["clips"][0];
        test::check (d["clips"].size() == 1 && (int) clip["note_count"] == 4 && (int) clip["matching_count"] == 4 && clip["rows"].size() == 4
                         && clip["columns"][3].toString() == "pitch" && clip["columns"][1].toString() == "start_beats",
                     "describe_midi: one clip, four notes, columns index, start_beats, duration_beats, pitch, name, velocity, channel");
        test::check (clip["rows"][0][4].toString() == "C4" && clip["rows"][3][4].toString() == "C5" && near ((double) clip["rows"][2][1], 1.2) && (int) clip["rows"][2][5] == 40,
                     "60 is C4, 72 is C5; the third note starts at 1.2 beats with velocity 40");
        test::check (near ((double) clip["length_seconds"], 2.0) && (int) clip["length_beats"] == 4 && ! (bool) clip["truncated"],
                     test::fmt ("the clip is 2 s and 4 beats long (%.3f s, %.3f beats)", (double) clip["length_seconds"], (double) clip["length_beats"]));
        const auto sel = toolJson (toolCall (server, "describe_midi", "{\"track\":0,\"select\":{\"pitch_min\":64,\"pitch_max\":67,\"velocity_min\":50}}"));
        test::check ((int) sel["clips"][0]["matching_count"] == 1 && (int) sel["clips"][0]["rows"][0][3] == 64, "select pitch 64 to 67 with velocity from 50 reaches only E4");
        const auto page = toolJson (toolCall (server, "describe_midi", "{\"track\":0,\"offset\":1,\"limit\":2}"));
        test::check (page["clips"][0]["rows"].size() == 2 && (int) page["clips"][0]["rows"][0][0] == 1 && (bool) page["clips"][0]["truncated"], "offset 1, limit 2: notes 1 and 2, and truncated says there are more");
        const auto bad = toolCall (server, "describe_midi", "{\"track\":0,\"clip\":3}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("No MIDI clip 3 on track 0 (it has 1)"), "a clip that is not there is refused with the count");
        const auto key = toolCall (server, "describe_midi", "{\"track\":0,\"select\":{\"pitchmin\":60}}");
        test::check ((bool) key["isError"] && toolText (key).contains ("'select' has no 'pitchmin'"), "a misspelt select key is refused and the keys are listed");
    }

    // 2. quantize: strength 1 puts starts on the grid, 0.5 goes half way; the selection leaves the rest alone
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"quantize\",\"grid\":\"1/4\",\"strength\":0.5,\"select\":{\"pitch_max\":67}}"));
        test::check ((int) r["selected"] == 3 && (int) r["changed"] == 3 && near (notes (s)[0].startBeat, 0.05) && near (notes (s)[1].startBeat, 0.95) && near (notes (s)[2].startBeat, 1.1)
                         && near (notes (s)[3].startBeat, 2.0),
                     test::fmt ("strength 0.5 on three notes: starts 0.05, 0.95, 1.1 (got %.3f, %.3f, %.3f); the fourth is not selected", notes (s)[0].startBeat, notes (s)[1].startBeat, notes (s)[2].startBeat));
        test::check (near ((double) r["changes"][0]["before"]["start_beats"], 0.1) && near ((double) r["changes"][0]["after"]["start_beats"], 0.05) && r["changes"][0]["before"]["name"].toString() == "C4",
                     "the answer lists each changed note before and after");
        const auto undone = toolCall (server, "undo", "{}");
        test::check (! (bool) undone["isError"] && toolJson (undone)["undone"].toString() == "Quantize MIDI notes" && near (notes (s)[0].startBeat, 0.1) && near (notes (s)[2].startBeat, 1.2),
                     "one undo takes all three back, and names the edit: Quantize MIDI notes");
        const auto full = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"quantize\",\"grid\":\"1/4\"}"));
        test::check ((int) full["selected"] == 4 && near (notes (s)[0].startBeat, 0.0) && near (notes (s)[1].startBeat, 1.0) && near (notes (s)[2].startBeat, 1.0) && near (notes (s)[3].startBeat, 2.0),
                     "strength 1 with no select: every start is on the quarter-note grid");
    }

    // 3. a dry run reports the same and changes nothing: not the notes, the undo history, the redo history or the dirty flag
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        // a step is on the undo list and a redo step waits: the dry run must leave both alone
        toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":-12,\"select\":{\"indices\":[3]}}");
        toolCall (server, "undo", "{}");
        s.dirty = false;
        const auto before = notes (s);
        const auto dry = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":7,\"dry_run\":true}"));
        bool same = notes (s).size() == before.size();
        for (size_t i = 0; same && i < before.size(); ++i)
            same = notes (s)[i].pitch == before[i].pitch && notes (s)[i].startBeat == before[i].startBeat;
        test::check ((bool) dry["dry_run"] && (int) dry["changed"] == 4 && (int) dry["changes"][0]["after"]["pitch"] == 67 && same && ! s.dirty,
                     "dry_run: four notes would move up 7 semitones; the notes and the dirty flag are as they were");
        const auto redo = toolCall (server, "redo", "{}");
        test::check (! (bool) redo["isError"] && toolJson (redo)["redone"].toString() == "Transpose MIDI notes" && notes (s)[3].pitch == 60,
                     "the redo step that waited is still there after the dry run");
        toolCall (server, "undo", "{}");
        const auto real = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":7}"));
        test::check (! (bool) real["dry_run"] && notes (s)[0].pitch == 67 && notes (s)[3].pitch == 79 && s.dirty && (bool) toolCall (server, "redo", "{}")["isError"],
                     "the same call without dry_run does it, dirties the project and clears the redo list");
        test::check (juce::JSON::toString (dry["changes"]) == juce::JSON::toString (real["changes"]), "a dry run's changes are exactly the real call's changes");
        const auto undone = toolCall (server, "undo", "{}");
        test::check (toolJson (undone)["undone"].toString() == "Transpose MIDI notes" && notes (s)[0].pitch == 60 && notes (s)[3].pitch == 72, "one undo takes the four notes back");
    }

    // 4. velocity (set, add, scale): one undo step each; exactly one mode
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"velocity\",\"set\":80}");
        test::check (notes (s)[0].velocity == 80 && notes (s)[2].velocity == 80 && notes (s)[3].velocity == 80 && ! (bool) toolCall (server, "undo", "{}")["isError"] && notes (s)[2].velocity == 40 && notes (s)[1].velocity == 90, "velocity set 80 sets every note, and one undo restores all of them");
        toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"velocity\",\"add\":-50,\"select\":{\"velocity_min\":90}}");
        test::check (notes (s)[0].velocity == 50 && notes (s)[1].velocity == 40 && notes (s)[2].velocity == 40 && notes (s)[3].velocity == 50,
                     test::fmt ("add -50 on the notes of velocity 90 or more: 100 to 50, 90 to 40, the quiet one stays 40 (got %d %d %d %d)", notes (s)[0].velocity, notes (s)[1].velocity, notes (s)[2].velocity, notes (s)[3].velocity));
        toolCall (server, "undo", "{}");
        toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"velocity\",\"scale\":0.5}");
        test::check (notes (s)[0].velocity == 50 && notes (s)[1].velocity == 45 && notes (s)[2].velocity == 20,
                     test::fmt ("scale 0.5: 100 to 50, 90 to 45, 40 to 20 (got %d %d %d)", notes (s)[0].velocity, notes (s)[1].velocity, notes (s)[2].velocity));
        const auto two = toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"velocity\",\"set\":80,\"add\":5}");
        test::check ((bool) two["isError"] && toolText (two).contains ("exactly one of"), "velocity with two modes is refused");
    }

    // 5. legato lengthens each note to the next one's start
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"legato\"}"));
        test::check ((int) r["changed"] >= 3 && near (notes (s)[0].durationBeats, 0.8) && near (notes (s)[1].durationBeats, 0.3),
                     test::fmt ("legato: the first note runs to the second's start (0.8 beats, got %.3f), the second to the third's (0.3, got %.3f)", notes (s)[0].durationBeats, notes (s)[1].durationBeats));
    }

    // 6. humanize is seeded: the same call gives the same notes
    {
        Session a, b;
        Editor ea (a), eb (b);
        build (a, ea);
        build (b, eb);
        olympus::McpServer sa (a), sb (b);
        const auto ra = toolJson (toolCall (sa, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"humanize\",\"timing_beats\":0.05,\"velocity\":10}"));
        const auto rb = toolJson (toolCall (sb, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"humanize\",\"timing_beats\":0.05,\"velocity\":10}"));
        bool within = true;
        for (size_t i = 0; i < notes (a).size(); ++i)
            within = within && std::abs (notes (a)[i].startBeat - notes (b)[i].startBeat) < 1e-12 && notes (a)[i].velocity == notes (b)[i].velocity;
        test::check ((int) ra["changed"] > 0 && within && juce::JSON::toString (ra["changes"]) == juce::JSON::toString (rb["changes"]), "humanize twice on equal clips gives equal notes");
    }

    // 7. refusals change nothing and say why
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        const int audio = (int) s.tracks.size();
        ed.addTrack (exportcheck::tone ("miditool", 0.1f), "Audio", err);
        olympus::McpServer server (s);
        const auto before = notes (s);
        const auto refused = [&] (const juce::String& args, const juce::String& needle)
        {
            const auto r = toolCall (server, "transform_notes", args);
            return (bool) r["isError"] && toolText (r).contains (needle);
        };
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"shuffle\"}", "'op' must be one of: quantize"), "an unknown op lists the ops");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"quantize\",\"semitones\":3}", "'semitones' does not belong to op 'quantize'. Settings for it: grid, strength, swing"), "a setting of another op is refused with the right ones");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"legato\",\"strength\":1}", "It takes no settings"), "an op without settings refuses any");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"transpose\"}", "needs 'semitones'"), "transpose without semitones is refused");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"quantize\",\"strength\":2}", "from 0 to 1"), "a strength above 1 is refused");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"quantize\",\"grid\":\"1/3\"}", "'grid' must be one of"), "a grid that does not exist is refused");
        test::check (refused ("{\"track\":0,\"op\":\"legato\"}", "Give 'clip'"), "a missing clip is refused");
        test::check (refused ("{\"track\":0,\"clip\":4,\"op\":\"legato\"}", "No MIDI clip 4 on track 0 (it has 1)"), "a clip that is not there is refused with the count");
        test::check (refused ("{\"track\":" + juce::String (audio) + ",\"clip\":0,\"op\":\"legato\"}", "is not a MIDI track"), "an audio track is refused");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"legato\",\"select\":{\"pitch_min\":80,\"pitch_max\":60}}", "a minimum must be below its maximum"), "a select with min above max is refused");
        test::check (refused ("{\"track\":0,\"clip\":0,\"op\":\"legato\",\"select\":{\"channel\":17}}", "select.channel must be a whole number from 1 to 16"), "a channel of 17 is refused");
        bool same = notes (s).size() == before.size();
        for (size_t i = 0; same && i < before.size(); ++i)
            same = notes (s)[i].pitch == before[i].pitch && notes (s)[i].startBeat == before[i].startBeat && notes (s)[i].durationBeats == before[i].durationBeats;
        test::check (same && (bool) toolCall (server, "undo", "{}")["isError"], "no refusal changed a note or added an undo step (the history is empty)");
        const auto none = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":1,\"select\":{\"pitch_min\":100}}"));
        test::check ((int) none["selected"] == 0 && (int) none["changed"] == 0 && none["note"].toString().contains ("No note matches") && (bool) toolCall (server, "undo", "{}")["isError"],
                     "a select that matches nothing is an answer (selected 0, a note), not 'all' and not an undo step");
    }

    // 7b. the other operators, by the numbers (notes at 0.1, 0.9, 1.2 and 2.0 beats, each 0.5 long)
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        const auto run = [&] (const char* args) { return toolJson (toolCall (server, "transform_notes", juce::String ("{\"track\":0,\"clip\":0,") + args + "}")); };
        auto r = run ("\"op\":\"move\",\"delta_beats\":0.5,\"delta_pitch\":-2,\"select\":{\"indices\":[0,3]}");
        test::check ((int) r["changed"] == 2 && near (notes (s)[0].startBeat, 0.6) && notes (s)[0].pitch == 58 && near (notes (s)[3].startBeat, 2.5) && notes (s)[3].pitch == 70 && near (notes (s)[1].startBeat, 0.9),
                     "move by 0.5 beats and -2 semitones on notes 0 and 3 only");
        r = run ("\"op\":\"resize\",\"delta_beats\":0.25,\"select\":{\"pitch_min\":64,\"pitch_max\":67}");
        test::check ((int) r["selected"] == 2 && near (notes (s)[1].durationBeats, 0.75) && near (notes (s)[2].durationBeats, 0.75) && near (notes (s)[0].durationBeats, 0.5),
                     "resize by +0.25 beat on the two notes of pitch 64 to 67");
        toolCall (server, "undo", "{}"); toolCall (server, "undo", "{}");
        r = run ("\"op\":\"reverse\"");
        test::check ((int) r["changed"] >= 3 && notes (s)[0].startBeat > notes (s)[3].startBeat,
                     test::fmt ("reverse: the first note now starts after the last (%.3f after %.3f)", notes (s)[0].startBeat, notes (s)[3].startBeat));
        toolCall (server, "undo", "{}");
        r = run ("\"op\":\"invert\"");
        test::check ((int) r["changed"] >= 2 && notes (s)[0].pitch > notes (s)[3].pitch, "invert: the lowest note is now the highest");
        toolCall (server, "undo", "{}");
        ed.addMidiNote (0, 0, 0.9, 0.2, 64, 80, err);   // a second E4 starting inside the first one (0.9 to 1.4)
        ed.addMidiNote (0, 0, 1.1, 0.2, 64, 80, err);
        olympus::McpServer server2 (s);
        const auto ro = toolJson (toolCall (server2, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"remove_overlaps\"}"));
        test::check ((int) ro["changed"] >= 1 && notes (s)[1].durationBeats <= 0.2 + 1e-9,
                     test::fmt ("remove_overlaps shortens a note that runs into the next one of its pitch (%.3f beats)", notes (s)[1].durationBeats));
    }

    // 7c. limits: limit above 2000 refused; more than 200 changes are counted in full but listed to 200; stale indices are refused whole
    {
        Session s;
        Editor ed (s);
        const int t = s.addMidiTrack ("Lead");
        ed.addMidiClip (t, 0, 88200, "Big", err);
        for (int i = 0; i < 250; ++i)
            ed.addMidiNote (t, 0, 0.01 * i, 0.005, 40 + i % 40, 90, err);
        olympus::McpServer server (s);
        const auto lim = toolCall (server, "describe_midi", "{\"track\":0,\"limit\":2001}");
        test::check ((bool) lim["isError"] && toolText (lim).contains ("from 1 to 2000"), "a limit of 2001 is refused");
        const auto big = toolJson (toolCall (server, "describe_midi", "{\"track\":0,\"limit\":2000}"));
        test::check (big["clips"][0]["rows"].size() == 250 && ! (bool) big["clips"][0]["truncated"], "a limit of 2000 returns all 250 notes");
        const auto r = toolJson (toolCall (server, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":1}"));
        test::check ((int) r["selected"] == 250 && (int) r["changed"] == 250 && r["changes"].size() == 200 && (bool) r["truncated"], "250 changed notes: counted as 250, listed as 200, truncated says so");
        // stale: an index past the end, handed to apply directly (as if the notes changed after the selection)
        olympus::miditools::Op op;
        op.kind = olympus::miditools::Kind::Velocity;
        op.velocitySet = 10;
        const auto before = s.tracks[0]->midiClips[0].notes[0].velocity;
        juce::String stale;
        const bool ok = olympus::miditools::apply (s, ed, 0, 0, { 0, 1, 999 }, op, stale);
        test::check (! ok && stale.contains ("changed since they were selected") && s.tracks[0]->midiClips[0].notes[0].velocity == before && s.tracks[0]->midiClips[0].notes[1].velocity == 90,
                     "a list with a note that is no longer there is refused whole: no note got the new velocity");
        test::check (! olympus::miditools::apply (s, ed, 0, 0, {}, op, stale) && stale == "No notes to change.", "an empty list is refused, never taken for all");
        // the reindexed answer, for an operator that adds or removes notes
        std::vector<olympus::MidiNote> a (3), b (2);
        int changed = -1;
        const auto v = olympus::miditools::changesVar (a, b, 200, changed);
        test::check ((bool) v["reindexed"] && (int) v["note_count_before"] == 3 && (int) v["note_count_after"] == 2 && v["changes"].size() == 0, "when the count differs the answer says reindexed and lists no changes");
    }

    // 8. the server lists all its tools, the two among them
    {
        Session s;
        olympus::McpServer server (s);
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":106,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        int named = 0;
        if (tools.getArray() != nullptr)
            for (const auto& t : *tools.getArray())
                named += t["name"].toString() == "describe_midi" || t["name"].toString() == "transform_notes";
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount && named == 2, "the server lists all its tools, describe_midi and transform_notes among them");
    }
}
