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
    std::printf ("[113] recent list, template folder and templates by name, snapshots on disk found again by a new server; refusals change nothing; "
                 "save_project replaces no other file and no changed one unless told; each snapshot name has its own file\n");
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

        // the window's LIB menu clears the list in the same file
        {
            const auto list = olympus::Settings::load (settings).recentProjects;
            olympus::Settings window;
            window.saveShared (settings, [] (olympus::Settings& st) { st.recentProjects.clear(); });
            const auto cleared = toolJson (toolCall (server, "list_recent", "{}"));
            window.saveShared (settings, [&list] (olympus::Settings& st) { st.recentProjects = list; });
            test::check ((int) cleared["count"] == 0 && (int) toolJson (toolCall (server, "list_recent", "{}"))["count"] == 2, "cleared by the window, list_recent is empty at once");
        }

        const auto bad = toolCall (server, "set_template_folder", "{\"path\":\"" + folder.getChildFile ("nope").getFullPathName() + "\"}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("existing folder"), "a template folder that is not there is refused");
        const auto noFolder = toolCall (server, "list_templates", "{}");
        test::check ((bool) noFolder["isError"] && toolText (noFolder).contains ("No template folder"), "list_templates with no folder says so");
        toolCall (server, "save_project", "{\"path\":\"" + templates.getChildFile ("podcast.olympus").getFullPathName() + "\"}");
        toolCall (server, "save_project", "{\"path\":\"" + a.getFullPathName() + "\",\"overwrite\":true}");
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

    const auto bytesOf = [] (const juce::File& f) { juce::MemoryBlock m; f.loadFileAsData (m); return m; };
    const auto pathArg = [] (const juce::File& f, const juce::String& more = {}) { return "{\"path\":\"" + f.getFullPathName() + "\"" + more + "}"; };

    // 3. save_project replaces nothing it was not told to
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("lib3", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        const auto mine = folder.getChildFile ("mine.olympus"), other = folder.getChildFile ("other.olympus");
        other.replaceWithText ("somebody's project");
        const auto refused = toolCall (server, "save_project", pathArg (other));
        test::check ((bool) refused["isError"] && toolText (refused).contains ("is not the open project") && toolText (refused).contains ("overwrite") && other.loadFileAsString() == "somebody's project" && s.projectFile == juce::File(),
                     "an existing file that is not the open project is refused and untouched: " + toolText (refused).toStdString());
        test::check ((bool) toolCall (server, "save_project", pathArg (other, ",\"overwrite\":\"yes\""))["isError"] && other.loadFileAsString() == "somebody's project", "an 'overwrite' that is not true or false is refused");
        test::check (! (bool) toolCall (server, "save_project", pathArg (mine))["isError"] && ! (bool) toolCall (server, "save_project", pathArg (mine))["isError"] && ! (bool) toolCall (server, "save_project", "{}")["isError"],
                     "a new path is saved, and the open project is saved again, with its path or without");

        mine.appendText ("<!-- the window -->");
        mine.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (10));
        const auto windowBytes = bytesOf (mine);
        for (const auto& args : { juce::String ("{}"), pathArg (mine) })
        {
            const auto r = toolCall (server, "save_project", args);
            test::check ((bool) r["isError"] && toolText (r).contains ("changed on disk") && bytesOf (mine) == windowBytes, "the open project changed on disk: refused, its bytes stay: " + toolText (r).toStdString());
        }
        test::check (! (bool) toolCall (server, "save_project", "{\"overwrite\":true}")["isError"] && bytesOf (mine) != windowBytes && ! (bool) toolCall (server, "save_project", "{}")["isError"],
                     "overwrite: true replaces it, and the next save needs none");
        toolCall (server, "open_project", pathArg (mine));
        test::check (! (bool) toolCall (server, "save_project", "{}")["isError"], "a project just opened is saved without a question");
        toolCall (server, "open_project", pathArg (mine));
        mine.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (20));
        test::check ((bool) toolCall (server, "save_project", "{}")["isError"], "a change after open_project is noticed by its time alone");
        test::check (! (bool) toolCall (server, "save_project", pathArg (other, ",\"overwrite\":true"))["isError"] && s.projectFile == other, "overwrite: true replaces the other file");

        const auto dotted = toolJson (toolCall (server, "save_project", pathArg (folder.getChildFile ("Song v1.2"))));
        test::check (dotted["saved"].toString() == folder.getChildFile ("Song v1.2.olympus").getFullPathName() && folder.getChildFile ("Song v1.2.olympus").existsAsFile() && ! folder.getChildFile ("Song v1.olympus").exists(),
                     "'Song v1.2' is saved as 'Song v1.2.olympus', not 'Song v1.olympus'");
    }

    // 3b. a project the server's main loads (--project) is watched from before the read, as one that open_project opens
    {
        const auto file = folder.getChildFile ("started.olympus");
        {
            Session s;
            insertcheck::prepare (s);
            Editor ed (s);
            ed.addTrack (exportcheck::tone ("lib3b", 0.2f), "Tone", err);
            test::check (s.save (file, err), "a project for --project is saved");
        }
        Session s;
        insertcheck::prepare (s);
        olympus::McpServer server (s);
        test::check (server.loadProject (file, err) && s.projectFile == file && ! (bool) toolCall (server, "save_project", "{}")["isError"], "loaded at the start and unchanged, it is saved: " + err);
        test::check (server.loadProject (file, err), "it is loaded again");
        file.appendText ("<!-- the window -->");
        const auto windowBytes = bytesOf (file);
        const auto r = toolCall (server, "save_project", "{}");
        test::check ((bool) r["isError"] && toolText (r).contains ("changed on disk") && bytesOf (file) == windowBytes, "changed on disk since, it is refused and untouched: " + toolText (r).toStdString());
        test::check (! (bool) toolCall (server, "save_project", "{\"overwrite\":true}")["isError"] && bytesOf (file) != windowBytes, "overwrite: true replaces it");
    }

    // 4. every snapshot name has a file of its own, files of older versions are read, and a delete removes only the snapshot's own file
    {
        using olympus::snapshots::Store;
        const auto project = folder.getChildFile ("names.olympus");
        const auto dir = folder.getChildFile ("names.snapshots");
        const auto onDisk = [&dir] { return dir.findChildFiles (juce::File::findFiles, false, "*.snapshot.xml").size(); };
        const auto snap = [] (const char* name, double db)
        {
            olympus::snapshots::Snapshot sn;
            sn.name = name;
            sn.onDisk = true;
            auto xml = std::make_shared<juce::XmlElement> ("OlympusProject");
            xml->setAttribute ("masterDb", db);
            sn.xml = xml;
            return sn;
        };
        const auto masterOf = [&project] (const char* name) -> double
        {
            Store fresh;
            fresh.syncFromDisk (project);
            const int at = fresh.find (name);
            return at < 0 ? 99.0 : fresh.all()[(std::size_t) at].xml->getDoubleAttribute ("masterDb");
        };
        test::check (Store::fileFor (project, "Mix 12").getFileName() == "mix 12.snapshot.xml", "a name a file can hold keeps today's file name");
        test::check (Store::writeFile (snap ("mix 1/2", -1.0), project, err) && Store::writeFile (snap ("mix 12", -2.0), project, err) && onDisk() == 2 && masterOf ("mix 1/2") == -1.0 && masterOf ("mix 12") == -2.0,
                     "'mix 1/2' and 'mix 12' both survive a reload, each with its own content");
        Store::deleteFileOf (project, "mix 1/2", err);
        test::check (onDisk() == 1 && masterOf ("mix 12") == -2.0, "deleting 'mix 1/2' leaves 'mix 12'");

        // a folder of an older version: "mix 1/2" lives in "mix 12.snapshot.xml"
        const auto oldFile = dir.getChildFile ("mix 12.snapshot.xml");
        const auto writeOld = [&] (const char* stored, double db)
        {
            dir.deleteRecursively();
            dir.createDirectory();
            juce::XmlElement x ("OlympusProject");
            x.setAttribute ("masterDb", db);
            x.setAttribute ("snapshotName", stored);
            x.writeTo (oldFile);
        };
        writeOld ("mix 1/2", -3.0);
        test::check (masterOf ("mix 1/2") == -3.0, "an older version's file is read");
        Store::deleteFileOf (project, "mix 12", err);
        test::check (oldFile.existsAsFile(), "deleting 'mix 12' leaves the older file that holds 'mix 1/2'");
        test::check (Store::writeFile (snap ("mix 12", -4.0), project, err) && onDisk() == 2 && masterOf ("mix 1/2") == -3.0 && masterOf ("mix 12") == -4.0, "saving 'mix 12' over it keeps both");
        writeOld ("mix 1/2", -3.0);
        test::check (Store::writeFile (snap ("mix 1/2", -5.0), project, err) && onDisk() == 1 && masterOf ("mix 1/2") == -5.0, "replacing 'mix 1/2' removes its older file");
        writeOld ("mix 1/2", -3.0);
        Store::deleteFileOf (project, "mix 1/2", err);
        test::check (onDisk() == 0, "deleting 'mix 1/2' removes its older file");

        // a file that cannot be deleted keeps its snapshot, in the store and in the answer
        dir.deleteRecursively();
        Store::writeFile (snap ("stuck", -6.0), project, err);
        Session session;
        olympus::McpServer server (session);
        session.save (project, err);
        toolCall (server, "list_snapshots", "{}");
        dir.setReadOnly (true);
        if (const auto probe = dir.getChildFile ("probe"); probe.create().failed())   // root writes all the same
        {
            const auto refused = toolCall (server, "delete_snapshot", "{\"name\":\"stuck\"}");
            test::check ((bool) refused["isError"] && toolText (refused).contains ("Cannot delete") && (int) toolJson (toolCall (server, "list_snapshots", "{}"))["count"] == 1, "delete_snapshot says that the file is still there: " + toolText (refused).toStdString());
            test::check ((bool) toolCall (server, "save_snapshot", "{\"name\":\"stuck\",\"replace\":true,\"to_disk\":false}")["isError"] && (bool) toolJson (toolCall (server, "list_snapshots", "{}"))["snapshots"][0]["on_disk"], "... and so does replacing it by one in memory");
        }
        dir.setReadOnly (false);
        test::check (! (bool) toolCall (server, "delete_snapshot", "{\"name\":\"stuck\"}")["isError"] && onDisk() == 0, "with the folder writable it goes");

        // more in the folder than there are places
        for (int i = 0; i < snapshots::kMaxSnapshots + 3; ++i)
            Store::writeFile (snap (("s" + juce::String (i)).toRawUTF8(), -1.0), project, err);
        auto listed = toolJson (toolCall (server, "list_snapshots", "{}"));
        test::check ((int) listed["count"] == snapshots::kMaxSnapshots && (int) listed["not_shown"] == 3, "20 are listed, and 3 more are said to be there");
        const auto gone = listed["snapshots"][0]["name"].toString();
        toolCall (server, "delete_snapshot", "{\"name\":\"" + gone + "\"}");
        listed = toolJson (toolCall (server, "list_snapshots", "{}"));
        test::check ((int) listed["count"] == snapshots::kMaxSnapshots && (int) listed["not_shown"] == 2, "deleting one brings the next in");
    }

    // 5. after a Save As the snapshot's file is deleted beside the project it was taken in
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (exportcheck::tone ("lib5", 0.2f), "Tone", err);
        olympus::McpServer server (s);
        const auto first = folder.getChildFile ("first.olympus"), second = folder.getChildFile ("second.olympus");
        const auto inFirst = [&folder] (const char* n) { return folder.getChildFile ("first.snapshots").getChildFile (juce::String (n) + ".snapshot.xml"); };
        const auto inSecond = [&folder] (const char* n) { return folder.getChildFile ("second.snapshots").getChildFile (juce::String (n) + ".snapshot.xml"); };
        toolCall (server, "save_project", pathArg (first));
        toolCall (server, "save_snapshot", "{\"name\":\"one\",\"to_disk\":true}");
        toolCall (server, "save_snapshot", "{\"name\":\"two\",\"to_disk\":true}");
        folder.getChildFile ("first.snapshots").copyDirectoryTo (folder.getChildFile ("second.snapshots"));
        toolCall (server, "save_project", pathArg (second));
        test::check (! (bool) toolCall (server, "delete_snapshot", "{\"name\":\"one\"}")["isError"] && ! inFirst ("one").exists() && inFirst ("two").existsAsFile() && inSecond ("one").existsAsFile(),
                     "delete_snapshot after a Save As removes first.snapshots/one, not second.snapshots/one");
        const auto twoBytes = bytesOf (inFirst ("two"));
        test::check (! (bool) toolCall (server, "save_snapshot", "{\"name\":\"two\",\"replace\":true,\"to_disk\":false}")["isError"] && twoBytes.getSize() > 0 && bytesOf (inFirst ("two")) == twoBytes && inSecond ("two").existsAsFile(),
                     "a replace that keeps the snapshot in memory only leaves the first project's file, which is not this project's");
        toolCall (server, "save_snapshot", "{\"name\":\"three\",\"to_disk\":true}");
        test::check (inSecond ("three").existsAsFile() && ! (bool) toolCall (server, "save_snapshot", "{\"name\":\"three\",\"replace\":true,\"to_disk\":false}")["isError"] && ! inSecond ("three").exists(),
                     "the same replace of this project's own snapshot removes its file");
    }
}
