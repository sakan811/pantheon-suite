// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

// [127] What the server makes it can also show, change and delete: MIDI clips, notes, controllers, automation lanes, markers, scenes, instruments
// and missing files. Each edit is one undo step, has a dry run that changes nothing, and a refusal says why and changes nothing.
namespace crudcheck
{
using insertcheck::prepare;
using olympus::Editor;
using olympus::Session;

struct Rig
{
    Session s;
    Editor ed { s };
    juce::String err;
    std::unique_ptr<olympus::McpServer> server;

    Rig() { prepare (s); }
    void serve() { server = std::make_unique<olympus::McpServer> (s); }
    juce::var call (const char* tool, const juce::String& args) { return toolCall (*server, tool, args); }
    // The project as it would be saved: what a dry run, a refusal and an undo must leave as it was.
    juce::String state() const { return s.toXml (juce::File())->toString(); }

    // The call changes the session; its dry run says so and changes nothing; one undo puts back the project as it was, and the call is made again.
    juce::var edit (const char* tool, const juce::String& args)
    {
        const auto before = state();
        const auto dry = call (tool, args.dropLastCharacters (1) + ",\"dry_run\":true}");
        const bool tried = ! (bool) dry["isError"] && (bool) toolJson (dry)["dry_run"] && (bool) toolJson (dry)["would_change"] && state() == before;
        const auto first = call (tool, args);
        const auto after = state();
        const bool changed = ! (bool) first["isError"] && after != before;
        call ("undo", "{}");
        const bool undone = state() == before;
        const auto again = call (tool, args);
        test::check (tried && changed && undone && state() == after,
                     (juce::String (tool) + ": a dry run changes nothing, the call is one undo step" + (tried && changed && undone ? "" : " | dry " + toolText (dry).substring (0, 200) + " | " + toolText (first).substring (0, 200)
                      + " | " + juce::String ((int) tried) + juce::String ((int) changed) + juce::String ((int) undone))).toStdString());
        return toolJson (again);
    }

