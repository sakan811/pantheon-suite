// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The MCP server: a take whose pitches the test made is opened, described, edited, measured again and exported through the protocol alone.

#include "Support.h"
#include "Mcp.h"

#include <limits>
#include <sstream>

namespace
{
struct Client
{
    McpServer server;
    juce::var request (const juce::String& method, const juce::var& params = {})
    {
        return server.handle (listen::object ({ { "jsonrpc", "2.0" }, { "id", 7 }, { "method", method }, { "params", params } }));
    }
    juce::var raw (const juce::String& tool, const juce::var& args) { return request ("tools/call", listen::object ({ { "name", tool }, { "arguments", args } }))["result"]; }
    // The answer as an agent reads it: from the text. Void when it was refused.
    juce::var ok (const juce::String& tool, std::initializer_list<listen::Pair> args = {})
    {
        const auto r = raw (tool, listen::object (args));
        said = r["content"][0]["text"].toString();
        return (bool) r["isError"] ? juce::var() : juce::JSON::parse (said);
    }
    bool refused (const juce::String& tool, std::initializer_list<listen::Pair> args, const char* why)
    {
        const auto before = server.session().version.load();
        const auto r = raw (tool, listen::object (args));
        said = r["content"][0]["text"].toString();
        return (bool) r["isError"] && said.containsIgnoreCase (why) && server.session().version.load() == before;
    }
    juce::String said;
};

juce::var numbers (std::initializer_list<int> n)
{
    juce::Array<juce::var> a;
    for (const int i : n) a.add (i);
    return a;
}

void writeWav (const juce::File& to, const std::vector<float>& x, double rate)
{
    Session s;
    juce::AudioBuffer<float> b (1, (int) x.size());
    b.copyFrom (0, 0, x.data(), (int) x.size());
    s.adoptAudio (std::move (b), rate);
    juce::String error;
    test::check (s.exportWav (to, error), "the test's recording is written");
}
} // namespace

