// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [112] The agent layer's last items (P8): a journal of the calls that changed the session, appended to a file and replayed from the last
// save; a dry_run on every tool that changes the session (the generic one puts everything back); and why and fix on every refusal.
inline void journalChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[112] journal and replay (a file, from the last save, one undo step), the generic dry_run, why and fix on every refusal\n");
    juce::String err;
    const auto folder = tempFolder().getChildFile ("journal");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto xmlOf = [] (Session& s) { return s.toXml (s.projectFile)->toString(); };

    // 1. a session records, saves, goes on, "crashes"; a fresh server opens the save and replays the journal file
    const auto project = folder.getChildFile ("song.olympus");
    const auto jfile = folder.getChildFile ("song.journal.jsonl");
    juce::String finalXml;
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("jr", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        test::check (! (bool) toolCall (server, "set_journal_file", "{\"path\":\"" + jfile.getFullPathName() + "\"}")["isError"], "a journal file is set");
        toolCall (server, "set_master", "{\"master_db\":-2}");
        toolCall (server, "save_project", "{\"path\":\"" + project.getFullPathName() + "\"}");
        toolCall (server, "add_marker", "{\"name\":\"Verse\",\"at_seconds\":1}");
        toolCall (server, "set_track", "{\"track\":9,\"gain_db\":-1}");                    // refused: kept as such
        toolCall (server, "batch", "{\"calls\":[{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-6}},{\"tool\":\"add_track\",\"arguments\":{\"kind\":\"midi\",\"name\":\"Keys\"}}]}");
        toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-4,\"dry_run\":true}");   // a dry run is not journalled
        toolCall (server, "project_info", "{}");                                          // a read is not journalled
        const auto j = toolJson (toolCall (server, "get_journal", "{}"));
        test::check ((int) j["count"] == 5 && j["entries"][1]["event"].toString() == "save" && j["entries"][3]["ok"].operator bool() == false && j["entries"][4]["tool"].toString() == "batch",
                     "the journal holds the set_master, the save, the marker, the refused call and the batch (5 entries); no dry run, no read: ");
        const auto since = toolJson (toolCall (server, "get_journal", "{\"since_last_save\":true}"));
        test::check ((int) since["count"] == 3 && since["entries"][0]["tool"].toString() == "add_marker", "since the last save: the marker, the refused call and the batch");
        finalXml = xmlOf (s);
        test::check (jfile.existsAsFile() && juce::StringArray::fromLines (jfile.loadFileAsString()).size() >= 5, "the file has a line for each entry");
    }
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        olympus::McpServer server (s);
        toolCall (server, "open_project", "{\"path\":\"" + project.getFullPathName() + "\"}");
        test::check (s.markers.empty() && s.tracks.size() == 1 && s.masterDb == -2.0f, "the saved project has the master at -2 and no marker");
        const auto dry = toolJson (toolCall (server, "replay_journal", "{\"path\":\"" + jfile.getFullPathName() + "\",\"dry_run\":true}"));
        test::check ((bool) dry["dry_run"] && (bool) dry["changed"] && (int) dry["replayed"] == 2 && s.markers.empty(), "a dry replay of the file says it would run 2 calls and changes nothing");
        const auto r = toolJson (toolCall (server, "replay_journal", "{\"path\":\"" + jfile.getFullPathName() + "\"}"));
        test::check ((bool) r["applied"] && (int) r["replayed"] == 2 && s.markers.size() == 1 && s.masterDb == -6.0f && s.tracks.size() == 2,
                     "the replay of the file brings the session to where it was (the marker, the batch's master and track)");
        test::check (xmlOf (s) == finalXml, "and the project is byte for byte what it was before the crash");
        test::check (toolJson (toolCall (server, "undo", "{}"))["undone"].toString().startsWith ("Replay journal") && s.markers.empty(), "the whole replay is one undo step");
        const auto none = toolCall (server, "replay_journal", "{\"path\":\"" + folder.getChildFile ("none.jsonl").getFullPathName() + "\"}");
        test::check ((bool) none["isError"] && toolText (none).contains ("There is no journal file"), "a journal file that is not there is refused");
    }

    // 2. the generic dry_run: the answer, what the session would hold, and nothing changed
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("jr2", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        const auto plain = xmlOf (s);
        s.dirty = false;
        const auto d = toolJson (toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Keys\",\"dry_run\":true}"));
        test::check ((bool) d["dry_run"] && (bool) d["would_change"] && (int) d["now"]["tracks"] == 1 && (int) d["after"]["tracks"] == 2 && xmlOf (s) == plain && ! s.dirty && (bool) toolCall (server, "undo", "{}")["isError"] && (int) d["result"]["tracks"].size() == 2,
                     "add_track dry_run: it would change the session, 1 track now, 2 after, and nothing changed");
        const auto m = toolJson (toolCall (server, "set_master", "{\"master_db\":0,\"dry_run\":true}"));
        test::check (! (bool) m["would_change"], "a set to the value it has would change nothing");
        const auto bad = toolCall (server, "set_track", "{\"track\":9,\"gain_db\":-1,\"dry_run\":true}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("Dry run:") && toolText (bad).contains ("Nothing was changed") && xmlOf (s) == plain, "a dry run of a refused call is the refusal: " + toolText (bad).toStdString());
        const auto save = toolCall (server, "save_project", "{\"path\":\"" + folder.getChildFile ("no.olympus").getFullPathName() + "\",\"dry_run\":true}");
        test::check ((bool) save["isError"] && toolText (save).contains ("has no dry_run") && ! folder.getChildFile ("no.olympus").existsAsFile(), "a tool that writes files has no dry_run, and nothing was written");
        const auto list = toolJson (toolCall (server, "get_capabilities", "{}"));
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}", req);
        bool addTrackHas = false, listHas = false;
        const auto toolsVar = server.handle (req)["result"]["tools"];   // kept: getArray() points into it
        for (const auto& t : *toolsVar.getArray())
        {
            if (t["name"].toString() == "add_track") addTrackHas = t["inputSchema"]["properties"].hasProperty ("dry_run");
            if (t["name"].toString() == "list_plugins") listHas = t["inputSchema"]["properties"].hasProperty ("dry_run");
        }
        test::check (addTrackHas && ! listHas && list["tool_count"].operator int() == test::kToolCount, "the schema of add_track lists dry_run, a read does not");
    }

    // 3. why and fix on every refusal
    {
        Session s;
        olympus::McpServer server (s);
        int bare = 0, checked = 0;
        for (const auto& c : std::vector<std::pair<const char*, const char*>> { { "set_track", "{\"track\":9}" }, { "add_plugin", "{}" }, { "move_clip", "{\"track\":0,\"clip\":3}" },
                                                                                  { "set_parameter", "{}" }, { "open_project", "{\"path\":\"/nowhere.olympus\"}" }, { "nothing_here", "{}" } })
        {
            const auto r = toolCall (server, c.first, c.second);
            ++checked;
            if (! (bool) r["isError"] || r["structuredContent"]["why"].toString().isEmpty() || r["structuredContent"]["fix"].toString().isEmpty()) ++bare;
        }
        test::check (checked == 6 && bare == 0, "six different refusals each carry why and fix as fields");
        const auto r = toolCall (server, "set_track", "{\"track\":9}");
        test::check (r["structuredContent"]["fix"].toString().contains ("required: track"), "the fix names the required arguments: " + r["structuredContent"]["fix"].toString().toStdString());
    }
}