    void refuses (const char* tool, const juce::String& args, const juce::String& needle)
    {
        const auto before = state();
        const bool wasDirty = s.dirty, could = (bool) toolJson (call ("batch", "{\"dry_run\":true,\"calls\":[{\"tool\":\"list_scenes\"}]}"))["can_undo"];
        const auto r = call (tool, args);
        const bool can = (bool) toolJson (call ("batch", "{\"dry_run\":true,\"calls\":[{\"tool\":\"list_scenes\"}]}"))["can_undo"];
        test::check ((bool) r["isError"] && toolText (r).contains (needle) && state() == before && s.dirty == wasDirty && can == could && r["structuredContent"]["fix"].toString().isNotEmpty(),
                     (juce::String (tool) + " refuses " + args.substring (0, 90) + ": " + toolText (r).substring (0, 150)).toStdString());
    }
};

inline bool near (double a, double b) { return std::abs (a - b) < 1.0e-6; }

// M1: a MIDI clip made, moved, resized, renamed, muted and deleted.
inline void midiClips()
{
    Rig r;
    auto& s = r.s;
    r.ed.addTrack (insertcheck::dc ("crud", 0.25f), "Audio", r.err);
    r.ed.addMidiTrack ("Keys");
    r.ed.addMidiTrack ("Bass");
    r.serve();
    const auto clips = [&s] (int t) -> std::vector<olympus::MidiClip>& { return s.tracks[(size_t) t]->midiClips; };

    const auto made = r.edit ("add_midi_clip", "{\"track\":\"Keys\",\"name\":\"Verse\",\"start_beats\":2,\"length_beats\":8}");
    test::check ((int) made["clip"] == 0 && made["kind"].toString() == "midi" && clips (1).size() == 1 && clips (1)[0].name == "Verse" && clips (1)[0].start == 48000 && clips (1)[0].length == 192000,
                 "a clip of 8 beats at beat 2 (120 bpm, 48 kHz): samples 48000 to 240000");
    const auto bar = r.edit ("add_midi_clip", "{\"track\":1}");
    test::check ((int) bar["clip"] == 1 && clips (1)[1].start == 0 && clips (1)[1].length == 96000, "with no place and no length: one bar at 0");
    r.refuses ("add_midi_clip", "{\"track\":0}", "is not a MIDI track");
    r.refuses ("add_midi_clip", "{\"track\":1,\"length_beats\":0}", "'length_beats'");
    r.refuses ("add_midi_clip", "{\"track\":1,\"length_beats\":4,\"length_seconds\":1}", "not both");
    r.refuses ("add_midi_clip", "{\"track\":1,\"start_beats\":-1}", "0 or more");
    s.tracks[1]->frozen = true;
    r.refuses ("add_midi_clip", "{\"track\":1}", "is frozen");
    s.tracks[1]->frozen = false;

    r.call ("add_notes", "{\"track\":1,\"clip\":0,\"notes\":[{\"start_beats\":0,\"duration_beats\":1,\"pitch\":60},{\"start_beats\":3,\"duration_beats\":1,\"pitch\":64}]}");
    r.edit ("move_clip", "{\"track\":1,\"clip\":0,\"start_beats\":4}");
    test::check (clips (1)[0].start == 96000 && clips (1)[0].length == 192000 && clips (1)[0].notes.size() == 2, "moved to beat 4, with its notes");
    r.edit ("trim_clip", "{\"track\":1,\"clip\":0,\"end_beats\":10}");
    test::check (clips (1)[0].start == 96000 && clips (1)[0].end() == 240000, "its right edge at beat 10");
    r.edit ("trim_clip", "{\"track\":1,\"clip\":0,\"start_beats\":6,\"end_beats\":20}");
    test::check (clips (1)[0].start == 144000 && clips (1)[0].end() == 480000 && clips (1)[0].notes.size() == 1 && near (clips (1)[0].notes[0].startBeat, 1.0), "both edges, beats 6 to 20: the note at beat 7 stays there, the one before the edge goes");
    r.edit ("trim_clip", "{\"track\":1,\"clip\":0,\"start_beats\":0,\"end_beats\":5}");
    test::check (clips (1)[0].start == 0 && clips (1)[0].end() == 120000, "to a place wholly before the old one");
    r.refuses ("trim_clip", "{\"track\":1,\"clip\":0,\"start_beats\":5}", "before the clip's end");
    r.refuses ("trim_clip", "{\"track\":1,\"clip\":9,\"start_beats\":1}", "No MIDI clip 9");
    r.edit ("set_clip", "{\"track\":1,\"clip\":0,\"name\":\"Chorus\",\"mute\":true,\"lock\":\"beats\"}");
    test::check (clips (1)[0].name == "Chorus" && clips (1)[0].mute && clips (1)[0].beatLocked, "renamed, muted and locked in one step");
    test::check (toolJson (r.call ("project_info", "{}"))["tracks"][1]["midi_clips"][0]["lock"].toString() == "beats", "project_info says a MIDI clip's lock");
    r.refuses ("set_clip", "{\"track\":1,\"clip\":0,\"name\":\" \"}", "name is empty");
    r.refuses ("set_clip", "{\"track\":1,\"clip\":0,\"mute\":1}", "'mute'");
    r.refuses ("set_clip", "{\"track\":1,\"clip\":0,\"mute\":false,\"gain_db\":-3}", "only 'lock', 'mute' and 'name'");
    r.edit ("move_clip", "{\"track\":1,\"clip\":0,\"to_track\":\"Bass\",\"start_beats\":8}");
    test::check (clips (1).size() == 1 && clips (2).size() == 1 && clips (2)[0].name == "Chorus" && clips (2)[0].start == 192000, "moved to the other MIDI track");
    r.refuses ("move_clip", "{\"track\":2,\"clip\":0,\"to_track\":0,\"start_beats\":0}", "not a MIDI track");
    r.refuses ("move_clip", "{\"track\":2,\"clip\":0,\"start_beats\":0,\"ripple\":true}", "takes no ripple");
    r.refuses ("move_clip", "{\"track\":2,\"clip\":1.5,\"start_beats\":0}", "whole number");
    r.edit ("delete_clip", "{\"track\":2,\"clip\":0}");
    test::check (clips (2).empty(), "deleted");
    r.refuses ("delete_clip", "{\"track\":2,\"clip\":0}", "No MIDI clip 0");
    r.refuses ("delete_clip", "{\"track\":2,\"clip\":-1}", "0 or more");

    // an audio clip on a MIDI track is still the one a call without 'kind' means, as before
    r.call ("add_clip", "{\"track\":1,\"file\":\"" + insertcheck::dc ("crud", 0.25f).getFullPathName() + "\"}");
    r.call ("move_clip", "{\"track\":1,\"clip\":0,\"start_seconds\":2}");
    test::check (s.tracks[1]->clips.size() == 1 && s.tracks[1]->clips[0].start == 96000 && clips (1)[0].start == 0, "on a MIDI track that holds an audio clip, move_clip moves that one");
    r.call ("move_clip", "{\"track\":1,\"clip\":0,\"kind\":\"midi\",\"start_seconds\":1}");
    test::check (s.tracks[1]->clips[0].start == 96000 && clips (1)[0].start == 48000, "and the MIDI clip with kind midi");
    r.refuses ("delete_clip", "{\"track\":1,\"clip\":0,\"kind\":\"notes\"}", "'kind'");
}

// M2: notes deleted by index, controllers emptied, and more than 500 of them read in pages.
inline void notesAndControllers()
{
    Rig r;
    const int k = r.ed.addMidiTrack ("Keys");
    r.ed.addMidiClip (k, 0, 960000, "A", r.err);
    for (int i = 0; i < 5; ++i) r.ed.addMidiNote (k, 0, i, 0.5, 60 + i, 100, r.err);
    std::vector<olympus::MidiController> many;
    for (int i = 0; i < 1203; ++i) { olympus::MidiController c; c.beat = i * 0.01; c.number = 1; c.value = i % 128; many.push_back (c); }
    r.ed.setMidiControllers (k, 0, many, {}, r.err);
    r.serve();
    const auto clip = [&r]() -> olympus::MidiClip& { return r.s.tracks[0]->midiClips[0]; };   // a dry run builds the tracks again

    const auto gone = r.edit ("delete_notes", "{\"track\":0,\"clip\":0,\"indices\":[3,0,3]}");
    test::check ((int) gone["deleted"] == 2 && (int) gone["note_count"] == 3 && clip().notes.size() == 3 && clip().notes[0].pitch == 61 && clip().notes[1].pitch == 62 && clip().notes[2].pitch == 64, "notes 0 and 3 go, the others keep their order");
    r.refuses ("delete_notes", "{\"track\":0,\"clip\":0,\"indices\":[0,3]}", "No note 3");
    r.refuses ("delete_notes", "{\"track\":0,\"clip\":0,\"indices\":[0.5]}", "whole numbers");
    r.refuses ("delete_notes", "{\"track\":0,\"clip\":0,\"indices\":[]}", "at least one");
    r.refuses ("delete_notes", "{\"track\":0,\"clip\":2,\"indices\":[0]}", "No MIDI clip 2");
    juce::String tooMany ("0");
    for (int i = 0; i < olympus::limits::kNotesDeletedPerCall; ++i) tooMany << ",0";
    r.refuses ("delete_notes", "{\"track\":0,\"clip\":0,\"indices\":[" + tooMany + "]}", "At most 2000");

    const auto page = [&r] (const juce::String& more) { return toolJson (r.call ("describe_midi", "{\"track\":0,\"clip\":0" + more + "}"))["clips"][0]; };
    const auto first = page ({}), second = page (",\"controller_offset\":500"), last = page (",\"controller_offset\":1000,\"controller_limit\":500"), whole = page (",\"controller_limit\":2000");
    test::check (first["controllers"].size() == 500 && (bool) first["controllers_truncated"] && (int) first["controller_count"] == 1203 && second["controllers"].size() == 500 && last["controllers"].size() == 203
                     && ! (bool) last["controllers_truncated"] && whole["controllers"].size() == 1203,
                 "1203 controllers: 500, 500 and 203 in pages of 500, or all at once");
    test::check (near (second["controllers"][0]["beat"], 5.0) && near (last["controllers"][202]["beat"], 12.02), "each page goes on where the one before ended");
    r.refuses ("describe_midi", "{\"track\":0,\"controller_offset\":-1}", "'controller_offset'");
    r.refuses ("describe_midi", "{\"track\":0,\"controller_limit\":2001}", "1 to 2000");
    const auto cleared = r.edit ("add_controllers", "{\"track\":0,\"clip\":0,\"clear\":true}");
    test::check (clip().controllers.empty() && (int) cleared["removed"] == 1203 && clip().notes.size() == 3, "clear with no controllers empties them and leaves the notes");
    r.refuses ("add_controllers", "{\"track\":0,\"clip\":0,\"controllers\":[]}", "at least one entry");
    r.refuses ("add_controllers", "{\"track\":0,\"clip\":4,\"clear\":true}", "No MIDI clip 4");
}

// M3: automation lanes read, replaced, switched and deleted.
inline void automation()
{
    Rig r;
    r.ed.addTrack (insertcheck::dc ("crud", 0.25f), "Audio", r.err);
    r.ed.addPlugin (0, "Test Gain", -1, r.err);
    for (int i = 0; i < 700; ++i) r.ed.addAutomationPoint (0, "plugin:0:0", i * 100, 0.5f, olympus::AutoCurveType::Linear, r.err);
    r.serve();
    const auto lanes = [&r]() -> std::vector<olympus::AutomationLane>& { return r.s.tracks[0]->automation; };   // a dry run builds the tracks again

    const auto set = r.edit ("set_automation", "{\"track\":0,\"target\":\"volume\",\"points\":[{\"at_seconds\":1,\"db\":-6,\"curve\":\"smooth\"},{\"at_seconds\":0,\"value\":0.25,\"curve\":\"step\"}]}");
    test::check ((int) set["point_count"] == 2 && lanes().size() == 2 && lanes()[1].points.size() == 2 && lanes()[1].points[0].sample == 0 && lanes()[1].points[1].sample == 48000
                     && lanes()[1].points[0].curve == olympus::AutoCurveType::Step && std::abs (olympus::autoNormToDb (lanes()[1].points[1].value) + 6.0f) < 1.0e-4f,
                 "a lane is made of two points, in time order, one of them given in dB");
    const auto all = toolJson (r.call ("get_automation", "{\"track\":0}"));
    test::check ((int) all["lane_count"] == 2 && all["lanes"][0]["target"].toString() == "plugin:0:0" && all["lanes"][0]["name"].toString().startsWith ("Test Gain: ") && (int) all["lanes"][0]["point_count"] == 700
                     && all["lanes"][0]["points"].size() == 500 && (bool) all["lanes"][0]["truncated"] && all["lanes"][1]["points"].size() == 0 && (bool) all["lanes"][1]["truncated"],
                 "get_automation lists both lanes, 500 points in all, and says which are cut");
    const auto rest = toolJson (r.call ("get_automation", "{\"track\":0,\"target\":\"plugin:0:0\",\"offset\":500}"))["lanes"][0];
    test::check (rest["points"].size() == 200 && ! (bool) rest["truncated"] && (int) rest["points"][0][0] == 500 && near (rest["points"][0][1], 50000.0 / 48000.0), "the rest of a lane with 'target' and 'offset'");
    const auto volume = toolJson (r.call ("get_automation", "{\"track\":0,\"target\":\"volume\"}"))["lanes"][0];
    test::check (volume["mode"].toString() == "read" && (bool) volume["enabled"] && near (volume["points"][1][2], 2.0) && volume["points"][1][4].toString() == "smooth" && std::abs ((double) volume["points"][1][5] + 6.0) < 1.0e-4,
                 "a volume point: beat 2, smooth, -6 dB");

    r.edit ("set_automation", "{\"track\":0,\"target\":\"volume\",\"enabled\":false}");
    test::check (! lanes()[1].enabled && lanes()[1].points.size() == 2, "switched off, its points kept");
    r.edit ("set_automation", "{\"track\":0,\"target\":\"volume\",\"enabled\":true,\"points\":[{\"at_beats\":4,\"value\":1}]}");
    test::check (lanes()[1].enabled && lanes()[1].points.size() == 1 && lanes()[1].points[0].sample == 96000, "on again with other points, one step");
    r.edit ("set_automation", "{\"track\":0,\"target\":\"pan\",\"points\":[{\"at_seconds\":0,\"pan\":-1}]}");
    test::check (lanes().size() == 3 && lanes()[2].points[0].value == 0.0f, "a pan of -1 is the value 0");
    const auto deleted = r.edit ("set_automation", "{\"track\":0,\"target\":\"volume\",\"delete\":true}");
    test::check ((int) deleted["lane_count"] == 2 && lanes().size() == 2 && lanes()[1].targetId == "pan", "a lane deleted, the others stay");

    r.refuses ("set_automation", "{\"track\":0,\"target\":\"volume\",\"delete\":true}", "No automation lane 'volume'");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"volume\",\"enabled\":true}", "No automation lane 'volume'");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"plugin:4:0\",\"points\":[]}", "No plugin 4");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"plugin:0:999\",\"points\":[]}", "no parameter 999");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"loudness\",\"points\":[]}", "Invalid automation target");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"pan\",\"points\":[{\"at_seconds\":0,\"value\":0.5},{\"at_seconds\":1,\"value\":1.5}]}", "Point 1:");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"pan\",\"points\":[{\"at_seconds\":0,\"db\":-3}]}", "Point 0:");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"pan\",\"points\":[{\"value\":0.5}]}", "at_seconds");
    r.refuses ("set_automation", "{\"track\":0,\"target\":\"pan\"}", "Give 'points'");
    r.refuses ("get_automation", "{\"track\":0,\"target\":\"volume\"}", "No automation lane");
    r.refuses ("get_automation", "{\"track\":0,\"limit\":0}", "1 to 2000");
    r.refuses ("get_automation", "{\"track\":0,\"offset\":5}", "needs 'target'");
}