void section5()
{
    std::printf ("\n[5] the MCP server\n");
    const auto folder = juce::File::createTempFile ("orpheus-mcp");
    folder.createDirectory();
    const auto take = folder.getChildFile ("take.wav");
    const auto sung = test::outOfTunePhrase();
    const auto voice = test::sing (sung, 7.0);
    writeWav (take, voice.audio, voice.rate);

    Client c;
    // ---- the protocol
    test::check (c.request ("initialize", listen::object ({ { "protocolVersion", "2025-03-26" } }))["result"]["protocolVersion"].toString() == "2025-03-26"
                     && c.request ("initialize", listen::object ({ { "protocolVersion", "1999-01-01" } }))["result"]["protocolVersion"].toString() == "2025-06-18",
                 "initialize: a version it speaks is echoed, an unknown one is answered with its own");
    test::check (c.server.handle (juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"method\":\"ping\"}")).isVoid() && (int) c.request ("nothing")["error"]["code"] == -32601, "a notification is not answered, an unknown method is an error");
    {
        std::istringstream in ("not json\n\n{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\n");
        std::ostringstream out;
        c.server.run (in, out);
        const auto lines = juce::StringArray::fromLines (juce::String (out.str()).trimEnd());
        test::check (lines.size() == 2 && lines[0].contains ("-32700") && lines[1].contains ("\"result\""), "one line in, one line out; a line that is no JSON is answered as a parse error");
    }
    const auto tools = c.request ("tools/list")["result"]["tools"];
    test::check (tools.size() == 22, test::fmt ("tools/list: %d tools", (int) tools.size()));
    bool allKnown = true;
    for (const auto& t : *tools.getArray())
    {
        if (t["name"].toString() == "list_evidence") continue; // it answers at any time: there is none yet
        const auto r = c.raw (t["name"].toString(), listen::object ({}));
        allKnown = allKnown && (bool) r["isError"] && (r["content"][0]["text"].toString().contains ("is needed") || r["content"][0]["text"].toString().contains ("No recording is open"));
    }
    test::check (allKnown, "each tool answers without a recording: open one first, or what is missing");

    // ---- what was sung
    const auto told = c.ok ("open_audio", { { "file", take.getFullPathName() } });
    std::printf ("        %s\n", told["in_words"].toString().toRawUTF8());
    test::check ((int) told["notes"] == 9 && told["key"].toString() == "C Major" && told["phrases"].size() == 4, "nine notes in C major, in four phrases");
    test::check (told["phrases"][0]["line"].toString() == "C4 D4 E4" && told["phrases"][3]["line"].toString() == "E4 C4", "the phrases are spelled as notes");
    test::check ((int) told["furthest_off"][0]["note"] == 5 && std::abs ((int) told["furthest_off"][0]["off_scale_cents"] - 45) <= 1, "the note furthest off is the sixth, 45 cents sharp");
    const auto list = c.ok ("list_notes", { { "bpm", 120.0 }, { "first_beat_seconds", 0.3 } })["notes"];
    double worstPitch = 0.0, worstStart = 0.0;
    for (int i = 0; i < std::min (9, list.size()); ++i)
    {
        const auto& n = sung[(size_t) i];
        if (n.driftCents <= 0.0 && n.vibratoCents <= 0.0) worstPitch = std::max (worstPitch, 100.0 * std::fabs ((double) list[i]["sung_midi"] - n.midi)); // a note that moves has no one true pitch
        worstStart = std::max (worstStart, 1000.0 * std::fabs ((double) list[i]["start_seconds"] - n.start));
    }
    test::check (list.size() == 9 && worstPitch < 1.0 && worstStart < 40.0, test::fmt ("list_notes gives what was sung: still notes within %.2f cents (< 1), starts within %.0f ms (< 40, the slide between two joined notes)", worstPitch, worstStart));
    test::check (std::fabs ((double) list[2]["vibrato"]["hz"] - 5.6) < 0.31 && std::fabs ((double) list[2]["vibrato"]["cents"] - 42.0) < 10.0 && ! list[0].hasProperty ("vibrato"), "the note with vibrato has its rate and depth, the still one none");
    test::check ((int) list[0]["pitch"] == 60 && std::fabs ((double) list[0]["start_beats"]) < 0.05 && std::fabs ((double) list[3]["start_beats"] - 4.0) < 0.06 && std::fabs ((double) list[3]["duration_beats"] - 1.0) < 0.1, "with a tempo the notes are beats and MIDI numbers");
    test::check (c.ok ("list_notes", { { "off_by_cents", 30 } })["notes"].size() == 4, "off_by_cents keeps the four that are 30 cents off or more");

    const auto curve = c.ok ("get_pitch_curve", { { "start_seconds", 2.4 }, { "length_seconds", 0.3 } });
    bool line = curve["rows"].size() >= 60;
    for (int i = 0; line && i < curve["rows"].size(); ++i) line = std::fabs ((double) curve["rows"][i][1] - 65.39) < 0.03;
    test::check (line && c.ok ("get_pitch_curve")["rows"].size() <= 400 && c.ok ("get_pitch_curve", { { "length_seconds", 0.1 } })["rows"][0][1].isVoid(), "the curve is the sung pitch, 400 rows at most, null where nothing is sung");
    const auto view = c.raw ("view_pitch", listen::object ({ { "start_seconds", 0.0 }, { "length_seconds", 4.0 } }));
    juce::MemoryOutputStream png;
    juce::Base64::convertFromBase64 (png, view["content"][1]["data"].toString());
    const auto image = juce::ImageFileFormat::loadFrom (png.getData(), png.getDataSize());
    test::check (view["content"][1]["type"].toString() == "image" && image.getWidth() == 1200 && ! view["content"][0]["text"].toString().contains ("base64"), "view_pitch is a picture of its own beside the text");
    if (const auto keep = juce::SystemStats::getEnvironmentVariable ("ORPHEUS_MCP_PNG", {}); keep.isNotEmpty()) juce::File (keep).replaceWithData (png.getData(), png.getDataSize());

    // ---- the harness: a claim rests on an answer, and an edit makes the answer stale; and the check of the audio
    {
        const auto evidenceOf = [] (const juce::var& r) { return r["content"][r["content"].size() - 1]["text"].toString().fromFirstOccurrenceOf ("evidence: ", false, false).upToFirstOccurrenceOf (" ", false, false); };
        const auto id = evidenceOf (c.raw ("describe_vocal", listen::object ({})));
        const auto verdict = [&] (const char* sentence, const juce::var& value)
        {
            juce::Array<juce::var> claims { listen::object ({ { "claim", sentence }, { "evidence", id }, { "path", "notes" }, { "value", value } }) };
            return c.ok ("check_claims", { { "claims", claims } })["claims"][0]["verdict"].toString();
        };
        test::check (id.startsWith ("E") && verdict ("The take has 9 notes", 9) == "confirmed" && verdict ("The take has 11 notes", 11) == "contradicted", "a true sentence about the take is confirmed and a wrong one contradicted (" + id.toStdString() + ")");
        const auto clean = c.ok ("check_stems");
        test::check ((int) clean["errors"] == 0 && (int) clean["warnings"] == 0, "the corrected audio of a clean take has no fault: " + juce::JSON::toString (clean["stems"][0]["findings"], true).toStdString());
        auto cut = voice.audio;
        const float half = 0.5f * *std::max_element (cut.begin(), cut.end());
        for (auto& v : cut) v = juce::jlimit (-half, half, v);
        for (size_t i = 40000; i < 40480; ++i) cut[i] = 0.0f;
        const auto faulty = folder.getChildFile ("faulty.wav");
        writeWav (faulty, cut, voice.rate);
        const auto found = juce::JSON::toString (c.ok ("check_stems", { { "files", juce::Array<juce::var> { faulty.getFullPathName() } } })["stems"][0]["findings"], true);
        test::check ((found.contains ("clipping") || found.contains ("flat_waveform")) && found.contains ("dropout"), "a take cut flat and broken off for 10 ms is found out: " + found.toStdString());
        c.ok ("correct_notes", { { "off_by_cents", 20 } });
        test::check (verdict ("The take has 9 notes", 9) == "stale", "after an edit the answer is stale, even when it would still be right");
        c.ok ("undo");

        // the same recording opened again: the edit number is the same, so only the count of openings tells them apart
        Client again;
        again.ok ("open_audio", { { "file", take.getFullPathName() } });
        const auto ofTake = evidenceOf (again.raw ("describe_vocal", listen::object ({})));
        const auto ofFile = evidenceOf (again.raw ("check_stems", listen::object ({ { "files", juce::Array<juce::var> { take.getFullPathName() } } })));
        again.server.session().output.applyGain (8.0f);
        const auto loud = again.ok ("check_stems")["stems"][0];
        const auto loudly = juce::JSON::toString (loud["findings"], true);
        test::check ((int) loud["format"]["bits"] == 24 && ! (bool) loud["format"]["float"] && ! loudly.contains ("over_full_scale") && (loudly.contains ("clipping") || loudly.contains ("flat_waveform")),
                     "corrected audio over full scale is checked as export_wav writes it, cut off: " + loudly.toStdString());
        again.ok ("open_audio", { { "file", take.getFullPathName() } });
        const auto claim = [] (const juce::String& evidence, const char* path, int value) { return listen::object ({ { "claim", "it holds" }, { "evidence", evidence }, { "path", path }, { "value", value } }); };
        const auto held = again.ok ("check_claims", { { "claims", juce::Array<juce::var> { claim (ofTake, "notes", 9), claim (ofFile, "stems.size", 1) } } })["claims"];
        test::check (held[0]["verdict"].toString() == "stale" && held[1]["verdict"].toString() == "confirmed", "opening a recording makes answers about the one before stale, and leaves a check of a file standing");
    }

    // ---- edits, and the result measured again
    auto& s = c.server.session();
    test::check ((double) c.ok ("measure_output")["error_cents"]["worst"] < 0.1, "before any edit the output is the plan");
    const auto fixed = c.ok ("correct_notes", { { "off_by_cents", 20 } });
    test::check ((int) fixed["changed"] == 6 && ! s.notes[2].edited() && ! s.notes[4].edited() && ! s.notes[7].edited(), "correct_notes leaves the three that are less than 20 cents off as sung");
    c.ok ("set_notes", { { "notes", numbers ({ 2 }) }, { "vibrato", 0.0 } });
    c.ok ("set_notes", { { "notes", numbers ({ 8 }) }, { "pitch", "D4" }, { "gain_db", -6.0 } });
    const auto after = c.ok ("measure_output");
    std::printf ("        %s\n", after["in_words"].toString().toRawUTF8());
    test::check ((double) after["error_cents"]["worst"] < 5.0, test::fmt ("tracked again, every note is where it was put (%.1f cents at worst)", (double) after["error_cents"]["worst"]));
    test::check (after["notes"][8]["measured"].toString().startsWith ("D4") && std::fabs ((double) after["notes"][8]["level_change_db"] + 6.0) < 0.7 && ! after["notes"][2].hasProperty ("vibrato") && after["notes"][6].hasProperty ("vibrato"),
                 "a note put on D4 6 dB down measures so, the flattened vibrato is gone and the other is still there");
    {
        juce::AudioBuffer<float> good; // a result that is not what was planned has to be found out
        good.makeCopyOf (s.output);
        s.output.makeCopyOf (s.source);
        const auto wrong = c.ok ("measure_output");
        test::check ((double) wrong["error_cents"]["worst"] > 150.0 && wrong["in_words"].toString().contains ("more than 10 ct"), "audio that does not follow the plan is reported as an error");
        s.output.makeCopyOf (good);
    }
    test::check (c.ok ("undo").isObject() && c.ok ("undo").isObject() && ! s.notes[2].edited() && c.ok ("redo").isObject() && s.notes[2].edited(), "each edit is one undo step");
    const auto key = c.ok ("set_key", { { "root", "Bb" }, { "scale", "minor pentatonic" }, { "a4_hz", 442.0 } });
    test::check (key["key"].toString() == "A# Minor Pentatonic" && std::fabs ((double) key["a4_hz"] - 442.0) < 0.01 && c.ok ("undo").isObject() && s.key.root == 0, "set_key reads flats and any scale, and undoes");

    // ---- which notes there are
    const auto cut = c.ok ("split_note", { { "at_seconds", 4.6 } });
    test::check (s.notes.size() == 10 && (int) cut["notes"][0]["note"] == 6 && c.ok ("merge_notes", { { "note", 6 } }).isObject() && s.notes.size() == 9, "a note is split and merged again");
    test::check (c.refused ("add_missed_note", { { "at_seconds", 0.1 } }, "No pitch") && c.refused ("add_missed_note", { { "at_seconds", 0.5 } }, "there already") && c.refused ("remove_added_notes", { { "notes", numbers ({ 1 }) } }, "found by the analysis"),
                 "no note is invented in silence, and a detected one is not taken away");

    // ---- refusals change nothing
    test::check (c.refused ("set_notes", { { "notes", numbers ({ 9 }) }, { "drift", 1 } }, "no note 9") && c.refused ("set_notes", { { "notes", numbers ({ 0 }) }, { "vibratto", 1 } }, "vibratto")
                     && c.refused ("set_notes", { { "notes", numbers ({ 0 }) }, { "vibrato", 3 } }, "from 0") && c.refused ("set_notes", { { "notes", numbers ({ 0 }) }, { "pitch", "H4" } }, "octave")
                     && c.refused ("set_notes", { { "notes", numbers ({ 0 }) }, { "pitch", "C8" } }, "two octaves") && c.refused ("set_notes", { { "notes", numbers ({ 0 }) } }, "Nothing to set")
                     && c.refused ("correct_notes", { { "amount", "all" } }, "type number") && c.refused ("correct_notes", { { "notes", numbers ({}) } }, "empty") && c.refused ("merge_notes", { { "note", 8 } }, "no note after")
                     && c.refused ("get_pitch_curve", { { "start_seconds", 99 } }, "after the end") && c.refused ("polish", {}, "Unknown tool"),
                 "a wrong number, name, range, note or type is refused with the reason, and nothing changes");

    {
        const auto before = s.notes;
        const auto answer = [&] (const juce::String& line) { std::istringstream in (line.toStdString() + "\n"); std::ostringstream out; c.server.run (in, out); return juce::String (out.str()); };
        const auto text = answer (R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"reset_notes","arguments":"{\"notes\":[5]}"}})");
        bool kept = before.size() == s.notes.size();
        for (size_t i = 0; kept && i < before.size(); ++i) kept = before[i].identicalTo (s.notes[i]);
        test::check (kept && text.contains ("must be an object"), "arguments that are not an object are refused, not read as none");
        test::check (answer (juce::String::repeatedString ("[", 100000)).contains ("-32700") && answer (R"({"jsonrpc":"2.0","id":1,"method":"ping"})").contains ("result"), "a line nested a hundred thousand deep is a parse error, and the server goes on");
        c.ok ("undo");
        const auto untouched = s.notes;
        c.ok ("reset_notes", { { "notes", numbers ({ 0 }) } });
        test::check (untouched[0].edited() || c.ok ("redo").isObject(), "resetting a note that is as sung is no step, so redo is still there");
        const auto place = folder.getChildFile ("empty.orpheus"), sound = folder.getChildFile ("empty.wav");
        place.createDirectory();
        sound.createDirectory();
        test::check (c.refused ("save_project", { { "file", place.getFullPathName() } }, "is a folder") && c.refused ("export_wav", { { "file", sound.getFullPathName() }, { "overwrite", true } }, "is a folder") && place.isDirectory() && sound.isDirectory(),
                     "a folder is never replaced by a file");
        juce::AudioBuffer<float> good;
        good.makeCopyOf (s.output);
        s.output.clear();
        const auto nothing = c.ok ("measure_output");
        test::check (nothing["in_words"].toString().startsWith ("No note could be measured") && ! nothing.hasProperty ("error_cents"), "a result without a pitch has no error in cents, not one of 0");
        s.output.makeCopyOf (good);
        auto broken = test::sing ({ { 0.3, 1.0, 62.0 } }, 2.0).audio;
        for (size_t i = 24000; i < 26000; i += 50) broken[i] = i % 100 == 0 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
        const auto spoilt = folder.getChildFile ("spoilt.wav");
        juce::MemoryOutputStream w; // a 32-bit float WAV by hand: the export is 24-bit and has no such samples
        const int bytes = (int) broken.size() * 4;
        w << "RIFF"; w.writeInt (36 + bytes); w << "WAVEfmt "; w.writeInt (16); w.writeShort (3); w.writeShort (1);
        w.writeInt (48000); w.writeInt (48000 * 4); w.writeShort (4); w.writeShort (32); w << "data"; w.writeInt (bytes);
        w.write (broken.data(), (size_t) bytes);
        spoilt.replaceWithData (w.getData(), w.getDataSize());
        juce::AudioBuffer<float> in;
        double rate = 0.0;
        juce::String error;
        bool finite = orpheus::Session::read (spoilt, in, rate, error);
        for (int i = 0; i < in.getNumSamples(); ++i) finite = finite && std::isfinite (in.getSample (0, i));
        test::check (finite && in.getNumSamples() > 0, "NaN and infinity in a float file are read as 0");
    }

    // ---- files
    const auto project = folder.getChildFile ("take.orpheus"), result = folder.getChildFile ("tuned.wav");
    test::check (c.refused ("open_audio", { { "file", take.getFullPathName() } }, "not saved") && c.refused ("export_wav", { { "file", take.getFullPathName() } }, "never written over")
                     && c.refused ("export_wav", { { "file", folder.getChildFile ("sub/../take.wav").getFullPathName() }, { "overwrite", true } }, "never written over"),
                 "unsaved edits are not dropped, and the recording is never written over");
    test::check (c.ok ("save_project", { { "file", project.getFullPathName() } }).isObject() && ! s.dirty() && c.ok ("save_project").isObject(), "a project is saved, and again without naming it");
    test::check (c.ok ("export_wav", { { "file", result.getFullPathName() } }).isObject() && c.refused ("export_wav", { { "file", result.getFullPathName() } }, "exists") && c.ok ("export_wav", { { "file", result.getFullPathName() }, { "overwrite", true } }).isObject(),
                 "the WAV is written, and written over only when told to");
    const auto notes = s.notes;
    Client other;
    test::check (other.ok ("open_project", { { "file", project.getFullPathName() } }).isObject() && other.server.session().notes.size() == notes.size() && std::fabs (other.server.session().notes[5].target - notes[5].target) < 1e-4f, "another server opens the project with its edits");
    const auto exported = other.ok ("open_audio", { { "file", result.getFullPathName() } });
    test::check ((double) exported["sung_off_scale_cents"]["mean_absolute"] < 9.0, test::fmt ("the exported file, opened as a take, is %.1f cents off on average", (double) exported["sung_off_scale_cents"]["mean_absolute"]));
    const auto wrongFile = folder.getChildFile ("other.wav");
    writeWav (wrongFile, test::sing ({ { 0.3, 1.0, 62.0 } }, 7.0).audio, 48000.0);
    test::check (other.refused ("open_project", { { "file", project.getFullPathName() }, { "audio", wrongFile.getFullPathName() } }, "not the recording") && other.server.session().file == result, "a project does not open on another recording, and the open one stays");
    folder.deleteRecursively();
}
