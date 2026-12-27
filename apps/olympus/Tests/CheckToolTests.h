// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "../../../shared/mcp/Tests/CheckTests.h"
#include "ListenTests.h"

#include <pantheon/mcp/FileChecks.h>

// [136] The anomaly checks of shared/mcp against faults put in on purpose, and check_stems, check_midi, check_claims and list_evidence through the
// server: on tracks, on files, and after an edit.
namespace checktools
{
using namespace listencheck;

inline juce::String evidenceOf (const juce::var& answer)
{
    const auto last = answer["content"][answer["content"].size() - 1]["text"].toString();
    return last.startsWith ("evidence: ") ? last.fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false) : juce::String();
}
inline juce::var claim (const juce::String& sentence, const juce::String& id, const juce::String& path, const juce::var& value, const char* op = "=")
{
    return pmcp::object ({ { "claim", sentence }, { "evidence", id }, { "path", path }, { "op", op }, { "value", value } });
}

// A .mid file with a note that never ends, read the way the servers read one.
inline void hungNoteInAFile()
{
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote (480);
    juce::MidiMessageSequence seq;
    seq.addEvent (juce::MidiMessage::tempoMetaEvent (400000), 0.0); // 150 bpm
    for (int i = 0; i < 4; ++i)
    {
        seq.addEvent (juce::MidiMessage::noteOn (1, 60 + i, (juce::uint8) 90), 480.0 * i);
        if (i != 2) seq.addEvent (juce::MidiMessage::noteOff (1, 60 + i), 480.0 * i + 400.0);
    }
    seq.addEvent (juce::MidiMessage::noteOff (1, 30), 1000.0);
    midi.addTrack (seq);
    const auto file = tempFolder().getChildFile ("hung.mid");
    {
        juce::FileOutputStream out (file);
        midi.writeTo (out);
    }
    pmcp::MidiPart part;
    test::check (pmcp::readMidi (file, part).isEmpty() && part.notes.size() == 4 && part.strayOffs == 1 && ! part.notes[2].closed && near (part.notes[2].start, 0.8, 0.001) && near (part.notes[1].endBeat, 1.833, 0.001),
                 "a .mid file is read with its tempo, a note that never ends and a note-off that ends nothing");
    const auto kinds = pmcp::checktests::kindsOf (pmcp::checkMidi (part).findings);
    test::check (kinds == "hung_note stray_note_off", "and both are found: " + kinds);
    test::check (pmcp::readMidi (tempFolder().getChildFile ("none.mid"), part).contains ("no file"), "a file that is not there is named");
}