// M4: markers and scenes. M5: a MIDI track's instrument.
inline void markersScenesInstrument()
{
    Rig r;
    r.ed.addMidiTrack ("Keys");
    r.s.adoptRate (48000.0, r.err);
    r.ed.addMarker ("A", 0);
    r.ed.addMarker ("B", 48000);
    r.ed.addMarker ("C", 96000);
    r.ed.saveScene ("Loud", false, r.err);
    r.ed.saveScene ("Quiet", false, r.err);
    r.serve();
    auto& m = r.s.markers;
    const auto moved = r.edit ("set_marker", "{\"marker\":0,\"at_beats\":3,\"name\":\"Drop\",\"lock\":\"beats\"}");
    test::check ((int) moved["marker"] == 1 && m[0].name == "B" && m[1].name == "Drop" && m[1].start == 72000 && m[1].beatLocked && m[2].name == "C" && near (moved["at"]["seconds"], 1.5) && moved["lock"].toString() == "beats",
                 "moved past another marker, renamed and locked in one step; the answer has its new number");
    r.edit ("set_marker", "{\"marker\":1,\"lock\":\"samples\",\"at_seconds\":1.50001}");
    test::check (! m[1].beatLocked && m[1].start == 72000, "unlocked");
    r.refuses ("set_marker", "{\"marker\":3,\"name\":\"X\"}", "No marker 3");
    r.refuses ("set_marker", "{\"marker\":0.5,\"name\":\"X\"}", "whole number");
    r.refuses ("set_marker", "{\"marker\":0}", "at least one of");
    r.refuses ("set_marker", "{\"marker\":0,\"at_seconds\":3,\"name\":\" \"}", "'name'");
    r.refuses ("set_marker", "{\"marker\":0,\"at_seconds\":3,\"lock\":\"bars\"}", "'lock'");

    r.edit ("rename_scene", "{\"scene\":\"loud\",\"new_name\":\"Chorus\"}");
    test::check (r.s.scenes.size() == 2 && r.s.scenes[0]->name == "Chorus" && r.s.scenes[1]->name == "Quiet", "a scene renamed, in its place");
    r.edit ("rename_scene", "{\"scene\":\"Chorus\",\"new_name\":\"CHORUS\"}");
    r.refuses ("rename_scene", "{\"scene\":\"CHORUS\",\"new_name\":\"quiet\"}", "exists");
    r.refuses ("rename_scene", "{\"scene\":\"Loud\",\"new_name\":\"X\"}", "No scene named");
    r.refuses ("rename_scene", "{\"scene\":\"Quiet\",\"new_name\":\" \"}", "needs a name");

    const auto one = r.edit ("set_instrument", "{\"track\":0,\"plugin\":\"Test Note\"}");
    test::check (r.s.tracks[0]->instrument != nullptr && r.s.tracks[0]->instrument->plugin == "Test Note" && (int) one["automation_lanes_removed"] == 0, "an instrument is set");
    r.call ("set_automation", "{\"track\":0,\"target\":\"plugin:-1:0\",\"points\":[{\"at_seconds\":0,\"value\":0.5}]}");
    r.call ("set_automation", "{\"track\":0,\"target\":\"volume\",\"points\":[{\"at_seconds\":0,\"value\":0.5}]}");
    r.edit ("bypass_plugin", "{\"track\":0,\"slot\":\"instrument\",\"bypass\":true}");
    test::check (r.s.tracks[0]->instrument->bypass, "bypassed");
    const auto two = r.edit ("set_instrument", "{\"track\":0,\"plugin\":\"Test Gain\"}");
    test::check (r.s.tracks[0]->instrument->plugin == "Test Gain" && (int) two["automation_lanes_removed"] == 1 && r.s.tracks[0]->automation.size() == 1, "another one: the answer says 1 lane went with the first, the volume's stays");
    r.call ("set_automation", "{\"track\":0,\"target\":\"plugin:-1:0\",\"points\":[{\"at_seconds\":0,\"value\":0.5}]}");
    const auto none = r.edit ("remove_plugin", "{\"track\":0,\"slot\":-1}");
    test::check (r.s.tracks[0]->instrument == nullptr && (int) none["automation_lanes_removed"] == 1, "removed, with its lane");
    r.refuses ("set_instrument", "{\"track\":0,\"plugin\":\"nothing\"}", "No plugin called");
    r.ed.addEmptyTrack ("Audio");
    r.refuses ("set_instrument", "{\"track\":1,\"plugin\":\"Test Note\"}", "not a MIDI track");
}

