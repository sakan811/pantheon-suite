// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [111] MCP resources and prompts (P8 slice 3): the session, the capabilities, the snapshots and the tempo map are readable documents that
// match what their tool answers; the prompts name only tools that exist; unknown names are errors.
inline void resourceChecks()
{
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[111] resources and prompts: resources/list and read serve the tools' own answers, unknown uris and prompts are errors, "
                 "every tool a prompt names exists\n");
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    Editor ed (s);
    ed.addTrack (exportcheck::tone ("res", 0.2f), "Tone", err);
    olympus::McpServer server (s);
    const auto rpc = [&] (const juce::String& method, const juce::String& params)
    {
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"" + method + "\",\"params\":" + params + "}", req);
        return server.handle (req);
    };
    juce::var init;
    init = rpc ("initialize", "{}");
    test::check (init["result"]["capabilities"].hasProperty ("resources") && init["result"]["capabilities"].hasProperty ("prompts"), "initialize declares resources and prompts");

    const auto list = rpc ("resources/list", "{}")["result"]["resources"];
    juce::StringArray uris;
    for (const auto& r : *list.getArray()) uris.add (r["uri"].toString());
    test::check (uris.size() == 7 && uris.contains ("olympus://project") && uris.contains ("olympus://capabilities") && uris.contains ("olympus://plugins") && uris.contains ("olympus://plugin_notes") && list[0]["mimeType"].toString() == "application/json", "seven resources, as JSON");
    for (const auto& pair : std::vector<std::pair<const char*, const char*>> { { "olympus://project", "project_info" }, { "olympus://capabilities", "get_capabilities" }, { "olympus://snapshots", "list_snapshots" }, { "olympus://tempo_map", "get_tempo_map" }, { "olympus://plugins", "list_plugins" }, { "olympus://plugin_notes", "plugin_notes" } })
    {
        const auto read = rpc ("resources/read", "{\"uri\":\"" + juce::String (pair.first) + "\"}");
        juce::var doc;
        juce::JSON::parse (read["result"]["contents"][0]["text"].toString(), doc);
        const auto viaTool = toolJson (toolCall (server, pair.second, "{}"));
        test::check (read["result"]["contents"][0]["uri"].toString() == pair.first && juce::JSON::toString (doc, true) == juce::JSON::toString (viaTool, true),
                     juce::String (pair.first).toStdString() + " is what " + pair.second + " answers");
    }
    const auto bad = rpc ("resources/read", "{\"uri\":\"olympus://nothing\"}");
    test::check (bad["error"]["code"].operator int() == -32002 && bad["error"]["message"].toString().contains ("olympus://nothing"), "an unknown resource is an error naming it");

    const auto prompts = rpc ("prompts/list", "{}")["result"]["prompts"];
    juce::StringArray names;
    for (const auto& p : *prompts.getArray()) names.add (p["name"].toString());
    test::check (names.joinIntoString (",") == "mix_stems,master_mix,arrange_song,design_sound,check_session", "five prompts: " + names.joinIntoString (",").toStdString());
    const auto toolList = rpc ("tools/list", "{}")["result"]["tools"];
    juce::StringArray tools;
    for (const auto& t : *toolList.getArray()) tools.add (t["name"].toString());
    for (const auto& n : names)
    {
        const auto got = rpc ("prompts/get", "{\"name\":\"" + n + "\",\"arguments\":{\"folder\":\"/music/song\",\"target_lufs\":\"-16\"}}");
        const auto text = got["result"]["messages"][0]["content"]["text"].toString();
        juce::StringArray unknown;
        for (const auto& word : juce::StringArray::fromTokens (text.replaceCharacters (".,;:()'\"", "        "), " \n", ""))
            if (word.contains ("_") && ! word.startsWith ("olympus") && ! tools.contains (word) && word != "normalise_to" && word != "dry_run" && word != "target_lufs")
                unknown.add (word);
        test::check (got["result"]["messages"][0]["role"].toString() == "user" && ! text.contains ("{arg}") && unknown.isEmpty(),
                     n.toStdString() + ": a user message with no placeholder left and only real tools; unknown words: " + unknown.joinIntoString (" ").toStdString());
    }
    const auto mix = rpc ("prompts/get", "{\"name\":\"mix_stems\",\"arguments\":{\"folder\":\"/music/song\"}}")["result"]["messages"][0]["content"]["text"].toString();
    const auto master = rpc ("prompts/get", "{\"name\":\"master_mix\"}")["result"]["messages"][0]["content"]["text"].toString();
    test::check (mix.contains ("/music/song") && master.contains ("to -14 LUFS"), "the argument is put in, and the default is used when it is left out");
    test::check (rpc ("prompts/get", "{\"name\":\"nope\"}")["error"]["code"].operator int() == -32602, "an unknown prompt is an error");
}
