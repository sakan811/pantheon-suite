// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include "../../../shared/ui/Tests/PresetChecks.h"

#include <cstdio>

// [131] What the server could not reach before: the grid, snap and the click, a track's arm and input, the saved monitor chain, and the presets the user saved in a plugin.
inline void serverSettingsChecks()
{
    using olympus::Editor;
    using olympus::Grid;
    using olympus::McpServer;
    using olympus::Session;
    std::printf ("[131] The server sets the grid, snap, the metronome, a track's arm and input, reads the saved monitor chain, and lists and loads the user's own presets\n");
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    Editor ed (s);
    McpServer server (s, ed);
    ed.addEmptyTrack ("Vox");
    ed.addMidiTrack ("Keys");
    ed.addBusTrack ("Verb", err);
    const auto call = [&] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto xml = [&] { return s.toXml (juce::File())->toString(); };
    const auto refuses = [&] (const char* tool, const char* args, const char* why)
    {
        const auto before = xml();
        const auto r = call (tool, args);
        test::check ((bool) r["isError"] && toolText (r).contains (why) && xml() == before, juce::String (tool).toStdString() + " refuses " + args + ": " + toolText (r).toStdString());
    };

    // the grid, snap and the click
    {
        const auto r = toolJson (call ("set_grid", "{\"grid\":\"1/16\",\"snap\":false,\"metronome\":true}"));
        test::check (s.grid == Grid::Sixteenth && ! s.snapOn && s.metronomeOn && r["grid"].toString() == "1/16" && ! (bool) r["snap"] && (bool) r["metronome"], "set_grid sets the three and answers with them");
        call ("set_grid", "{\"snap\":true}");
        test::check (s.grid == Grid::Sixteenth && s.snapOn && s.metronomeOn, "one alone leaves the others");
        test::check (ed.undo() && ! s.metronomeOn, "the metronome is an undo step");
        call ("set_grid", "{\"grid\":\"1 bar\",\"dry_run\":true}");
        test::check (s.grid == Grid::Sixteenth, "a dry run changes nothing");
        refuses ("set_grid", "{}", "'grid', 'snap' or 'metronome'");
        refuses ("set_grid", "{\"grid\":\"1/3\",\"snap\":false}", "\"1/32\"");
        refuses ("set_grid", "{\"metronome\":1}", "true or false");
    }

    // arm and input
    {
        test::check (! (bool) call ("set_track", "{\"track\":\"Vox\",\"armed\":true,\"input_left\":2,\"input_right\":-1}")["isError"] && s.tracks[0]->armed && s.tracks[0]->inputLeft == 2 && s.tracks[0]->inputRight == -1,
                     "set_track arms a track and sets a mono input");
        test::check (! (bool) call ("set_track", "{\"track\":0,\"input_right\":3}")["isError"] && s.tracks[0]->inputLeft == 2 && s.tracks[0]->inputRight == 3, "one input alone leaves the other");
        test::check (! (bool) call ("set_track", "{\"track\":\"Keys\",\"armed\":true}")["isError"] && s.tracks[1]->armed, "a MIDI track is armed");
        ed.addGroup ("Band", err);
        ed.setTrackGroup (0, 0, err);
        ed.setTrackGroup (1, 0, err);
        call ("set_track", "{\"track\":\"Vox\",\"armed\":false}");
        test::check (! s.tracks[0]->armed && ! s.tracks[1]->armed, "in a group that links arm, the other member follows");
        refuses ("set_track", "{\"track\":\"Keys\",\"input_left\":0}", "MIDI track");
        refuses ("set_track", "{\"track\":\"Verb\",\"armed\":true}", "is a bus");
        refuses ("set_track", "{\"track\":0,\"input_left\":-1}", "'input_left'");
        refuses ("set_track", "{\"track\":0,\"input_right\":-2}", "'input_right'");
        refuses ("set_track", "{\"track\":0,\"armed\":\"yes\"}", "'armed'");
        refuses ("set_track", "{\"track\":0,\"armed\":false,\"outputTrack\":1}", "not a bus");
    }

    // the monitor chain, from its file and without making a plugin
    {
        const auto settings = tempFolder().getChildFile ("monitor-tool").getChildFile ("settings.xml");
        settings.getParentDirectory().createDirectory();
        server.setSettingsFile (settings);
        auto r = toolJson (call ("get_monitor_chain", "{}"));
        test::check (! (bool) r["saved"] && r["plugins"].size() == 0, "no file: an empty chain, never saved");
        s.addMonitorPlugin ("Test Gain", -1, err);
        s.addMonitorPlugin ("Test Delay", -1, err);
        s.setMonitorPluginBypass (1, true, err);
        s.setMonitorBypass (true);
        const auto file = olympus::Settings::monitorFile (settings);
        test::check (s.saveMonitor (file, err), "(saved)");
        Session other;   // it has none of the plugins
        McpServer otherServer (other);
        otherServer.setSettingsFile (settings);
        r = toolJson (toolCall (otherServer, "get_monitor_chain", "{}"));
        test::check ((bool) r["saved"] && (bool) r["bypass"] && r["plugins"].size() == 2 && r["plugins"][0]["plugin"].toString() == "Test Gain" && ! (bool) r["plugins"][0]["bypass"] && (bool) r["plugins"][1]["bypass"] && other.monitor.empty(),
                     "the plugins in order, what is bypassed, and nothing is loaded");
        file.replaceWithText ("<Something/>");
        refuses ("get_monitor_chain", "{}", "not an Olympus monitor chain");
    }

    // the user's own presets
    {
        const ui::checks::PresetSandbox sandbox;
        ed.addPlugin (0, "Test Gain", -1, err);
        auto* gain = s.tracks[0]->chain[0]->instance->getParameters()[0];
        test::check (toolJson (call ("list_presets", "{\"track\":0,\"slot\":0}"))["user_presets"].size() == 0, "a plugin with no presets of the user's lists none");
        const auto write = [&] (const char* fileName, const char* presetName, const juce::String& id, double value)
        {
            juce::XmlElement preset ("TestPreset");
            preset.setAttribute ("name", presetName);
            auto* p = preset.createNewChildElement ("P");
            p->setAttribute ("id", id);
            p->setAttribute ("v", value);
            const auto folder = sandbox.folder.getChildFile ("Test Gain").getChildFile ("Presets");
            folder.createDirectory();
            preset.writeTo (folder.getChildFile (fileName));
        };
        write ("a.xml", "My vocal", "gain", 0.25);
        write ("b.xml", "Boost", "gain", 0.75);
        write ("c.xml", "Other", "nothing", 0.1);
        const auto listed = toolJson (call ("list_presets", "{\"track\":0,\"slot\":0}"));
        test::check (listed["presets"].size() == 2 && listed["user_presets"].size() == 3 && listed["user_presets"][1].toString() == "My vocal", "list_presets names them beside the factory ones");

        const auto r = toolJson (call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"my vocal\"}"));
        test::check (std::abs (gain->getValue() - 0.25f) < 1.0e-6f && r["user_preset"].toString() == "My vocal" && r["not_in_preset"].size() == 0 && ed.undoLabel() == "Load preset", "load_preset sets what the file holds, as one undo step");
        test::check (ed.undo() && std::abs (s.tracks[0]->chain[0]->instance->getParameters()[0]->getValue() - 0.5f) < 1.0e-6f, "and undo takes it back");
        gain = s.tracks[0]->chain[0]->instance->getParameters()[0];
        call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Boost\"}");
        test::check (s.tracks[0]->chain[0]->instance->getCurrentProgram() == 1 && std::abs (gain->getValue() - 0.625f) < 1.0e-6f, "a name both have is the factory's");
        call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Boost\",\"user\":true}");
        test::check (std::abs (gain->getValue() - 0.75f) < 1.0e-6f, "and the user's with 'user'");
        refuses ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"My vocal\",\"user\":false}", "No preset");
        refuses ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"0\",\"user\":true}", "No preset");
        refuses ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Other\"}", "holds no setting");
        refuses ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Boost\",\"user\":1}", "'user'");
    }
}