// M6: clips duplicated, a missing file replaced.
inline void copiesAndFiles()
{
    const auto folder = tempFolder().getChildFile ("crud-relink");
    folder.createDirectory();
    const auto gone = folder.getChildFile ("gone.wav"), found = folder.getChildFile ("found.wav");
    insertcheck::dc ("crud", 0.25f).copyFileTo (gone);
    insertcheck::dc ("crud", 0.25f).copyFileTo (found);
    const auto project = folder.getChildFile ("song.olympus");
    {
        Rig r;
        r.ed.addTrack (gone, "Audio", r.err);
        r.ed.addMidiTrack ("Keys");
        r.ed.addMidiClip (1, 24000, 48000, "Riff", r.err);
        r.ed.addMidiNote (1, 0, 0.5, 0.5, 67, 90, r.err);
        r.serve();
        const auto a = r.edit ("duplicate_clip", "{\"track\":0,\"clip\":0}");
        test::check ((int) a["clip"] == 1 && r.s.tracks[0]->clips.size() == 2 && r.s.tracks[0]->clips[1].start == 48000, "an audio clip's copy starts at its end");
        const auto b = r.edit ("duplicate_clip", "{\"track\":1,\"clip\":0}");
        const auto& c = r.s.tracks[1]->midiClips;
        test::check ((int) b["clip"] == 1 && c.size() == 2 && c[1].start == 72000 && c[1].length == 48000 && c[1].name == "Riff" && c[1].notes.size() == 1 && c[1].notes[0].pitch == 67, "and a MIDI clip's, with its notes");
        r.refuses ("duplicate_clip", "{\"track\":1,\"clip\":2}", "No MIDI clip 2");
        r.refuses ("duplicate_clip", "{\"track\":0,\"clip\":2}", "No clip 2");
        r.refuses ("relink_clip", "{\"track\":0,\"clip\":0,\"file\":\"" + found.getFullPathName() + "\"}", "has its audio");
        test::check (r.s.save (project, r.err), "(saved)");
    }
    gone.deleteFile();
    Rig r;
    test::check (r.s.load (project, r.err) && r.s.tracks[0]->clips[0].audio == nullptr, "(the project opens with its file missing)");
    r.serve();
    r.refuses ("relink_clip", "{\"track\":0,\"clip\":0,\"file\":\"" + folder.getChildFile ("nope.wav").getFullPathName() + "\"}", "could not be found");
    r.refuses ("relink_clip", "{\"track\":0,\"clip\":7,\"file\":\"" + found.getFullPathName() + "\"}", "No clip 7");
    r.refuses ("relink_clip", "{\"track\":0,\"clip\":0}", "Give 'file'");
    const auto n = r.edit ("relink_clip", "{\"track\":0,\"clip\":0,\"file\":\"" + found.getFullPathName() + "\"}");
    const auto& clips = r.s.tracks[0]->clips;
    test::check ((int) n["relinked"] == 2 && clips[0].audio != nullptr && clips[0].file == found && clips[1].audio != nullptr && clips[1].start == 48000, "both clips of the missing file play the other one, in their places");
}