inline void onTheSession()
{
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    Editor ed (s);
    const auto good = save ("check-good", make (4.0, [] (double t) { return pmcp::checktests::pluck (t, 0.0, 220.0, 3.25); }));
    const auto bad = save ("check-bad", make (4.0, [] (double t) { return t > 1.3 && t < 1.32 ? 0.0 : pmcp::checktests::pluck (t, 0.0, 330.0, 3.25); }));
    ed.addTrack (good, "Good", err);
    ed.addTrack (bad, "Bad", err);
    ed.addTrack (good, "Copy", err);
    McpServer server (s);
    const auto xml = [&] { return s.toXml (juce::File())->toString(); };
    const auto before = xml();

    const auto raw = toolCall (server, "check_stems", "{}");
    const auto all = toolJson (raw);
    const auto kindsAt = [&all] (int stem) { juce::StringArray k; for (const auto& f : *all["stems"][stem]["findings"].getArray()) k.add (f["kind"].toString()); return k.joinIntoString (" "); };
    test::check (all["stems"].size() == 3 && kindsAt (0) == "dual_mono" && kindsAt (1) == "dropout dual_mono" && near (all["stems"][1]["findings"][0]["at"][0]["seconds"], 1.3, 0.01),
                 "the tracks are rendered and the one with a hole is found, at its place: " + kindsAt (1));
    test::check (all["between_stems"].size() == 1 && all["between_stems"][0]["kind"].toString() == "same_sound" && all["between_stems"][0]["stems"][1].toString() == "2: Copy", "a track that is another one again is found");
    test::check (all["looked_for"].size() > 5 && all["not_looked_for"].toString().contains ("Nobody has listened") && xml() == before, "the answer says what was and was not looked for, and the session is as it was");

    const auto id = evidenceOf (raw);
    const auto judge = [&server] (std::initializer_list<juce::var> claims)
    {
        juce::Array<juce::var> list;
        for (const auto& c : claims) list.add (c);
        return toolJson (toolCall (server, "check_claims", juce::JSON::toString (pmcp::object ({ { "claims", list } }), true)));
    };
    const auto verdicts = [] (const juce::var& r) { juce::StringArray v; for (const auto& c : *r["claims"].getArray()) v.add (c["verdict"].toString()); return v.joinIntoString (" "); };
    const auto told = judge ({ claim ("One warning on Bad", id, "stems[1].findings[0].severity", "warning"), claim ("There are 5 stems", id, "stems.size", 5), claim ("There are 3 stems", id, "stems.size", 3),
                               claim ("The dropout is 20 ms", "E999", "stems[1].findings[0].value", 20), claim ("There are 7 stems", id, "stems.size", 3), claim ("It is warm", id, "stems[0].warmth", "yes") });
    test::check (verdicts (told) == "confirmed contradicted confirmed unsupported unsupported unsupported" && ! (bool) told["all_confirmed"] && (int) told["claims"][1]["actual"] == 3,
                 "claims: what was measured is confirmed, a wrong number contradicted with the right one, no evidence, another number and no such value unsupported: " + verdicts (told));
    toolCall (server, "project_info", "{}");
    toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-3,\"dry_run\":true}");
    test::check (verdicts (judge ({ claim ("There are 3 stems", id, "stems.size", 3) })) == "confirmed", "a read and a dry run leave the evidence standing");
    const auto dry = toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-3,\"dry_run\":true}");
    const auto real = toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-3}");
    test::check (evidenceOf (dry).isEmpty() && evidenceOf (real).isNotEmpty(), "a dry run is no evidence, the edit itself is");
    test::check (verdicts (judge ({ claim ("There are 3 stems", id, "stems.size", 3) })) == "stale", "after an edit the measurement is stale");
    const auto listed = toolJson (toolCall (server, "list_evidence", "{}"))["evidence"];
    test::check (listed.size() >= 3 && ! (bool) listed[0]["holds"] && (bool) listed[listed.size() - 1]["holds"], "list_evidence says which still hold");

    // files: their evidence follows the file, not the session
    const auto path = bad.getFullPathName().replace ("\\", "/");
    const auto ofFile = evidenceOf (toolCall (server, "check_stems", "{\"files\":[\"" + path + "\"]}"));
    toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-4}");
    test::check (verdicts (judge ({ claim ("There is 1 stem", ofFile, "stems.size", 1) })) == "confirmed", "an answer about a file outlives an edit of the session");
    save ("check-bad", make (2.0, [] (double t) { return pmcp::checktests::pluck (t, 0.0, 330.0, 1.25); }));
    test::check (verdicts (judge ({ claim ("There is 1 stem", ofFile, "stems.size", 1) })) == "stale", "and goes stale when the file is written again");

    // what the review of this tool asked for: files an export wrote, saves, a null argument, long arguments, a ringing end, the limits
    const auto out = tempFolder().getChildFile ("check-export");
    const auto exportMix = [&] { return toolCall (server, "export_mix", juce::JSON::toString (pmcp::object ({ { "folder", out.getFullPathName() } }), true)); };
    const auto listedNow = [&] (const juce::String& e) { const auto r = toolJson (toolCall (server, "list_evidence", "{\"limit\":500}"))["evidence"]; for (const auto& x : *r.getArray()) if (x["evidence"].toString() == e) return x; return juce::var(); };
    const auto first = exportMix();
    const auto ofExport = evidenceOf (first);
    test::check (! (bool) first["isError"] && (bool) listedNow (ofExport)["holds"], "an export is evidence: " + toolText (first).substring (0, 200));
    juce::Thread::sleep (20);
    exportMix();
    test::check (listedNow (ofExport)["why"].toString().contains ("changed"), "and goes stale when its file is written again: " + listedNow (ofExport)["why"].toString());

    const auto info = evidenceOf (toolCall (server, "project_info", "{}")), capable = evidenceOf (toolCall (server, "get_capabilities", "{}")), measured = evidenceOf (toolCall (server, "analyze_audio", "{\"file\":null}"));
    const auto recent = evidenceOf (toolCall (server, "list_recent", "{}"));
    const auto project = tempFolder().getChildFile ("check.olympus");
    const auto saved = toolCall (server, "save_project", juce::JSON::toString (pmcp::object ({ { "path", project.getFullPathName() }, { "overwrite", true } }), true));
    test::check (! (bool) saved["isError"] && project.existsAsFile() && ! (bool) listedNow (recent)["holds"], "the project is saved, and list_recent is stale with it: " + toolText (saved).substring (0, 100));
    const auto setFolder = [&] (const juce::File& f) { return evidenceOf (toolCall (server, "set_template_folder", juce::JSON::toString (pmcp::object ({ { "path", f.getFullPathName() } }), true))); };
    const auto folderA = setFolder (tempFolder());
    test::check ((bool) listedNow (folderA)["holds"], "a setting just made holds");
    setFolder (out);
    test::check (! (bool) listedNow (folderA)["holds"], "and is stale once it is made again");
    test::check (! (bool) listedNow (info)["holds"] && ! (bool) listedNow (capable)["holds"] && (bool) listedNow (measured)["holds"], "a save makes project_info stale and leaves a measurement standing");
    const auto journal = evidenceOf (toolCall (server, "get_journal", "{}"));
    toolCall (server, "set_track", "{\"track\":99,\"gain_db\":-3}");
    test::check (! (bool) listedNow (journal)["holds"] && (bool) listedNow (measured)["holds"], "a refused edit is in the journal, so get_journal is stale; the sound is as it was");
    toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-5}");
    test::check (! (bool) listedNow (measured)["holds"], "a null 'file' is no file: the session was measured, and an edit makes that stale");

    pmcp::Harness strict;
    const auto e = strict.record ("x", pmcp::object ({}), pmcp::object ({ { "lufs", -15.74 }, { "peak", -14.75 } }), {});
    const auto verdict = [&] (const char* sentence, const char* where, const char* op, double value, double tolerance)
    {
        juce::String none;
        auto c = claim (sentence, e, where, value);
        pmcp::put (c, "op", op);
        pmcp::put (c, "tolerance", tolerance);
        return strict.call ("check_claims", pmcp::object ({ { "claims", juce::Array<juce::var> { c } } }), {}, none)["claims"][0];
    };
    test::check (verdict ("It is at -14 LUFS", "lufs", "=", -14.0, 100.0)["verdict"].toString() == "unsupported", "a tolerance that would confirm anything confirms nothing");
    test::check (verdict ("It peaks at +15 dBFS", "peak", "=", -15.0, 0.5)["verdict"].toString() == "unsupported" && verdict ("It peaks 15 dB under full scale", "peak", "=", -15.0, 0.5)["verdict"].toString() == "confirmed", "a plus is not a minus");
    test::check (verdict ("It is at -16 LUFS", "lufs", "=", -16.0, 0.5)["compared"].toString().contains ("within 0.5"), "how far off was let through is said");
    const auto small01 = strict.record ("x", pmcp::object ({}), pmcp::object ({ { "correlation", 0.45 } }), {});
    auto wide = claim ("The correlation is 0.9", small01, "correlation", 0.9);
    pmcp::put (wide, "tolerance", 0.5);
    juce::String no;
    test::check (strict.call ("check_claims", pmcp::object ({ { "claims", juce::Array<juce::var> { wide } } }), {}, no)["claims"][0]["verdict"].toString() == "unsupported", "half of a scale from 0 to 1 is no tolerance");
    test::check (verdict ("It is under -14 LUFS", "lufs", "<", -14.0, 0.0)["compared"].toString() == "lufs < -14.0", "a verdict says what was compared: " + verdict ("It is under -14 LUFS", "lufs", "<", -14.0, 0.0)["compared"].toString());

    pmcp::Harness small;
    const auto longId = small.record ("x", pmcp::object ({ { "state", juce::String::repeatedString ("A", 5000) } }), pmcp::object ({ { "ok", true } }), {});
    juce::String none;
    const auto shown = juce::JSON::toString (small.call ("list_evidence", pmcp::object ({}), {}, none), true);
    test::check (shown.length() < 400 && shown.contains ("5000 characters"), "list_evidence shortens a long argument");
    for (int i = 0; i < 5; ++i) small.record ("y", pmcp::object ({}), pmcp::object ({ { "state", juce::String::repeatedString ("B", 9 << 20) } }), {});
    test::check ((int) small.call ("list_evidence", pmcp::object ({}), {}, none)["kept"] == 3, "and what is kept is limited by its length too");

    {
        Session ringing;
        insertcheck::prepare (ringing);
        Editor e (ringing);
        const auto cutOff = save ("check-ringing", make (3.0, [] (double t) { return 0.2 * std::min (1.0, t / 0.05) * std::cos (6.283185307 * 220.0 * t); }));
        e.addTrack (cutOff, "Ringing", err);
        McpServer rs (ringing);
        const auto r = toolJson (toolCall (rs, "check_stems", "{}"));
        const auto asFile = toolJson (toolCall (rs, "check_stems", juce::JSON::toString (pmcp::object ({ { "files", juce::Array<juce::var> { cutOff.getFullPathName() } } }), true)));
        test::check (! juce::JSON::toString (r["stems"]).contains ("ends_mid_sound") && r["not_looked_for"].toString().contains ("stops with the last clip") && juce::JSON::toString (asFile["stems"]).contains ("ends_mid_sound"),
                     "the end the render itself makes is not called a fault, and the answer says so; the same file's end is");
        for (int i = 0; i < 65; ++i) toolCall (rs, "add_track", "{\"empty\":true,\"name\":\"More\"}");
        const auto refused = toolCall (rs, "check_stems", "{}");
        test::check ((bool) refused["isError"] && toolText (refused).contains ("name some of them"), "more tracks than one call checks are refused before the render: " + toolText (refused));
    }

    // notes
    const auto done = [&server] (const char* tool, const juce::String& args)
    {
        const auto r = toolCall (server, tool, args);
        test::check (! (bool) r["isError"], juce::String (tool) + " is done" + ((bool) r["isError"] ? ": " + toolText (r) : juce::String()));
    };
    done ("add_track", "{\"kind\":\"midi\",\"name\":\"Keys\"}");
    done ("add_midi_clip", "{\"track\":3,\"start_beats\":4,\"length_beats\":32}");
    juce::String notes;
    static constexpr int line[] = { 60, 64, 67, 72, 69, 65, 62, 59 };
    for (int i = 0; i < 32; ++i) notes << (i == 0 ? "" : ",") << "{\"start_beats\":" << 0.5 * i << ",\"duration_beats\":0.4,\"pitch\":" << line[i % 8] << ",\"velocity\":" << 80 + i % 9 << "}";
    done ("add_notes", "{\"track\":3,\"clip\":0,\"notes\":[" + notes + "]}");
    const auto clean = toolJson (toolCall (server, "check_midi", "{\"key\":\"C major\"}"));
    test::check ((int) clean["notes_checked"] == 32 && clean["findings"].size() == 0 && clean["tracks_checked"][0].toString() == "3: Keys", "a clean part has no finding: " + juce::JSON::toString (clean["findings"], true));
    done ("add_notes", "{\"track\":3,\"clip\":0,\"notes\":[{\"start_beats\":3.13,\"duration_beats\":0.2,\"pitch\":66,\"velocity\":84}]}");
    done ("add_controllers", "{\"track\":3,\"clip\":0,\"controllers\":[{\"beats\":1,\"cc\":64,\"value\":127}]}");
    const auto faults = toolJson (toolCall (server, "check_midi", "{\"track\":\"Keys\",\"key\":\"C major\"}"));
    const auto text = juce::JSON::toString (faults["findings"], true);
    test::check (faults["findings"].size() >= 2 && text.contains ("out_of_key") && text.contains ("pedal_left_down") && text.contains ("7.13"), "a wrong note and a pedal left down are found, at the song's beat: " + text);
    test::check ((bool) toolCall (server, "check_midi", "{\"track\":0}")["isError"] && (bool) toolCall (server, "check_midi", "{\"key\":\"H\"}")["isError"] && (bool) toolCall (server, "check_stems", "{\"tracks\":[9]}")["isError"]
                     && (bool) toolCall (server, "check_stems", "{\"files\":[\"nowhere.wav\"]}")["isError"],
                 "an audio track, a key that is none, a track and a file that are not there are refused");

    const auto state = xml();
    const auto typo = toolCall (server, "set_track", "{\"track\":0,\"gain\":-9}");
    test::check ((bool) typo["isError"] && toolText (typo).contains ("'gain'") && toolText (typo).contains ("gain_db") && xml() == state, "an argument the tool does not have is refused with the right one: " + toolText (typo));
    const auto inBatch = toolCall (server, "batch", "{\"calls\":[{\"tool\":\"set_track\",\"arguments\":{\"track\":0,\"gain\":-9}}]}");
    test::check ((bool) inBatch["isError"] && xml() == state, "also inside a batch");
}
} // namespace checktools

inline void checkToolChecks()
{
    std::printf ("[136] anomalies and claims: single faults put into clean stems and notes are found and nothing else is; check_stems, check_midi, check_claims and list_evidence through the server\n");
    pmcp::checktests::run();
    checktools::hungNoteInAFile();
    checktools::onTheSession();
}