// The ids in a file are the plugin's own and a host sees the wrapper's: every parameter of a built plugin that a file names is found. Part of [9], which needs OLYMPUS_PLUGIN_DIR.
inline void builtPluginPresetChecks (olympus::Session& s, const juce::StringArray& ids)
{
    olympus::Editor ed (s);
    olympus::McpServer server (s, ed);
    const ui::checks::PresetSandbox sandbox;
    auto& instance = *s.tracks[0]->chain[0]->instance;
    const auto product = instance.getName();
    const ui::PresetFiles files (product);
    files.folder().createDirectory();
    juce::XmlElement preset (files.tag());
    preset.setAttribute ("name", "Mine");
    for (const auto& id : ids)
    {
        auto* p = preset.createNewChildElement ("P");
        p->setAttribute ("id", id);
        p->setAttribute ("v", 1.0);
    }
    preset.writeTo (files.folder().getChildFile ("mine.xml"));
    const auto r = toolJson (toolCall (server, "load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Mine\"}"));
    int atTop = 0;
    for (auto* p : instance.getParameters()) atTop += p->getValue() > 0.999f ? 1 : 0;
    test::check (r["user_preset"].toString() == "Mine" && instance.getParameters().size() - r["not_in_preset"].size() == ids.size() && atTop >= ids.size(),
                 test::fmt ("a preset saved in %s is loaded by the server: %d of its %d settings", product.toRawUTF8(), instance.getParameters().size() - r["not_in_preset"].size(), ids.size()));
}