// A note that an edit takes away while it sounds ends, whatever the edit is and by UNDO and REDO of it; one that the edit leaves sounding is not touched.
inline void editedWhileItSounds()
{
    using Refs = std::vector<std::pair<int, int>>;
    std::function<void (int)> play; // so many blocks, in the middle of an edit
    const auto run = [&play] (const std::string& what, int expected, const std::function<void (Rig&, int)>& act, bool rebuilds = false)
    {
        Rig r;
        auto& s = r.s;
        const int k = r.ed.addMidiTrack ("Keys");
        r.ed.addMidiClip (k, 0, 960000, "Held", r.err);
        r.ed.addMidiNote (k, 0, 0.0, 30.0, 60, 100, r.err);
        r.ed.addMidiClip (k, 1960000, 96000, "Other", r.err);
        r.ed.setTrackInstrument (k, "Test Note", r.err);
        {
            const juce::ScopedLock sl (s.lock);
            s.tracks[(size_t) k]->midiClips[0].controllers.push_back ({ 0.0, MidiController::Kind::Cc, 64, 127, 1 });
        }
        auto* plugin = dynamic_cast<insertcheck::NotePlugin*> (s.tracks[(size_t) k]->instrument->instance.get());
        juce::AudioBuffer<float> block (2, 512);
        juce::int64 at = 0;
        const auto blocks = [&] (int n) { while (n-- > 0) { block.clear(); s.processBlock (block, at); at += 512; } };
        const auto restart = [&] { at = 0; s.requestDelayClear (true); blocks (4); };
        restart();
        const int before = plugin->held, started = plugin->started;
        play = blocks;
        act (r, k);
        blocks (4);
        test::check (before == 1 && plugin->held == expected && plugin->started == started, what + test::fmt (" while its note sounds: held %d -> %d, struck again %d", before, plugin->held, plugin->started - started) + " " + r.err.toStdString());
        if (expected != 0 || rebuilds) return; // UNDO of a structural step makes the tracks and their plugins anew, so nothing sounds after it (and `plugin` is gone)
        r.ed.undo();
        restart();
        const int again = plugin->held;
        r.ed.redo();
        blocks (4);
        test::check (again == 1 && plugin->held == 0, "... and REDO of it ends the note too");
    };
    const auto pedal = [] (Rig& r, int k) { return dynamic_cast<insertcheck::NotePlugin*> (r.s.tracks[(size_t) k]->instrument->instance.get())->pedal; };
    int pedalBefore = -1;
    run ("a clip cut", 0, [&] (Rig& r, int k) { pedalBefore = pedal (r, k); r.ed.cutClips (Refs {}, Refs { { k, 0 } }, r.err); });
    test::check (pedalBefore == 127, "(its pedal was down)");
    run ("two clips deleted at once", 0, [] (Rig& r, int k) { r.ed.deleteClips (Refs {}, Refs { { k, 0 }, { k, 1 } }, r.err); });
    run ("a clip moved away", 0, [] (Rig& r, int k) { r.ed.moveMidiClip (k, 0, 3000000, r.err); });
    run ("a clip moved to another track", 0, [] (Rig& r, int k) { r.ed.moveMidiClipToTrack (k, 0, r.ed.addMidiTrack ("Two"), 3000000, r.err); });
    run ("a clip shortened to before the playhead", 0, [] (Rig& r, int k) { r.ed.resizeMidiClip (k, 0, 1000, r.err); });
    run ("a clip's start moved past the playhead", 0, [] (Rig& r, int k) { r.ed.resizeMidiClipStart (k, 0, 480000, r.err); });
    run ("a note deleted", 0, [] (Rig& r, int k) { r.ed.deleteMidiNote (k, 0, 0, r.err); });
    run ("notes deleted", 0, [] (Rig& r, int k) { int n = 0; r.ed.deleteMidiNotes (k, 0, { 0 }, n, r.err); });
    run ("a note transposed", 0, [] (Rig& r, int k) { r.ed.moveMidiNote (k, 0, 0, 0.0, 64, r.err); });
    run ("a playlist switched", 0, [] (Rig& r, int k) { r.ed.newPlaylist (k, "B", false, r.err); });
    run ("a clip dragged past the playhead", 0, [&] (Rig& r, int k)
         {
             Editor::Gesture drag (r.ed, "Move MIDI clip");
             for (const juce::int64 to : { 512, 1024, 3000000 }) { r.ed.moveMidiClip (k, 0, to, r.err); play (1); }
         });
    run ("a note shortened by the tempo of an imported file", 0, [&] (Rig& r, int k)
         {
             r.ed.resizeMidiClip (k, 0, 6000, r.err); // to 0.25 beats; at 240 BPM it ends at 3000, before the playhead
             play (4);
             const auto fast = tempFolder().getChildFile ("crud-fast.mid");
             {
                 juce::MidiMessageSequence notes;
                 notes.addEvent (juce::MidiMessage::tempoMetaEvent (250000), 0.0);
                 notes.addEvent (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100), 9600.0);
                 notes.addEvent (juce::MidiMessage::noteOff (1, 72), 10560.0);
                 notes.updateMatchedPairs();
                 juce::MidiFile file;
                 file.setTicksPerQuarterNote (960);
                 file.addTrack (notes);
                 fast.deleteFile();
                 juce::FileOutputStream out (fast);
                 file.writeTo (out);
             }
             test::check (r.ed.importMidiFile (fast, 0, k, true, r.err), "(imported) " + r.err.toStdString());
         }, true);
    run ("a clip made longer", 1, [] (Rig& r, int k) { r.ed.resizeMidiClip (k, 0, 1200000, r.err); });
    run ("a clip renamed", 1, [] (Rig& r, int k) { r.ed.renameMidiClip (k, 0, "New", r.err); });
    run ("the other clip deleted", 1, [] (Rig& r, int k) { r.ed.deleteMidiClip (k, 1, r.err); });

    // UNDO of an edit whose note has started since
    {
        Rig u;
        const int t = u.ed.addMidiTrack ("Keys");
        u.ed.addMidiClip (t, 0, 960000, "Clip", u.err);
        u.ed.setTrackInstrument (t, "Test Note", u.err);
        u.ed.addMidiNote (t, 0, 0.05, 30.0, 60, 100, u.err);
        auto* plugin = dynamic_cast<insertcheck::NotePlugin*> (u.s.tracks[(size_t) t]->instrument->instance.get());
        juce::AudioBuffer<float> audio (2, 512);
        juce::int64 pos = 0;
        const auto blocks = [&] (int n) { while (n-- > 0) { audio.clear(); u.s.processBlock (audio, pos); pos += 512; } };
        blocks (6);
        const int sounding = plugin->held;
        u.ed.undo();
        blocks (1);
        test::check (sounding == 1 && plugin->held == 0 && u.s.tracks[(size_t) t]->midiClips[0].notes.empty(), "UNDO of a note that sounds by now ends it");
    }

    // the pedal goes up with the clip that held it down
    Rig r;
    const int k = r.ed.addMidiTrack ("Keys");
    r.ed.addMidiClip (k, 0, 960000, "Held", r.err);
    r.ed.setTrackInstrument (k, "Test Note", r.err);
    {
        const juce::ScopedLock sl (r.s.lock);
        r.s.tracks[(size_t) k]->midiClips[0].controllers.push_back ({ 0.0, MidiController::Kind::Cc, 64, 127, 1 });
    }
    juce::AudioBuffer<float> block (2, 512);
    juce::int64 at = 0;
    for (int i = 0; i < 4; ++i, at += 512) { block.clear(); r.s.processBlock (block, at); }
    const int down = pedal (r, k);
    r.ed.cutClips (Refs {}, Refs { { k, 0 } }, r.err);
    block.clear();
    r.s.processBlock (block, at);
    test::check (down == 127 && pedal (r, k) == 0, test::fmt ("a clip cut lets go of its pedal (%d -> %d)", down, pedal (r, k)));
}

