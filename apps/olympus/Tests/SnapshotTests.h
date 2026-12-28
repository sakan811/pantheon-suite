// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [109] Snapshots (P9 slice 1): save_snapshot keeps the project as save_project would write it, restore_snapshot puts it back as one undo
// step and a project saved after a restore is byte for byte the one saved before; list_snapshots says which one is the project now;
// every refusal names the reason and changes nothing.
inline void snapshotChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[109] snapshots: save, list, restore (one undo step, the saved file byte for byte as before), delete; dry_run changes nothing; "
                 "20 at most; a snapshot of another project file is refused; a new project clears them; batches refuse them\n");
    juce::String err;
    const auto folder = tempFolder().getChildFile ("snapshots");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto xmlOf = [] (Session& s) { return s.toXml (s.projectFile)->toString(); };
    const auto bytesOf = [] (const juce::File& f) { juce::MemoryBlock m; f.loadFileAsData (m); return m; };

    // 1. the round trip on a saved project: edit, restore, save again
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("snap", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        const auto path = folder.getChildFile ("song.olympus").getFullPathName();
        toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}");
        toolCall (server, "add_marker", "{\"name\":\"Verse\",\"at_seconds\":1}");
        toolCall (server, "set_master", "{\"master_db\":-3}");
        toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Keys\"}");
        test::check (! (bool) toolCall (server, "save_project", "{\"path\":\"" + path + "\"}")["isError"], "the project is saved");
        const auto savedBytes = bytesOf (juce::File (path));
        const auto snap = toolCall (server, "save_snapshot", "{\"name\":\"Before the mix\",\"note\":\"all stems in\"}");
        const auto sj = toolJson (snap);
        test::check (! (bool) snap["isError"] && sj["saved"].toString() == "Before the mix" && (int) sj["tracks"] == 2 && (int) sj["markers"] == 1 && (double) sj["master_db"] == -3.0
                         && ! (bool) sj["replaced"] && (int) sj["count"] == 1 && (int) sj["bytes"] > 100,
                     "save_snapshot: the name, what it holds (2 tracks, 1 marker, master -3 dB), not a replacement, 1 kept");
        const auto changedXml = [&]
        {
            toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Extra\"}");
            toolCall (server, "remove_plugin", "{\"track\":0,\"slot\":0}");
            toolCall (server, "set_master", "{\"master_db\":-9}");
            toolCall (server, "add_marker", "{\"name\":\"Late\",\"at_seconds\":2}");
            toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-12}");
            return xmlOf (s);
        };
        const auto edited = changedXml();
        test::check (s.tracks.size() == 3 && s.tracks[0]->chain.empty() && s.masterDb == -9.0f && s.markers.size() == 2, "five edits change the project");
        const auto list = toolJson (toolCall (server, "list_snapshots", "{}"));
        test::check ((int) list["count"] == 1 && (int) list["max"] == 20 && list["snapshots"][0]["name"].toString() == "Before the mix" && list["snapshots"][0]["note"].toString() == "all stems in"
                         && ! (bool) list["snapshots"][0]["identical_to_now"] && list["snapshots"][0]["created"].toString().isNotEmpty() && list["snapshots"][0]["project"].toString() == path,
                     "list_snapshots: the name, the note, when, the project, and not identical to the project now");
        const auto stepsBefore = toolJson (toolCall (server, "project_info", "{}"));
        const auto dry = toolJson (toolCall (server, "restore_snapshot", "{\"name\":\"before the MIX\",\"dry_run\":true}"));
        test::check ((bool) dry["dry_run"] && ! (bool) dry["restored"] && (bool) dry["would_change"] && (int) dry["snapshot"]["tracks"] == 2 && (int) dry["now"]["tracks"] == 3
                         && (double) dry["now"]["master_db"] == -9.0 && xmlOf (s) == edited,
                     "a dry run (and a name in other letters) reports the snapshot against now and changes nothing");
        const auto r = toolCall (server, "restore_snapshot", "{\"name\":\"Before the mix\"}");
        const auto rj = toolJson (r);
        test::check (! (bool) r["isError"] && rj["restored"].toString() == "Before the mix" && (bool) rj["can_undo"] && s.tracks.size() == 2 && s.masterDb == -3.0f && s.markers.size() == 1 && s.tracks[0]->chain.size() == 1,
                     "restore_snapshot: the tracks, the plugin, the master and the markers are as they were");
        test::check (! (bool) toolCall (server, "save_project", "{\"path\":\"" + path + "\"}")["isError"] && bytesOf (juce::File (path)) == savedBytes,
                     "the project saved after the restore is byte for byte the file saved before the snapshot");
        test::check ((bool) toolJson (toolCall (server, "list_snapshots", "{}"))["snapshots"][0]["identical_to_now"], "list_snapshots now says it is identical to the project");
        const auto u = toolJson (toolCall (server, "undo", "{}"));
        test::check (u["undone"].toString() == "Restore snapshot 'Before the mix'" && xmlOf (s) == edited && s.tracks.size() == 3, "one undo brings back what the restore replaced, and the step is named");
        const auto rd = toolJson (toolCall (server, "redo", "{}"));
        test::check (rd["redone"].toString().contains ("Restore snapshot") && s.tracks.size() == 2 && s.masterDb == -3.0f, "one redo restores again");
    }

    // 2. an unsaved project, replace, delete
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("snap2", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        toolCall (server, "save_snapshot", "{\"name\":\"a\"}");
        toolCall (server, "set_master", "{\"master_db\":-5}");
        const auto again = toolCall (server, "save_snapshot", "{\"name\":\"A\"}");
        test::check ((bool) again["isError"] && toolText (again).contains ("A snapshot called 'a' exists") && toolText (again).contains ("replace"), "the same name (other letters) without replace is refused: " + toolText (again).toStdString());
        const auto rep = toolJson (toolCall (server, "save_snapshot", "{\"name\":\"A\",\"replace\":true}"));
        test::check ((bool) rep["replaced"] && (int) rep["count"] == 1 && (double) rep["master_db"] == -5.0, "replace: true takes it, the count stays 1");
        toolCall (server, "set_master", "{\"master_db\":-1}");
        toolCall (server, "restore_snapshot", "{\"name\":\"a\"}");
        test::check (s.masterDb == -5.0f && s.dirty, "an unsaved project restores its own snapshot (-5 dB), and is dirty");
        const auto del = toolJson (toolCall (server, "delete_snapshot", "{\"name\":\"a\"}"));
        test::check (del["deleted"].toString() == "A" && (int) del["count"] == 0 && (int) toolJson (toolCall (server, "list_snapshots", "{}"))["count"] == 0, "delete_snapshot removes it");
    }

    // 3. the refusals change nothing
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("snap3", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        toolCall (server, "save_snapshot", "{\"name\":\"one\"}");
        toolCall (server, "set_master", "{\"master_db\":-7}");
        const auto plain = xmlOf (s);
        const auto refuses = [&] (const char* tool, const juce::String& args, const juce::String& needle)
        {
            const auto r = toolCall (server, tool, args);
            test::check ((bool) r["isError"] && toolText (r).contains (needle) && xmlOf (s) == plain && r["structuredContent"]["fix"].toString().isNotEmpty(),
                         juce::String (tool).toStdString() + " " + args.toStdString() + ": " + toolText (r).toStdString());
        };
        refuses ("save_snapshot", "{}", "'name' must be text of 1 to 60");
        refuses ("save_snapshot", "{\"name\":\"   \"}", "'name' must be text of 1 to 60");
        refuses ("save_snapshot", "{\"name\":\"" + juce::String::repeatedString ("n", 61) + "\"}", "'name' must be text of 1 to 60");
        refuses ("save_snapshot", "{\"name\":\"x\",\"note\":\"" + juce::String::repeatedString ("n", 201) + "\"}", "'note' must be text of at most 200");
        refuses ("save_snapshot", "{\"name\":\"x\",\"replace\":\"yes\"}", "'replace' must be true or false");
        refuses ("restore_snapshot", "{\"name\":\"two\"}", "No snapshot called 'two' (one)");
        refuses ("restore_snapshot", "{\"name\":\"one\",\"dry_run\":1}", "'dry_run' must be true or false");
        refuses ("delete_snapshot", "{\"name\":\"two\"}", "No snapshot called 'two'");
        test::check (toolJson (toolCall (server, "list_snapshots", "{}"))["count"].operator int() == 1, "the refusals kept the one snapshot");

        // the limit: 20, the 21st refused, a replace and a delete still work
        for (int i = 2; i <= 20; ++i)
            toolCall (server, "save_snapshot", "{\"name\":\"s" + juce::String (i) + "\"}");
        const auto cap = toolJson (toolCall (server, "get_capabilities", "{}"));
        test::check ((int) toolJson (toolCall (server, "list_snapshots", "{}"))["count"] == 20 && (int) cap["limits"]["snapshots"] == 20 && (int) cap["limits"]["snapshot_name_chars"] == 60, "20 snapshots are kept, and get_capabilities reports 20 and 60");
        refuses ("save_snapshot", "{\"name\":\"s21\"}", "at most 20 snapshots");
        test::check (! (bool) toolCall (server, "save_snapshot", "{\"name\":\"s5\",\"replace\":true}")["isError"] && ! (bool) toolCall (server, "delete_snapshot", "{\"name\":\"s6\"}")["isError"]
                         && ! (bool) toolCall (server, "save_snapshot", "{\"name\":\"s21\"}")["isError"], "at 20, replace and delete work, and a place freed takes a new one");

        // a batch cannot hold them
        for (const char* t : { "save_snapshot", "restore_snapshot", "delete_snapshot" })
            refuses ("batch", "{\"calls\":[{\"tool\":\"" + juce::String (t) + "\",\"arguments\":{\"name\":\"one\"}}]}", "Call 0 (" + juce::String (t) + ") cannot run in a batch");

        // a snapshot of an unsaved project is not restored into the project once it has a file; a new project clears them
        const auto path = folder.getChildFile ("later.olympus").getFullPathName();
        toolCall (server, "save_project", "{\"path\":\"" + path + "\"}");
        const auto after = xmlOf (s);
        const auto r = toolCall (server, "restore_snapshot", "{\"name\":\"one\"}");
        test::check ((bool) r["isError"] && toolText (r).contains ("a project that was not saved yet") && toolText (r).contains ("audio paths") && xmlOf (s) == after, "a snapshot taken before the project had a file is refused once it has one: " + toolText (r).toStdString());
        const auto saveAs = folder.getChildFile ("other.olympus").getFullPathName();
        toolCall (server, "delete_snapshot", "{\"name\":\"s7\"}");
        toolCall (server, "save_snapshot", "{\"name\":\"here\"}");
        toolCall (server, "save_project", "{\"path\":\"" + saveAs + "\"}");
        const auto r2 = toolCall (server, "restore_snapshot", "{\"name\":\"here\"}");
        test::check ((bool) r2["isError"] && toolText (r2).contains ("later.olympus") && toolText (r2).contains ("other.olympus"), "a snapshot of one project file is refused in another, naming both: " + toolText (r2).toStdString());
        toolCall (server, "new_project", "{\"name\":\"fresh\"}");
        test::check ((int) toolJson (toolCall (server, "list_snapshots", "{}"))["count"] == 0, "new_project clears the snapshots");
    }

    // 4. the server lists all its tools, the four among them
    {
        Session s;
        olympus::McpServer server (s);
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":109,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        int named = 0;
        if (tools.getArray() != nullptr)
            for (const auto& t : *tools.getArray())
                for (const char* n : { "save_snapshot", "list_snapshots", "restore_snapshot", "delete_snapshot" })
                    named += t["name"].toString() == n;
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount && named == 4, "the server lists all its tools, the four snapshot tools among them");
    }
}
