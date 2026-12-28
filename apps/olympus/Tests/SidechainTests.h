// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [104] Sidechain routing (P5 slice 6): a source is refused by name when the plugin has no sidechain input (or is not installed), with
// nothing changed; a route keys the slot from the source track and clears with "none"; one undo step; describe says which plugins have an
// input. The helpers are those of [101].
namespace sidechaincheck
{
using insertcheck::is;
using insertcheck::render;

inline const juce::String noInput = "'Test Gain' has no sidechain input, so it cannot be keyed from another track.";

// Track 0 "A" (level 0.25) and track 1 "B" (level 0.125); the chains are added by each check.
inline void build (olympus::Editor& ed, juce::String& err)
{
    ed.addTrack (insertcheck::dc ("a", 0.25f), "A", err);
    ed.addTrack (insertcheck::dc ("b", 0.125f), "B", err);
}
} // namespace sidechaincheck

inline void sidechainChecks()
{
    using namespace sidechaincheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[104] Sidechain routing: a plugin without a sidechain input (or not installed) is refused by name with nothing changed, "
                 "direct, add_plugin, set_plugin_wet and route_sidechain; a route ducks by 0.25 / (1 + 10 x 0.125); none clears; one undo; "
                 "the cycle, self, master and slot refusals; describe's sidechain_input\n");
    tempFolder().getChildFile ("sidechain").createDirectory();
    juce::String err;

    // 1. the direct setter: the refusal names the plugin, and the slot, the undo history and the dirty flag are unchanged; clearing is always allowed
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.addPlugin (0, "Test Gain", -1, err);
        ed.addPlugin (0, "Test Sidechain", -1, err);
        s.dirty = false;
        const auto label = ed.undoLabel();
        test::check (! ed.setSlotSidechain (0, 0, 1, err) && err == noInput && s.tracks[0]->chain[0]->sidechainTrack == -1
                         && ! s.dirty && ed.undoLabel() == label,
                     "a source for 'Test Gain' is refused with its name, and nothing changes: " + err);
        test::check (ed.setSlotSidechain (0, 1, 1, err) && s.tracks[0]->chain[1]->sidechainTrack == 1,
                     "a plugin with a sidechain input takes its source: " + err);
        test::check (ed.setSlotSidechain (0, 0, -1, err) && s.tracks[0]->chain[0]->sidechainTrack == -1,
                     "clearing (-1) is allowed on a plugin without the input");
    }

    // 2. add_plugin, set_plugin_wet and route_sidechain through the server
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        olympus::McpServer server (s);
        s.dirty = false;
        const auto label = ed.undoLabel();
        const auto added = toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"sidechainTrack\":1}");
        test::check ((bool) added["isError"] && toolText (added).contains (noInput) && s.tracks[0]->chain.empty()
                         && ! s.dirty && ed.undoLabel() == label,
                     "add_plugin refuses a plugin without a sidechain input: the chain, undo and the dirty flag are unchanged");
        test::check (! (bool) toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Sidechain\",\"sidechainTrack\":1}")["isError"]
                         && s.tracks[0]->chain.size() == 1 && s.tracks[0]->chain[0]->sidechainTrack == 1,
                     "add_plugin with a sidechain input keeps its route");
        test::check (! (bool) toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}")["isError"] && s.tracks[0]->chain.size() == 2,
                     "a plugin without a route is added after it (slot 1)");
        const auto wet = toolCall (server, "set_plugin_wet", "{\"track\":0,\"slot\":1,\"wet\":0.5,\"sidechainTrack\":1}");
        test::check ((bool) wet["isError"] && toolText (wet).contains (noInput) && s.tracks[0]->chain[1]->wet == 1.0f
                         && s.tracks[0]->chain[1]->sidechainTrack == -1,
                     "set_plugin_wet refused with wet and a sidechain: the wet is not set either");
        const auto refused = toolCall (server, "route_sidechain", "{\"track\":\"A\",\"slot\":1,\"source\":\"B\"}");
        test::check ((bool) refused["isError"] && toolText (refused).contains (noInput) && s.tracks[0]->chain[1]->sidechainTrack == -1,
                     "route_sidechain refuses the plugin without a sidechain input by name");
        test::check (! (bool) toolCall (server, "route_sidechain", "{\"track\":\"A\",\"slot\":0,\"source\":\"none\"}")["isError"]
                         && s.tracks[0]->chain[0]->sidechainTrack == -1, "none clears the route before it is set again");
        const auto routed = toolCall (server, "route_sidechain", "{\"track\":\"A\",\"slot\":0,\"source\":\"B\"}");
        test::check (! (bool) routed["isError"] && s.tracks[0]->chain[0]->sidechainTrack == 1, "route_sidechain by name keys slot 0 from track B");
        const auto desc = toolJson (routed);
        test::check ((bool) desc["tracks"][0]["chain"][0]["sidechain_input"] && ! (bool) desc["tracks"][0]["chain"][1]["sidechain_input"],
                     "describe: sidechain_input is true for Test Sidechain and false for Test Gain");
        const auto undone = toolCall (server, "undo", "{}");
        test::check (! (bool) undone["isError"] && s.tracks[0]->chain[0]->sidechainTrack == -1 && s.tracks[0]->chain.size() == 2,
                     "one undo takes back the route and nothing else (" + toolText (undone) + ", slot 0 now " + juce::String (s.tracks[0]->chain[0]->sidechainTrack) + ")");
    }

    // 3. a route ducks the keyed track by the measured amount, and "none" clears it
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        olympus::McpServer server (s);
        toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Sidechain\"}");
        test::check (! (bool) toolCall (server, "route_sidechain", "{\"track\":0,\"slot\":0,\"source\":1}")["isError"], "route_sidechain from track 1 is accepted");
        auto r = render (s, "sidechain-duck", err);
        test::check (r.ok && is (r.stems[0].getSample (0, 4196), 0.25f / (1.0f + 10.0f * 0.125f)),
                     "the routed render ducks A: 0.25 / (1 + 10 x 0.125) = 0.1111: " + err);
        test::check (! (bool) toolCall (server, "route_sidechain", "{\"track\":0,\"slot\":0,\"source\":\"none\"}")["isError"], "route_sidechain none is accepted");
        r = render (s, "sidechain-none", err);
        test::check (r.ok && is (r.stems[0].getSample (0, 4196), 0.25f), "none clears the route: A plays 0.25 again: " + err);
    }

    // 4. the other refusals: self, cycle, master and a bad slot change nothing
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.addPlugin (0, "Test Sidechain", -1, err);
        ed.addPlugin (1, "Test Sidechain", -1, err);
        ed.addMasterPlugin ("Test Gain", -1, err);
        olympus::McpServer server (s);
        const auto self = toolCall (server, "route_sidechain", "{\"track\":0,\"slot\":0,\"source\":0}");
        test::check ((bool) self["isError"] && toolText (self).contains ("A track cannot sidechain from itself."), "a track cannot sidechain from itself");
        test::check (! (bool) toolCall (server, "route_sidechain", "{\"track\":0,\"slot\":0,\"source\":1}")["isError"], "A is keyed from B");
        const auto cycle = toolCall (server, "route_sidechain", "{\"track\":1,\"slot\":0,\"source\":0}");
        test::check ((bool) cycle["isError"] && toolText (cycle).contains ("feedback cycle") && s.tracks[1]->chain[0]->sidechainTrack == -1,
                     "B keyed from A would be a feedback cycle: refused, B unchanged");
        const auto master = toolCall (server, "route_sidechain", "{\"track\":\"master\",\"slot\":0,\"source\":1}");
        test::check ((bool) master["isError"] && toolText (master).contains ("Master bus plugins cannot have a sidechain track."), "the master bus is refused");
        const auto bad = toolCall (server, "route_sidechain", "{\"track\":0,\"slot\":9,\"source\":1}");
        test::check ((bool) bad["isError"] && s.tracks[0]->chain[0]->sidechainTrack == 1, "a slot that does not exist is refused and A keeps its route");
    }

    // 5. the server lists all its tools, route_sidechain among them
    {
        Session s;
        insertcheck::prepare (s);
        olympus::McpServer server (s);
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":104,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        bool named = false;
        if (tools.getArray() != nullptr)
            for (const auto& t : *tools.getArray())
                named = named || t["name"].toString() == "route_sidechain";
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount && named, "the server lists all its tools, route_sidechain among them");
    }
}