// What is held live on a track (a key, the pedal, the wheel) outlives an edit of its clips; an edit taken back within a block strikes nothing again; and an edit
// reads the MIDI clips of its own track only.
inline void editedWhileKeysAreHeld()
{
    using Refs = std::vector<std::pair<int, int>>;
    struct Playing : Rig
    {
        Playing()
        {
            k = ed.addMidiTrack ("Keys");
            ed.addMidiClip (k, 0, 960000, "Held", err);
            ed.addMidiNote (k, 0, 0.0, 30.0, 60, 100, err);
            ed.setTrackInstrument (k, "Test Note", err);
            const juce::ScopedLock sl (s.lock);
            auto& t = *s.tracks[(size_t) k];
            t.armed = true;
            t.midiClips[0].controllers.push_back ({ 0.0, MidiController::Kind::Cc, 64, 127, 1 });
            t.midiClips[0].controllers.push_back ({ 0.0, MidiController::Kind::Bend, 0, 3000, 1 });
            plugin = dynamic_cast<insertcheck::NotePlugin*> (t.instrument->instance.get());
        }
        void blocks (int n) { while (n-- > 0) { block.clear(); s.processBlock (block, at); at += 512; } }
        void live (int status, int d1, int d2) { s.liveMidiFifo.push ((std::uint8_t) status, (std::uint8_t) d1, (std::uint8_t) d2, 0); }
        int k = 0;
        juce::int64 at = 0;
        juce::AudioBuffer<float> block { 2, 512 };
        insertcheck::NotePlugin* plugin = nullptr;
    };
    {
        Playing r;
        r.blocks (4);
        r.live (0x90, 60, 100);
        r.live (0xB0, 64, 90);
        r.live (0xE0, 0, 72);   // +1024
        r.blocks (1);
        const int held = r.plugin->held;
        r.ed.cutClips (Refs {}, Refs { { r.k, 0 } }, r.err);
        r.blocks (2);
        test::check (held == 2 && r.plugin->held == 2 && r.plugin->pedal == 90 && r.plugin->bend == 1024,
                     test::fmt ("a clip cut leaves the live key at its pitch (%d), the live pedal (%d) and the live wheel (%d)", r.plugin->held, r.plugin->pedal, r.plugin->bend));
        r.live (0x80, 60, 0);
        r.blocks (1);
        test::check (r.plugin->held == 1 && ! r.s.tracks[(size_t) r.k]->activeNotes.any(), "... until the key goes up");
    }
    {
        Playing r;   // the same after the keys were let go: the clip's own note, pedal and bend end with it
        r.live (0x90, 60, 100);
        r.live (0xB0, 64, 90);
        r.live (0xE0, 0, 72);
        r.blocks (2);
        r.live (0x80, 60, 0);
        r.live (0xB0, 64, 0);
        r.live (0xE0, 0, 64);
        r.blocks (1);
        r.at = 0;
        r.s.requestDelayClear (true);
        r.blocks (3);
        const int held = r.plugin->held;
        r.ed.cutClips (Refs {}, Refs { { r.k, 0 } }, r.err);
        r.blocks (1);
        test::check (held > 0 && r.plugin->held == held - 1 && r.plugin->pedal == 0 && r.plugin->bend == 0, "keys, pedal and wheel let go before the edit protect nothing");
    }
    {
        Playing r;   // disarmed with the key down: its release is not seen any more
        r.live (0x90, 72, 100);
        r.live (0xB0, 64, 90);
        r.blocks (1);
        { const juce::ScopedLock sl (r.s.lock); r.s.tracks[(size_t) r.k]->armed = false; }
        r.blocks (1);
        r.ed.cutClips (Refs {}, Refs { { r.k, 0 } }, r.err);
        r.blocks (1);
        test::check (r.plugin->pedal == 0, "a track that is not armed has nothing held live");
    }
    {
        Playing r;   // disarmed and cut between two blocks, with a key down at the clip's pitch and one beside it
        r.live (0x90, 60, 100);
        r.live (0x90, 72, 100);
        r.blocks (2);
        const int held = r.plugin->held;
        r.s.setTrackArm (r.k, false, r.err);
        r.ed.cutClips (Refs {}, Refs { { r.k, 0 } }, r.err);
        r.blocks (2);
        test::check (held == 3 && ! r.s.tracks[(size_t) r.k]->activeNotes.any() && r.plugin->held == 1, test::fmt ("disarming ends the live keys and a cut at once the clip's note (%d -> %d; this plugin counts each strike)", held, r.plugin->held));
    }
    {
        Playing r;   // the releases come in a block that misses the lock
        r.live (0x90, 72, 100);
        r.live (0xB0, 64, 90);
        r.blocks (2);
        std::atomic<bool> locked { false }, done { false };
        std::thread holder ([&]
        {
            const juce::ScopedLock sl (r.s.lock);
            locked = true;
            while (! done) std::this_thread::sleep_for (std::chrono::milliseconds (1));
        });
        while (! locked) std::this_thread::sleep_for (std::chrono::milliseconds (1));
        r.live (0x80, 72, 0);
        r.live (0xB0, 64, 0);
        r.blocks (1);
        done = true;
        holder.join();
        r.blocks (1);
        r.ed.cutClips (Refs {}, Refs { { r.k, 0 } }, r.err);
        r.blocks (2);
        test::check (r.plugin->pedal == 0 && ! r.s.tracks[(size_t) r.k]->activeNotes.any(), test::fmt ("a pedal and a key let go in a block that missed the lock are up (%d)", r.plugin->pedal));
    }
    {
        Playing r;   // let go while the transport is stopped and nothing is armed, then armed again
        r.live (0xB0, 64, 90);
        r.blocks (1);
        r.s.setTrackArm (r.k, false, r.err);
        r.live (0xB0, 64, 0);
        r.s.dropLiveMidi (512);
        r.s.setTrackArm (r.k, true, r.err);
        r.ed.cutClips (Refs {}, Refs { { r.k, 0 } }, r.err);
        r.blocks (1);
        test::check (r.plugin->pedal == 0, "a pedal let go while nothing was armed is not down when the track is armed again");
    }
    {
        Playing r;
        r.blocks (4);
        const int started = r.plugin->started;
        {
            Editor::Gesture drag (r.ed, "Move MIDI clip");
            r.ed.moveMidiClip (r.k, 0, 3000000, r.err);
            r.ed.moveMidiClip (r.k, 0, 0, r.err);
        }
        r.blocks (2);
        test::check (r.plugin->held == 1 && r.plugin->started == started, test::fmt ("a clip dragged off its note and back within a block does not strike it again (%d)", r.plugin->started - started));
        r.ed.deleteMidiNote (r.k, 0, 0, r.err);
        r.ed.undo();
        r.blocks (2);
        test::check (r.plugin->held == 1 && r.plugin->started == started, "nor does an edit undone within a block");
        r.ed.deleteMidiNote (r.k, 0, 0, r.err);
        r.blocks (2);
        test::check (r.plugin->held == 0, "and an edit that stays ends it");
    }
    {
        Playing r;
        const int other = r.ed.addMidiTrack ("Other");
        for (int i = 0; i < 5; ++i) r.ed.addMidiClip (other, i * 96000, 48000, "C", r.err);
        r.blocks (1);
        const auto scans = [&r] (const std::function<void()>& edit) { r.s.midiClipsScanned = 0; edit(); return r.s.midiClipsScanned; };
        const int fader = scans ([&] { r.ed.setTrackGain (r.k, -3.0f, r.err); }), marker = scans ([&] { r.ed.addMarker ("A", 0); });
        const int note = scans ([&] { r.ed.setMidiNoteVelocity (r.k, 0, 0, 50, r.err); }), tempo = scans ([&] { r.ed.setTempo (0.0, 90.0, r.err); });
        test::check (fader == 0 && marker == 0 && note == 2 && tempo == 12, test::fmt ("a fader step and a marker read no MIDI clip (%d, %d), a note edit its own track's, before and after (%d), a tempo change all of them (%d)", fader, marker, note, tempo));
    }
}

