// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [108] batch (P8 slice 2): a list of tool calls that is all or nothing and one undo step. A later call sees the earlier ones; a refused call
// puts back everything before it (the tracks, the plugins, the history and the dirty flag); a dry run answers each call and changes nothing;
// the tools that write files or move the history are refused before anything runs.
inline void batchChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[108] batch: results in order, a later call sees the earlier ones, one undo step, a refused call rolls everything back "
                 "(tracks, plugins, history, dirty flag), a dry run changes nothing, file-writing tools are refused up front\n");
    juce::String err;

    const auto build = [&] (Session& s, Editor& ed)
    {
        insertcheck::prepare (s);
        ed.addTrack (exportcheck::tone ("batch", 0.2f), "Tone", err);
    };
    const auto xmlOf = [] (Session& s) { return s.toXml (juce::File())->toString(); };

    // 1. a batch applies in order; one undo takes the whole of it back, one redo puts it back
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        const auto plain = xmlOf (s);
        const auto r = toolCall (server, "batch",
            "{\"label\":\"Rough mix\",\"calls\":[{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-3}},"
            "{\"tool\":\"add_track\",\"arguments\":{\"kind\":\"midi\",\"name\":\"Keys\"}},"
            "{\"tool\":\"set_track\",\"arguments\":{\"track\":\"Keys\",\"gain_db\":-6}},"
            "{\"tool\":\"add_plugin\",\"arguments\":{\"track\":0,\"plugin\":\"Test Gain\"}},"
            "{\"tool\":\"add_marker\",\"arguments\":{\"name\":\"Verse\",\"at_seconds\":1.0}}]}");
        const auto j = toolJson (r);
        test::check (! (bool) r["isError"] && (bool) j["applied"] && (bool) j["changed"] && (int) j["calls"] == 5 && j["results"].size() == 5
                         && j["results"][3]["tool"].toString() == "add_plugin" && (int) j["results"][4]["index"] == 4 && j["undo_step"].toString() == "Rough mix",
                     "five calls: applied, five results in order, the undo step has the label given");
        test::check (s.masterDb == -3.0f && s.tracks.size() == 2 && s.tracks[1]->gainDb == -6.0f && s.tracks[0]->chain.size() == 1 && s.markers.size() == 1,
                     "a later call sees the earlier ones: the track added by call 1 is the one call 2 sets by name");
        const auto u = toolJson (toolCall (server, "undo", "{}"));
        test::check (u["undone"].toString() == "Rough mix" && ! (bool) u["can_undo"] && xmlOf (s) == plain,
                     "one undo takes all five back (the XML is byte for byte what it was) and the history is empty");
        const auto rd = toolJson (toolCall (server, "redo", "{}"));
        test::check (rd["redone"].toString() == "Rough mix" && s.masterDb == -3.0f && s.tracks.size() == 2 && s.markers.size() == 1 && s.tracks[0]->chain.size() == 1,
                     "one redo puts all five back");
    }

    // 2. a refused call rolls everything before it back, in the tracks, the plugins and the history
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        toolCall (server, "set_master", "{\"master_db\":-1}");            // one edit already in the history
        const auto plain = xmlOf (s);
        s.dirty = false;
        const auto r = toolCall (server, "batch",
            "{\"calls\":[{\"tool\":\"add_track\",\"arguments\":{\"kind\":\"midi\",\"name\":\"Keys\"}},"
            "{\"tool\":\"add_plugin\",\"arguments\":{\"track\":0,\"plugin\":\"Test Gain\"}},"
            "{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-9}},"
            "{\"tool\":\"set_track\",\"arguments\":{\"track\":7,\"gain_db\":-2}},"
            "{\"tool\":\"add_marker\",\"arguments\":{\"at_seconds\":2}}]}");
        const auto j = r["structuredContent"];
        test::check ((bool) r["isError"] && toolText (r).contains ("Call 3 (set_track) was refused") && toolText (r).contains ("Nothing was changed")
                         && (int) j["failed_call"]["index"] == 3 && j["failed_call"]["tool"].toString() == "set_track" && (bool) j["rolled_back"]
                         && j["why"].toString().isNotEmpty() && j["fix"].toString().isNotEmpty(),
                     "call 3 is refused: the answer names it, says nothing was changed, and carries why and fix as fields: " + toolText (r).toStdString());
        test::check (xmlOf (s) == plain && s.tracks.size() == 1 && s.tracks[0]->chain.empty() && s.masterDb == -1.0f && s.markers.empty() && ! s.dirty,
                     "the added track, the plugin and the master change are all gone, and the dirty flag is as it was");
        const auto u = toolJson (toolCall (server, "undo", "{}"));
        test::check (u["undone"].toString().isNotEmpty() && ! (bool) u["can_undo"] && s.masterDb == 0.0f,
                     "the history is the one it was: one step (the first set_master), no step of the batch");
    }

    // 3. a dry run answers every call and changes nothing; with a redo waiting, the redo is still there
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        toolCall (server, "set_master", "{\"master_db\":-2}");
        toolCall (server, "undo", "{}");                                  // a redo is waiting
        const auto plain = xmlOf (s);
        s.dirty = false;
        const auto r = toolJson (toolCall (server, "batch",
            "{\"dry_run\":true,\"calls\":[{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-8}},{\"tool\":\"add_marker\",\"arguments\":{\"name\":\"X\",\"at_seconds\":1}}]}"));
        test::check ((bool) r["dry_run"] && (bool) r["changed"] && ! (bool) r["applied"] && r["results"].size() == 2 && (int) r["results"][1]["result"]["added_index"] == 0,
                     "a dry run says it would change something, applies nothing, and answers each call (the marker would be number 0)");
        test::check (xmlOf (s) == plain && ! s.dirty && toolJson (toolCall (server, "redo", "{}"))["redone"].toString().isNotEmpty() && s.masterDb == -2.0f,
                     "nothing changed, the session is not dirty, and the redo that was waiting is still there");
    }

    // 4. a batch that changes nothing leaves no undo step and does not dirty the session
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        s.dirty = false;
        const auto r = toolJson (toolCall (server, "batch", "{\"calls\":[{\"tool\":\"project_info\"},{\"tool\":\"list_plugins\"},{\"tool\":\"set_master\",\"arguments\":{\"master_db\":0}}]}"));
        test::check (! (bool) r["changed"] && ! (bool) r["applied"] && r["results"].size() == 3 && ! (bool) r["can_undo"] && ! s.dirty && r["undo_step"].toString().isEmpty(),
                     "reads and a set to the value it has: no undo step, not dirty");
    }

    // 5. a batch of one, and the default label
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        toolCall (server, "batch", "{\"calls\":[{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-4}}]}");
        test::check (toolJson (toolCall (server, "undo", "{}"))["undone"].toString() == "Batch of 1 call", "the default label counts the calls");
    }

    // 6. what is refused up front changes nothing and names the call
    {
        Session s;
        Editor ed (s);
        build (s, ed);
        olympus::McpServer server (s);
        const auto plain = xmlOf (s);
        s.dirty = false;
        const auto refuses = [&] (const juce::String& args, const juce::String& needle, const char* what)
        {
            const auto r = toolCall (server, "batch", args);
            test::check ((bool) r["isError"] && toolText (r).contains (needle) && xmlOf (s) == plain && ! s.dirty,
                         juce::String (what).toStdString() + ": " + toolText (r).toStdString());
        };
        const juce::String ok = "{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-5}}";
        refuses ("{}", "'calls' must be a list", "no calls");
        refuses ("{\"calls\":[]}", "at least one call", "an empty list");
        refuses ("{\"calls\":\"set_master\"}", "'calls' must be a list", "calls that is not a list");
        refuses ("{\"calls\":[" + ok + ",{\"arguments\":{}}]}", "Call 1 has no 'tool'", "a call without a tool");
        refuses ("{\"calls\":[" + ok + ",{\"tool\":\"set_mastr\"}]}", "Call 1 names 'set_mastr', which is not a tool", "a tool that does not exist");
        refuses ("{\"calls\":[" + ok + ",{\"tool\":\"set_master\",\"arguments\":[1]}]}", "Call 1 (set_master) has 'arguments' that are not an object", "arguments that are not an object");
        for (const char* t : { "undo", "redo", "new_project", "open_project", "new_from_template", "save_project", "render_stems", "export_mix", "export_midi", "analyze_audio", "get_engine_stats", "set_clip_effects", "batch" })
            refuses ("{\"calls\":[" + ok + ",{\"tool\":\"" + juce::String (t) + "\"}]}", "Call 1 (" + juce::String (t) + ") cannot run in a batch", t);
        refuses ("{\"calls\":[" + ok + ",{\"tool\":\"set_track\",\"arguments\":{\"track\":0,\"frozen\":true}}]}", "Call 1 (set_track) cannot run in a batch", "freezing, which writes a file");
        refuses ("{\"calls\":[{\"tool\":\"add_marker\",\"arguments\":{\"name\":\"X\",\"at_seconds\":1,\"dry_run\":true}}]}", "'dry_run' of its own", "a dry_run inside a call");
        refuses ("{\"calls\":[" + ok + "],\"dry_run\":\"yes\"}", "'dry_run' must be true or false", "a dry_run that is not a boolean");
        refuses ("{\"calls\":[" + ok + "],\"label\":\"\"}", "'label' must be text of 1 to 60", "an empty label");
        refuses ("{\"calls\":[" + ok + "],\"label\":\"" + juce::String::repeatedString ("x", 61) + "\"}", "'label' must be text of 1 to 60", "a label past 60 characters");
        test::check (s.masterDb == 0.0f, "the set_master before each refused call never ran");
    }

    // 7. the server lists all its tools, batch among them
    {
        Session s;
        olympus::McpServer server (s);
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":108,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        bool named = false;
        if (tools.getArray() != nullptr)
            for (const auto& t : *tools.getArray())
                named = named || t["name"].toString() == "batch";
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount && named, "the server lists all its tools, batch among them");
    }
}
