// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [113] P9's last server items: the recent list and the template folder (kept in the settings file, shared with the window), templates taken
// by name, and snapshots written beside the project so a new server finds them again.
inline void libraryChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[113] recent list, template folder and templates by name, snapshots on disk found again by a new server; refusals change nothing\n");
    juce::String err;
    const auto folder = tempFolder().getChildFile ("library");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto settings = folder.getChildFile ("settings.xml");
    const auto templates = folder.getChildFile ("templates");
    templates.createDirectory();

    // 1. recent list and template folder
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("lib", 0.2f), "Voice", err);
        olympus::McpServer server (s);
        server.setSettingsFile (settings);
        test::check ((int) toolJson (toolCall (server, "list_recent", "{}"))["count"] == 0, "the recent list starts empty");
        const auto a = folder.getChildFile ("a.olympus"), b = folder.getChildFile ("b.olympus");
        toolCall (server, "save_project", "{\"path\":\"" + a.getFullPathName() + "\"}");
        toolCall (server, "save_project", "{\"path\":\"" + b.getFullPathName() + "\"}");
        toolCall (server, "open_project", "{\"path\":\"" + a.getFullPathName() + "\"}");
        const auto r = toolJson (toolCall (server, "list_recent", "{}"));
        test::check ((int) r["count"] == 2 && r["recent"][0]["path"].toString() == a.getFullPathName() && r["recent"][1]["name"].toString() == "b" && (bool) r["recent"][0]["exists"],
                     "two projects, the one opened last first, each once");
        b.deleteFile();
        test::check (! (bool) toolJson (toolCall (server, "list_recent", "{}"))["recent"][1]["exists"], "a file that is gone says so");
        test::check (olympus::Settings::load (settings).recentProjects.size() == 2 && olympus::Settings::load (settings).recentProjects[0] == a.getFullPathName(), "the list is in the settings file the window reads");

        const auto bad = toolCall (server, "set_template_folder", "{\"path\":\"" + folder.getChildFile ("nope").getFullPathName() + "\"}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("existing folder"), "a template folder that is not there is refused");
        const auto noFolder = toolCall (server, "list_templates", "{}");
        test::check ((bool) noFolder["isError"] && toolText (noFolder).contains ("No template folder"), "list_templates with no folder says so");
        toolCall (server, "save_project", "{\"path\":\"" + templates.getChildFile ("podcast.olympus").getFullPathName() + "\"}");
        toolCall (server, "save_project", "{\"path\":\"" + a.getFullPathName() + "\"}");
        test::check (! (bool) toolCall (server, "set_template_folder", "{\"path\":\"" + templates.getFullPathName() + "\"}")["isError"] && olympus::Settings::load (settings).templateFolder == templates.getFullPathName(),
                     "the template folder is set and kept in the settings");
        const auto t = toolJson (toolCall (server, "list_templates", "{}"));
        test::check ((int) t["count"] == 1 && t["templates"][0]["template"].toString() == "podcast" && (int) t["templates"][0]["tracks"] == 1, "list_templates: podcast, 1 track");
        const auto n = toolCall (server, "new_from_template", "{\"template\":\"podcast\",\"name\":\"Ep 1\"}");
        test::check (! (bool) n["isError"] && s.name == "Ep 1" && s.tracks.size() == 1 && s.projectFile == juce::File(), "new_from_template takes a template by name");
        const auto missing = toolCall (server, "new_from_template", "{\"template\":\"absent\",\"discard\":true}");
        test::check ((bool) missing["isError"] && toolText (missing).contains ("is not an Olympus project"), "a template that is not in the folder is refused");
        const auto none = toolCall (server, "new_from_template", "{}");
        test::check ((bool) none["isError"] && toolText (none).contains ("'template'"), "no path and no template is refused");
    }
    {
        // a new server reads the settings again
        Session s;
        olympus::McpServer server (s);
        server.setSettingsFile (settings);
        test::check ((int) toolJson (toolCall (server, "list_templates", "{}"))["count"] == 1 && (int) toolJson (toolCall (server, "list_recent", "{}"))["count"] >= 1, "a new server has the template folder and the recent list");
    }

    // 2. snapshots on disk
    {
        const auto project = folder.getChildFile ("mix.olympus");
        {
            Session s;
            insertcheck::prepare (s);
            Editor ed (s);
            ed.addTrack (exportcheck::tone ("lib2", 0.2f), "Tone", err);
            olympus::McpServer server (s);
            const auto unsaved = toolCall (server, "save_snapshot", "{\"name\":\"first\",\"to_disk\":true}");
            test::check ((bool) unsaved["isError"] && toolText (unsaved).contains ("saved project"), "to_disk on a project with no file is refused");
            toolCall (server, "save_project", "{\"path\":\"" + project.getFullPathName() + "\"}");
            toolCall (server, "set_master", "{\"master_db\":-2}");
            const auto r = toolJson (toolCall (server, "save_snapshot", "{\"name\":\"Rough\",\"note\":\"first pass\",\"to_disk\":true}"));
            toolCall (server, "save_snapshot", "{\"name\":\"Memory only\"}");
            test::check ((bool) r["on_disk"] && folder.getChildFile ("mix.snapshots").isDirectory() && folder.getChildFile ("mix.snapshots").findChildFiles (juce::File::findFiles, false, "*.snapshot.xml").size() == 1,
                         "one snapshot is a file beside the project, the other is not");
            toolCall (server, "set_master", "{\"master_db\":-9}");
        }
        {
            Session s;
            insertcheck::prepare (s);
            olympus::McpServer server (s);
            toolCall (server, "open_project", "{\"path\":\"" + project.getFullPathName() + "\"}");
            const auto l = toolJson (toolCall (server, "list_snapshots", "{}"));
            test::check ((int) l["count"] == 1 && l["snapshots"][0]["name"].toString() == "Rough" && l["snapshots"][0]["note"].toString() == "first pass" && (bool) l["snapshots"][0]["on_disk"],
                         "a new server lists the one on disk (name, note) and not the one that was in memory");
            toolCall (server, "set_master", "{\"master_db\":-20}");
            const auto restored = toolCall (server, "restore_snapshot", "{\"name\":\"rough\"}");
            test::check (! (bool) restored["isError"] && s.masterDb == -2.0f, "it restores: the master is back at -2 dB");
            test::check (! (bool) toolCall (server, "delete_snapshot", "{\"name\":\"Rough\"}")["isError"] && folder.getChildFile ("mix.snapshots").findChildFiles (juce::File::findFiles, false, "*.snapshot.xml").isEmpty(),
                         "delete_snapshot removes the file too");
            test::check ((int) toolJson (toolCall (server, "list_snapshots", "{}"))["count"] == 0, "and it is not found again");
        }
    }
}