// The new tools are in the list with a dry run, in a batch, and in the journal.
inline void asTheOthers()
{
    Rig r;
    r.serve();
    const auto listed = (*r.server).handle (juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}"))["result"]["tools"];
    int named = 0, dry = 0;
    for (const char* tool : { "add_midi_clip", "duplicate_clip", "relink_clip", "delete_notes", "set_automation", "set_marker", "rename_scene", "set_instrument" })
        for (int i = 0; i < listed.size(); ++i)
            if (listed[i]["name"].toString() == tool) { ++named; dry += listed[i]["inputSchema"]["properties"].hasProperty ("dry_run") ? 1 : 0; }
    test::check (listed.size() == test::kToolCount && named == 8 && dry == 8, test::fmt ("every tool; the 8 new ones that edit take a dry_run (%d, %d)", named, dry));
    const auto caps = toolJson (r.call ("get_capabilities", "{}"));
    test::check ((int) caps["tool_count"] == test::kToolCount && (int) caps["limits"]["automation_points_set_per_call"] == 5000 && (int) caps["limits"]["describe_midi_controllers_per_call"] == 2000, "get_capabilities reports them and their limits");

    const auto song = juce::String ("{\"calls\":[{\"tool\":\"add_track\",\"arguments\":{\"kind\":\"midi\",\"name\":\"Keys\"}},{\"tool\":\"add_midi_clip\",\"arguments\":{\"track\":\"Keys\",\"length_beats\":4}},"
                                    "{\"tool\":\"add_notes\",\"arguments\":{\"track\":0,\"clip\":0,\"notes\":[{\"start_beats\":0,\"duration_beats\":1,\"pitch\":60}]}},{\"tool\":\"duplicate_clip\",\"arguments\":{\"track\":0,\"clip\":0}}");
    const auto refused = r.call ("batch", song + ",{\"tool\":\"delete_notes\",\"arguments\":{\"track\":0,\"clip\":1,\"indices\":[4]}}]}");
    test::check ((bool) refused["isError"] && r.s.tracks.empty(), "a refused call puts the whole batch back");
    r.call ("batch", song + "]}");
    test::check (r.s.tracks.size() == 1 && r.s.tracks[0]->midiClips.size() == 2 && r.s.tracks[0]->midiClips[1].notes.size() == 1, "a batch makes a track, a clip, a note and a copy");
    r.call ("undo", "{}");
    test::check (r.s.tracks.empty(), "one undo takes the batch away");
    r.call ("redo", "{}");
    r.call ("set_clip", "{\"track\":0,\"clip\":1,\"mute\":true}");
    r.call ("delete_notes", "{\"track\":0,\"clip\":0,\"indices\":[0]}");
    r.call ("get_automation", "{\"track\":0}");
    const auto entries = toolJson (r.call ("get_journal", "{}"))["entries"];
    test::check (entries.size() == 4 && entries[3]["tool"].toString() == "delete_notes" && (bool) entries[3]["ok"], "the journal has the batches and the two edits, not the read: " + std::to_string (entries.size()));
}

