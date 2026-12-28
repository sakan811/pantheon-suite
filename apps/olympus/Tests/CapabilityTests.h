// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [107] get_capabilities (P8 slice 1): the answer lists the tools the server lists, the profiles and ops the code has, and each limit it
// reports is the number the tool enforces (the call one past it is refused, the call at it is not). What it says is not available is checked
// against the tool list. It changes nothing.
inline void capabilityChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[107] get_capabilities: the tools, profiles and MIDI ops are the server's own; each limit is the number the tool refuses past "
                 "(ranges, tail, notes per call, mix length, chain and copy sizes, scenes, undo steps); the claims of 'not_available' hold\n");
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    Editor ed (s);
    ed.addTrack (exportcheck::tone ("caps", 0.2f), "Tone", err);
    s.addMidiTrack ("Keys");
    ed.addMidiClip (1, 0, 88200, "A", err);
    ed.addMidiNote (1, 0, 0.0, 1.0, 60, 100, err);
    olympus::McpServer server (s);

    const auto cap = toolJson (toolCall (server, "get_capabilities", "{}"));
    const auto num = [&] (const char* group, const char* key) { return (double) cap[group][key]; };

    // the tools: the same names as tools/list, in the same order
    juce::var req;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":107,\"method\":\"tools/list\"}", req);
    const auto listed = server.handle (req)["result"]["tools"];
    bool sameNames = listed.getArray() != nullptr && cap["tools"].getArray() != nullptr && listed.getArray()->size() == cap["tools"].getArray()->size();
    bool hasJournalTool = false, hasBatchTool = false;
    for (int i = 0; sameNames && i < listed.getArray()->size(); ++i)
    {
        sameNames = listed[i]["name"].toString() == cap["tools"][i].toString();
        const auto n = listed[i]["name"].toString();
        hasJournalTool = hasJournalTool || n == "get_journal";
        hasBatchTool = hasBatchTool || n == "batch";
    }
    test::check (sameNames && (int) cap["tool_count"] == test::kToolCount && (int) cap["tool_count"] == listed.getArray()->size(), "tool_count is right and the names are tools/list's, in order");
    bool claimsJournalMissing = false;
    for (const auto& m : *cap["not_available"].getArray())
        claimsJournalMissing = claimsJournalMissing || m.toString().contains ("journal") || m.toString().contains ("batch calls");
    test::check (hasBatchTool && hasJournalTool && ! claimsJournalMissing && cap["not_available"].size() >= 2,
                 "not_available no longer claims batch calls or a journal: the server has both");

    // what the code has
    juce::StringArray profileNames, capProfiles;
    for (const auto& p : olympus::exportmix::profiles()) profileNames.add (p.name);
    for (const auto& p : *cap["export"]["profiles"].getArray()) capProfiles.add (p["name"].toString());
    test::check (capProfiles == profileNames && capProfiles.size() == 4, "the export profiles are the code's: " + capProfiles.joinIntoString (", ").toStdString());
    juce::StringArray opNames, capOps;
    for (const auto& o : olympus::miditools::opSpecs()) opNames.add (o.name);
    for (const auto& o : *cap["midi"]["ops"].getArray()) capOps.add (o["op"].toString());
    test::check (capOps == opNames && capOps.size() == 11 && cap["midi"]["ops"][0]["settings"].size() == 3 && cap["midi"]["grids"].size() == 6, "the MIDI ops, their settings and the six grids are the code's");
    test::check ((int) cap["project"]["version_written"] == olympus::kProjectVersion && (int) cap["session_now"]["tracks"] == 2 && cap["plugin_formats"][0].toString() == "VST3",
                 "the project version, the track count now and the plugin formats");

    // each limit is the number the tool refuses past
    const auto refuses = [&] (const char* tool, const juce::String& args, const juce::String& needle)
    {
        const auto r = toolCall (server, tool, args);
        return (bool) r["isError"] && toolText (r).contains (needle);
    };
    const auto accepts = [&] (const char* tool, const juce::String& args)
    {
        const auto r = toolCall (server, tool, args);
        return ! (bool) r["isError"];
    };
    const auto folder = tempFolder().getChildFile ("caps").getFullPathName();
    {
        const int n = (int) num ("limits", "export_ranges");
        juce::String ranges = "[";
        for (int i = 0; i <= n; ++i) ranges << (i > 0 ? "," : "") << "{\"start_seconds\":0,\"end_seconds\":1}";
        ranges << "]";
        test::check (n == 64 && refuses ("export_mix", "{\"folder\":\"" + folder + "\",\"dry_run\":true,\"ranges\":" + ranges + "}", "At most " + juce::String (n) + " ranges"), "export_mix refuses one range past the reported " + std::to_string (n));
        juce::String atLimit = "[";
        for (int i = 0; i < n; ++i) atLimit << (i > 0 ? "," : "") << "{\"name\":\"r" << i << "\",\"start_seconds\":0,\"end_seconds\":1}";
        atLimit << "]";
        test::check (accepts ("export_mix", "{\"folder\":\"" + folder + "\",\"dry_run\":true,\"ranges\":" + atLimit + "}"), "export_mix takes exactly the reported number of ranges (dry run)");
    }
    {
        const double t = num ("limits", "tail_seconds");
        test::check (t == 60.0 && refuses ("export_mix", "{\"folder\":\"" + folder + "\",\"dry_run\":true,\"tail_seconds\":" + juce::String (t + 1) + "}", "from 0 to 60")
                         && refuses ("render_stems", "{\"folder\":\"" + folder + "\",\"tail_seconds\":" + juce::String (t + 1) + "}", "from 0 to 60")
                         && accepts ("export_mix", "{\"folder\":\"" + folder + "\",\"dry_run\":true,\"tail_seconds\":" + juce::String (t) + "}"),
                     "a tail past the reported 60 s is refused by export_mix and render_stems; 60 is taken");
    }
    {
        const int n = (int) num ("limits", "describe_midi_notes_per_call");
        test::check (n == 2000 && refuses ("describe_midi", "{\"track\":1,\"limit\":" + juce::String (n + 1) + "}", "from 1 to " + juce::String (n)) && accepts ("describe_midi", "{\"track\":1,\"limit\":" + juce::String (n) + "}"),
                     "describe_midi refuses a limit one past the reported 2000 and takes 2000");
    }
    {
        const int n = (int) num ("limits", "batch_calls");
        juce::String calls = "[";
        for (int i = 0; i <= n; ++i) calls << (i > 0 ? "," : "") << "{\"tool\":\"project_info\"}";
        calls << "]";
        juce::String atLimit = "[";
        for (int i = 0; i < n; ++i) atLimit << (i > 0 ? "," : "") << "{\"tool\":\"project_info\"}";
        atLimit << "]";
        test::check (n == 50 && refuses ("batch", "{\"calls\":" + calls + "}", "at most " + juce::String (n) + " calls") && accepts ("batch", "{\"calls\":" + atLimit + "}"),
                     "batch refuses one call past the reported 50 and takes 50");
    }
    {
        const int n = (int) num ("limits", "plugins_per_chain");
        juce::String plugins = "[";
        for (int i = 0; i <= n; ++i) plugins << (i > 0 ? "," : "") << "\"Test Gain\"";
        plugins << "]";
        test::check (n == 64 && refuses ("set_chain", "{\"track\":0,\"plugins\":" + plugins + "}", "at most " + juce::String (n) + " plugins"), "set_chain refuses one plugin past the reported 64");
        const int m = (int) num ("limits", "copy_chain_targets");
        juce::String targets = "[";
        for (int i = 0; i <= m; ++i) targets << (i > 0 ? "," : "") << "0";
        targets << "]";
        test::check (m == 128 && refuses ("copy_chain", "{\"from_track\":0,\"to_tracks\":" + targets + "}", "at most " + juce::String (m) + " tracks"), "copy_chain refuses one target past the reported 128");
    }
    {
        // the export's two-hour limit: a clip made longer in place, so nothing is rendered
        Session longSession;
        insertcheck::prepare (longSession);
        Editor le (longSession);
        le.addTrack (exportcheck::tone ("capslong", 0.2f), "Tone", err);
        olympus::McpServer ls (longSession);
        const double hours = num ("limits", "export_hours");
        const auto lc = toolJson (toolCall (ls, "get_capabilities", "{}"));
        longSession.tracks[0]->clips[0].length = (juce::int64) ((hours * 3600.0 + 120.0) * 48000.0);
        const auto longRefused = toolCall (ls, "export_mix", "{\"folder\":\"" + folder + "\",\"dry_run\":true}");
        test::check (hours == 2.0 && (bool) longRefused["isError"] && toolText (longRefused).contains ("longer than two hours") && (double) lc["limits"]["render_hours"] == 3.0,
                     "a mix past the reported 2 export hours is refused");
    }
    {
        const int n = (int) num ("project", "max_scenes");
        bool ok = n == 100;
        for (int i = 0; ok && i < n; ++i)
            ok = accepts ("save_scene", "{\"name\":\"s" + juce::String (i) + "\"}");
        test::check (ok && refuses ("save_scene", "{\"name\":\"one too many\"}", "holds " + juce::String (n) + " scenes at most"), "save_scene takes the reported 100 scenes and refuses the 101st");
    }
    {
        // the undo list: more edits than it holds, then undo until it is empty
        Session us;
        insertcheck::prepare (us);
        Editor ue (us);
        ue.addTrack (exportcheck::tone ("capsundo", 0.2f), "Tone", err);
        olympus::McpServer userver (us);
        const int steps = (int) num ("project", "undo_steps");
        for (int i = 0; i < steps + 20; ++i)
            toolCall (userver, "set_track", "{\"track\":0,\"gain_db\":" + juce::String (-1.0 - 0.25 * i) + "}");
        int undone = 0;
        while (! (bool) toolCall (userver, "undo", "{}")["isError"] && undone < steps + 50)
            ++undone;
        test::check (steps == 100 && undone == steps, test::fmt ("%d edits, then undo until it says nothing is left: %d steps (the reported %d)", steps + 20, undone, steps));
    }
    {
        // changed notes listed: 250 notes change, the answer lists the reported number and counts them all
        Session ns;
        Editor ne (ns);
        ns.addMidiTrack ("Big");
        ne.addMidiClip (0, 0, 88200, "Big", err);
        for (int i = 0; i < 250; ++i)
            ne.addMidiNote (0, 0, 0.01 * i, 0.005, 40 + i % 40, 90, err);
        olympus::McpServer nserver (ns);
        const int listed = (int) num ("limits", "transform_notes_changes_listed");
        const auto r = toolJson (toolCall (nserver, "transform_notes", "{\"track\":0,\"clip\":0,\"op\":\"transpose\",\"semitones\":1}"));
        test::check (listed == 200 && (int) r["changed"] == 250 && r["changes"].size() == listed, "transform_notes lists the reported 200 changed notes and counts all 250");
    }
    {
        // it changes nothing: no undo step, not dirty
        Session cs;
        olympus::McpServer cserver (cs);
        toolCall (cserver, "get_capabilities", "{}");
        test::check (! cs.dirty && (bool) toolCall (cserver, "undo", "{}")["isError"], "get_capabilities leaves the project clean and adds no undo step");
    }
}
