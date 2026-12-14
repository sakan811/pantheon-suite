// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [110] new_from_template (P9 slice 2): a saved project is read as a template: what it holds comes over, the new project has no file and
// its own name, the template file is never written, and the refusals change nothing.
inline void templateChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[110] new_from_template: tracks, plugins, markers and master come over; no file, own name, the template untouched, "
                 "empty history, snapshots cleared; refusals change nothing; 79 tools\n");
    juce::String err;
    const auto folder = tempFolder().getChildFile ("templates");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto tpl = folder.getChildFile ("podcast.olympus");
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("tpl", 0.2f), "Voice", err);
        olympus::McpServer server (s);
        toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}");
        toolCall (server, "add_marker", "{\"name\":\"Intro\",\"at_seconds\":1}");
        toolCall (server, "set_master", "{\"master_db\":-2}");
        toolCall (server, "save_project", "{\"path\":\"" + tpl.getFullPathName() + "\"}");
    }
    juce::MemoryBlock before;
    tpl.loadFileAsData (before);

    Session s;
    insertcheck::prepare (s);
    Editor ed (s);
    olympus::McpServer server (s);
    toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Old\"}");
    toolCall (server, "save_snapshot", "{\"name\":\"x\"}");
    const auto r = toolCall (server, "new_from_template", "{\"path\":\"" + tpl.getFullPathName() + "\",\"name\":\"Episode 12\"}");
    const auto j = toolJson (r);
    test::check (! (bool) r["isError"] && s.tracks.size() == 1 && s.tracks[0]->chain.size() == 1 && s.markers.size() == 1 && s.masterDb == -2.0f && s.tracks[0]->name == "Voice",
                 "the tracks, the plugin, the marker and the master come over; the old session is gone");
    test::check (s.projectFile == juce::File() && s.name == "Episode 12" && s.dirty && j["template"].toString() == tpl.getFullPathName() && j["warnings"].isArray(),
                 "no file, the name given, dirty, and the answer names the template");
    test::check (! ed.canUndo() && ! toolCall (server, "undo", "{}").isVoid() && (bool) toolCall (server, "undo", "{}")["isError"], "the undo history is empty");
    test::check ((int) toolJson (toolCall (server, "list_snapshots", "{}"))["count"] == 0, "the snapshots are cleared");
    const auto noPath = toolCall (server, "save_project", "{}");
    test::check ((bool) noPath["isError"] && toolText (noPath).contains ("No path"), "save_project without a path is refused, so the template cannot be overwritten");
    const auto copy = folder.getChildFile ("episode12.olympus");
    toolCall (server, "save_project", "{\"path\":\"" + copy.getFullPathName() + "\"}");
    juce::MemoryBlock after;
    tpl.loadFileAsData (after);
    test::check (after == before && copy.existsAsFile() && s.name == "episode12", "the template file is byte for byte as it was; the copy is saved under its own path");
    const auto again = toolCall (server, "new_from_template", "{\"path\":\"" + copy.getFullPathName() + "\"}");
    test::check (! (bool) again["isError"] && s.name == "episode12" && s.projectFile == juce::File(), "without a name, the template's file name is used");

    const auto plain = s.toXml (juce::File())->toString();
    for (const auto& c : { std::pair<juce::String, juce::String> { "{}", "Give 'path'" },
                           { "{\"path\":\"" + folder.getChildFile ("nope.olympus").getFullPathName() + "\"}", "is not an Olympus project" },
                           { "{\"path\":\"" + tpl.getFullPathName() + "\",\"name\":\"\"}", "'name' must be text of 1 to 60" },
                           { "{\"path\":\"" + tpl.getFullPathName() + "\",\"name\":\"" + juce::String::repeatedString ("n", 61) + "\"}", "'name' must be text of 1 to 60" } })
    {
        const auto e = toolCall (server, "new_from_template", c.first);
        test::check ((bool) e["isError"] && toolText (e).contains (c.second) && s.toXml (juce::File())->toString() == plain, "refused: " + toolText (e).toStdString());
    }
    const auto b = toolCall (server, "batch", "{\"calls\":[{\"tool\":\"new_from_template\",\"arguments\":{\"path\":\"x\"}}]}");
    test::check ((bool) b["isError"] && toolText (b).contains ("(new_from_template) cannot run in a batch"), "a batch refuses it");
}