// W1: a muted MIDI clip is silent live, in a missed block, in a render, a freeze and an exported file, and stays muted after a save.
inline void mutedClip()
{
    Rig r;
    auto& s = r.s;
    const int k = r.ed.addMidiTrack ("Keys");
    r.ed.addMidiClip (k, 0, 96000, "Held", r.err);
    r.ed.addMidiNote (k, 0, 0.0, 4.0, 60, 100, r.err);
    juce::AudioBuffer<float> block (2, 512);
    juce::int64 at = 0;
    const auto blocks = [&] (int n) { float peak = 0.0f; while (n-- > 0) { block.clear(); s.processBlock (block, at); at += 512; peak = juce::jmax (peak, block.getMagnitude (0, 512)); } return peak; };
    // the blocks of a callback that cannot take the lock: they play the snapshot
    const auto missed = [&] (int n)
    {
        std::atomic<bool> held { false }, release { false };
        std::thread holder ([&]
        {
            const juce::ScopedLock sl (s.lock);
            held = true;
            while (! release) std::this_thread::sleep_for (std::chrono::milliseconds (1));
        });
        while (! held) std::this_thread::sleep_for (std::chrono::milliseconds (1));
        const float peak = blocks (n);
        release = true;
        holder.join();
        return peak;
    };
    const auto soundsLive = blocks (8), soundsMissed = missed (4);
    blocks (2);
    test::check (soundsLive > 0.05f && soundsMissed > 0.05f, "(the note sounds live and in missed blocks)");
    test::check (r.ed.setMidiClipMute (k, 0, true, r.err), "muted while its note sounds");
    blocks (40);
    const float after = blocks (8), afterMissed = missed (4);
    test::check (after < 1.0e-5f && afterMissed < 1.0e-5f, test::fmt ("the note ends (%.6f), and missed blocks are silent (%.6f)", (double) after, (double) afterMissed));

    // a plugin instrument gets the note-off; another clip's held note goes on; so for an undo that mutes again
    r.ed.setTrackInstrument (k, "Test Note", r.err);
    r.ed.addMidiClip (k, 0, 960000, "Pad", r.err);
    r.ed.addMidiNote (k, 1, 0.0, 40.0, 48, 100, r.err);
    r.ed.setMidiClipMute (k, 0, false, r.err);
    s.requestDelayClear (true);
    at = 0;
    const auto heldNotes = [&] { return dynamic_cast<insertcheck::NotePlugin*> (s.tracks[0]->instrument->instance.get())->held; };
    blocks (2);
    const int both = heldNotes();
    r.ed.undo();
    blocks (1);
    const int undone = heldNotes();
    r.ed.redo();
    at = 0;
    s.requestDelayClear (true);
    blocks (2);
    const int again = heldNotes();
    r.ed.setMidiClipMute (k, 0, true, r.err);
    blocks (1);
    test::check (both == 2 && undone == 1 && again == 2 && heldNotes() == 1, test::fmt ("a plugin that holds both clips' notes (%d, %d) holds the other clip's after an undo that mutes (%d) and after a mute (%d)", both, again, undone, heldNotes()));
    // its pedal and bend go back too, to what the other clip says; a note it does not hold is not struck again
    {
        auto& plugin = *dynamic_cast<insertcheck::NotePlugin*> (s.tracks[0]->instrument->instance.get());
        const auto put = [&] (int clip, MidiController::Kind kind, int value)
        {
            MidiController c;
            c.beat = 0.0; c.channel = 1; c.kind = kind; c.number = 64; c.value = value;
            const juce::ScopedLock sl (s.lock);
            s.tracks[0]->midiClips[(size_t) clip].controllers.push_back (c);
        };
        const auto restart = [&] (int n) { at = 0; s.requestDelayClear (true); blocks (n); };
        r.ed.setMidiClipMute (k, 0, false, r.err);
        put (0, MidiController::Kind::Cc, 127);
        put (0, MidiController::Kind::Bend, 4000);
        restart (4);
        const int pedalOn = plugin.pedal, bendOn = plugin.bend, startedBefore = plugin.started;
        r.ed.setMidiClipMute (k, 0, true, r.err);
        blocks (2);
        test::check (pedalOn == 127 && bendOn == 4000 && plugin.pedal == 0 && plugin.bend == 0, test::fmt ("a muted clip lets go of its pedal (%d -> %d) and bend (%d -> %d)", pedalOn, plugin.pedal, bendOn, plugin.bend));
        test::check (plugin.held == 1 && plugin.started == startedBefore, "... and the other clip's held note is not struck again");
        put (1, MidiController::Kind::Cc, 90);
        r.ed.setMidiClipMute (k, 0, false, r.err);
        restart (4);
        r.ed.setMidiClipMute (k, 0, true, r.err);
        blocks (2);
        test::check (plugin.pedal == 90, test::fmt ("... and a pedal the other clip holds stays down (%d)", plugin.pedal));
        r.ed.setMidiClipMute (k, 0, false, r.err);
        restart (4);
        const int beforeDelete = plugin.held;
        r.ed.deleteMidiClip (k, 0, r.err);
        blocks (1);
        const int deleted = plugin.held;
        r.ed.undo();
        restart (4);
        r.ed.redo();
        blocks (1);
        test::check (beforeDelete == 2 && deleted == 1 && plugin.held == 1, test::fmt ("a clip deleted while it sounds ends its note (%d -> %d), and so does REDO of it (%d)", beforeDelete, deleted, plugin.held));
        r.ed.undo();
        r.ed.setMidiClipMute (k, 0, true, r.err);
        const juce::ScopedLock sl (s.lock);
        for (auto& c : s.tracks[0]->midiClips) c.controllers.clear();
    }
    r.ed.deleteMidiClip (k, 1, r.err);
    r.ed.removeTrackInstrument (k, r.err);

    const auto quiet = insertcheck::render (s, "crud-muted", r.err);
    const float mixPeak = quiet.ok ? quiet.mix.getMagnitude (0, quiet.mix.getNumSamples()) : 1.0f, stemPeak = quiet.ok && ! quiet.stems.empty() ? quiet.stems[0].getMagnitude (0, quiet.stems[0].getNumSamples()) : 1.0f;
    test::check (mixPeak == 0.0f && stemPeak == 0.0f, "the mix and the stem are silent: " + r.err.toStdString());
    const auto file = tempFolder().getChildFile ("crud-muted.mid");
    r.ed.exportMidi (file, k, -1, r.err);
    juce::FileInputStream in (file);
    juce::MidiFile midi;
    int notes = 0;
    if (in.openedOk() && midi.readFrom (in))
        for (int t = 0; t < midi.getNumTracks(); ++t)
            for (const auto* e : *midi.getTrack (t)) notes += e->message.isNoteOn() ? 1 : 0;
    test::check (file.existsAsFile() && notes == 0, "an exported track has no note of it");
    const auto wav = tempFolder().getChildFile ("crud-frozen.wav");
    const bool froze = r.ed.freezeTrack (k, wav, r.err);
    test::check (froze && s.tracks[0]->frozenAudio != nullptr && s.tracks[0]->frozenAudio->getMagnitude (0, s.tracks[0]->frozenAudio->getNumSamples()) == 0.0f, "nor has a freeze: " + r.err.toStdString());
    r.ed.unfreezeTrack (k, r.err);
    r.ed.setMidiClipMute (k, 0, false, r.err);
    const auto loud = insertcheck::render (s, "crud-unmuted", r.err);
    test::check (loud.ok && loud.mix.getMagnitude (0, loud.mix.getNumSamples()) > 0.05f, "unmuted, it renders");

    // saved and opened: still muted, in the version a project without it has
    r.ed.newPlaylist (k, "Other", true, r.err);
    r.ed.deletePlaylist (k, "Playlist 1", r.err);
    const auto project = tempFolder().getChildFile ("crud-muted.olympus");
    s.save (project, r.err);
    const int plain = juce::parseXML (project)->getIntAttribute ("version");
    r.ed.setMidiClipMute (k, 0, true, r.err);
    s.save (project, r.err);
    Session back;
    test::check (back.load (project, r.err) && back.tracks[0]->midiClips[0].mute && juce::parseXML (project)->getIntAttribute ("version") == plain, "it is muted after a save and an open, and needs no newer project version");
}
} // namespace crudcheck

inline void crudChecks()
{
    std::printf ("[127] The server edits what it makes: MIDI clips, notes, controllers, automation lanes, markers, scenes, instruments, copies and missing files; each edit one undo step with a dry run, "
                 "a refusal changes nothing; a muted MIDI clip is silent in every path\n");
    crudcheck::midiClips();
    crudcheck::notesAndControllers();
    crudcheck::automation();
    crudcheck::markersScenesInstrument();
    crudcheck::copiesAndFiles();
    crudcheck::asTheOthers();
    crudcheck::editedWhileItSounds();
    crudcheck::editedWhileKeysAreHeld();
    crudcheck::mutedClip();
}
