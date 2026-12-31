// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The MCP server and the analysis behind it.

#include "../Support.h"

void mcpChecks()
{
    std::printf ("[8] MCP server\n");
    Session s;
    test::addTestPlugins (s.catalog);
    McpServer server (s);
    int id = 0;
    const auto call = [&] (const juce::String& tool, const juce::String& argsJson) -> juce::var
    {
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":" + juce::String (++id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + tool + "\",\"arguments\":" + argsJson + "}}", req);
        return server.handle (req)["result"];
    };
    const auto text = [] (const juce::var& r) { return r["content"][0]["text"].toString(); };
    const auto parsed = [&] (const juce::var& r) { juce::var v; juce::JSON::parse (text (r), v); return v; };

    juce::var init;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-03-26\"}}", init);
    const auto ir = server.handle (init)["result"];
    test::check (ir["serverInfo"]["name"].toString() == "olympus" && ir["protocolVersion"].toString() == "2025-03-26" && ir["capabilities"].hasProperty ("tools"), "initialize answers with the tools capability");
    juce::var list;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", list);
    const auto tools = server.handle (list)["result"]["tools"];
    test::check (tools.size() == test::kToolCount && tools[0]["inputSchema"]["type"].toString() == "object", test::fmt ("tools/list: %d tools, each with a schema", (int) tools.size()));
    bool allAnnotated = true, listPluginsReadOnly = false;
    for (const auto& t : *tools.getArray())
    {
        const auto ann = t["annotations"];
        if (! ann.isObject() || ! ann.hasProperty ("readOnlyHint") || ! ann.hasProperty ("destructiveHint")
            || ! ann.hasProperty ("idempotentHint") || ! ann.hasProperty ("openWorldHint"))
            allAnnotated = false;
        if (t["name"].toString() == "list_plugins")
            listPluginsReadOnly = (bool) ann["readOnlyHint"] && ! (bool) ann["destructiveHint"];
    }
    test::check (allAnnotated && listPluginsReadOnly, "tools/list: every tool has MCP annotations and read-only tools are marked safe");

    juce::var note;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", note);
    test::check (server.handle (note).isVoid(), "a notification gets no reply");
    juce::var unknown;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"nope\"}", unknown);
    test::check ((int) server.handle (unknown)["error"]["code"] == -32601, "an unknown method is an error");
    juce::var badReq;
    juce::JSON::parse ("[]", badReq);
    test::check ((int) server.handle (badReq)["error"]["code"] == -32600, "invalid JSON-RPC request ([]) returns -32600");
    const auto unknownWithTrack = call ("no_such_tool", "{\"track\":9}");
    test::check ((bool) unknownWithTrack["isError"] && text (unknownWithTrack).contains ("Unknown tool"),
                 "unknown tool with 'track' returns Unknown tool error");
    test::check ((bool) call ("set_master", "{\"master_db\":\"bad\"}")["isError"], "set_master rejects non-numeric string");
    test::check ((bool) call ("set_tempo", "{\"bpm\":120,\"beat\":\"bad\"}")["isError"]
                     && (bool) call ("set_time_signature", "{\"numerator\":4.5,\"denominator\":4}")["isError"]
                     && (bool) call ("set_time_signature", "{\"numerator\":true,\"denominator\":4}")["isError"],
                 "set_tempo and set_time_signature reject bad types");

    test::check (parsed (call ("list_plugins", "{}"))["installed"].size() == 2, "list_plugins");
    const auto wav = makeWav ("mcp.wav", 48000.0, 2, 48000, 0.5f, 500.0).getFullPathName().replace ("\\", "\\\\");
    const auto added = call ("add_track", "{\"file\":\"" + wav + "\",\"name\":\"Pad\"}");
    test::check (! (bool) added["isError"] && parsed (added)["tracks"].size() == 1, "add_track");
    test::check (! (bool) call ("set_chain", "{\"track\":\"pad\",\"plugins\":[\"test gain\"]}")["isError"], "set_chain, the track by name");
    const auto params = parsed (call ("list_parameters", "{\"track\":0,\"slot\":\"Test Gain\"}"));
    test::check (params["parameters"].size() == 1 && params["parameters"][0]["id"].toString() == "gain"
                     && (int) params["total"] == 1 && (int) params["returned"] == 1 && params["parameters"][0].hasProperty ("default"),
                 "list_parameters");
    const auto filteredMiss = parsed (call ("list_parameters", "{\"track\":0,\"slot\":\"Test Gain\",\"query\":\"zzz\"}"));
    test::check ((int) filteredMiss["total"] == 1 && (int) filteredMiss["returned"] == 0 && filteredMiss["parameters"].size() == 0,
                 "list_parameters query filter narrows results");
    const auto filteredHit = parsed (call ("list_parameters", "{\"track\":0,\"slot\":\"Test Gain\",\"query\":\"GAI\"}"));
    test::check ((int) filteredHit["returned"] == 1, "list_parameters query filter is case-insensitive");
    const auto set = parsed (call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"-6\"}"));
    const auto changedOnly = parsed (call ("list_parameters", "{\"track\":0,\"slot\":0,\"changed_only\":true}"));
    test::check ((int) changedOnly["returned"] == 1, "list_parameters changed_only returns modified parameters");
    test::check (std::abs (gainOf (s, 0, 0) + 6.0) < 0.2, test::fmt ("set_parameter by text: %.2f dB, the plugin shows '%s'", gainOf (s, 0, 0), set["text"].toString().toRawUTF8()));
    call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"Gain\",\"value\":0.5}");
    test::check (std::abs (gainOf (s, 0, 0)) < 0.01, "set_parameter by value, the setting by name");
    test::check (parsed (call ("list_presets", "{\"track\":0,\"slot\":0}"))["presets"].size() == 2, "list_presets");
    call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"boost\"}");
    test::check (std::abs (gainOf (s, 0, 0) - 6.0) < 0.01, "load_preset by name");
    {
        const auto st = parsed (call ("get_plugin_state", "{\"track\":0,\"slot\":0}"));
        const auto stateText = st["state"].toString();
        test::check (stateText.isNotEmpty() && st["plugin"].toString().isNotEmpty(), "get_plugin_state returns base64 text");
        call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"Gain\",\"value\":0.5}");
        call ("set_plugin_state", "{\"track\":0,\"slot\":0,\"state\":\"" + stateText + "\"}");
        test::check (std::abs (gainOf (s, 0, 0) - 6.0) < 0.01, "set_plugin_state restores the saved settings");
        test::check ((bool) call ("set_plugin_state", "{\"track\":0,\"slot\":0,\"state\":\"\"}")["isError"], "set_plugin_state with no state is an error");
        test::check ((bool) call ("set_plugin_state", "{\"track\":0,\"slot\":0,\"state\":\"!!not base64!!\"}")["isError"], "set_plugin_state with bad text is an error");
        const auto notes = parsed (call ("plugin_notes", "{}"));
        test::check (notes["guide"].toString().isNotEmpty() && notes["notes"].isArray(), "plugin_notes gives the guide and a list of notes");
    }
    call ("set_track", "{\"track\":0,\"gain_db\":-1.5,\"name\":\"Pad 1\"}");
    test::check (std::abs (s.tracks[0]->gainDb + 1.5f) < 1e-6f && s.tracks[0]->name == "Pad 1", "set_track");

    const auto saved = tempFolder().getChildFile ("mcp.olympus").getFullPathName().replace ("\\", "\\\\");
    test::check (! (bool) call ("save_project", "{\"path\":\"" + saved + "\"}")["isError"] && juce::File (saved).existsAsFile(), "save_project");
    const auto stems = tempFolder().getChildFile ("mcp-stems").getFullPathName().replace ("\\", "\\\\");
    const auto rendered = parsed (call ("render_stems", "{\"folder\":\"" + stems + "\"}"));
    test::check (rendered["stems"].size() == 1 && juce::File (rendered["stems"][0]["file"].toString()).existsAsFile() && juce::File (rendered["mix"].toString()).existsAsFile(), "render_stems writes the stem and the mix");

    const auto bad = call ("add_plugin", "{\"track\":0,\"plugin\":\"nothing\"}");
    test::check ((bool) bad["isError"] && text (bad).contains ("No plugin called"), "a tool that fails says why, as an error result: " + text (bad));
    test::check ((bool) call ("set_chain", "{\"track\":7,\"plugins\":[]}")["isError"], "a track that is not there is an error result");
    test::check ((bool) call ("open_project", "{\"path\":\"/nowhere.olympus\"}")["isError"], "a project that is not there is an error result");

    std::istringstream in ("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"ping\"}\nnot json\n{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
    std::ostringstream out;
    server.run (in, out);
    const auto lines = juce::StringArray::fromLines (out.str());
    test::check (lines.size() >= 2 && (int) juce::JSON::parse (lines[0])["id"] == 9 && (int) juce::JSON::parse (lines[1])["error"]["code"] == -32700 && ! out.str().empty() && out.str().back() == '\n', "stdio: one line per answer, a parse error answered, a notification not");
    test::check (juce::JSON::toString (juce::JSON::parse (lines[0]), true).indexOfChar ('\n') < 0, "an answer is a single line");
}

// [40] The MCP server's undo and redo: the same history as the window's (Editor). An edit is undone and redone by name; an empty history is an
// error result with the reason; adding a plugin is undoable and preserves earlier steps.
void mcpUndoChecks()
{
    std::printf ("[40] MCP undo and redo: an edit is undone and redone through the Editor; an empty history is an error result; a plugin change is undoable\n");
    tempFolder().getChildFile ("mcp-undo").createDirectory();
    juce::String err;
    const auto wav = makeWav ("mcp-undo/a.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    const auto path = wav.getFullPathName().replace ("\\", "\\\\");
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "A", err);
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto said = [] (const juce::var& r, const char* words) { return toolText (r).contains (words); };

    test::check (failed (call ("undo", "{}")) && said (call ("undo", "{}"), "Nothing to undo"), "undo with an empty history is an error result with the reason");
    test::check (! failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":1}")) && s.tracks[0]->clips.size() == 2, "add_clip: one clip more");
    const auto undone = call ("undo", "{}");
    test::check (! failed (undone) && s.tracks[0]->clips.size() == 1 && toolJson (undone)["undone"].toString() == "Add clip",
                 "undo takes the clip off again and names the edit it undid");
    test::check ((bool) toolJson (undone)["can_redo"] && ! (bool) toolJson (undone)["can_undo"], "after the undo, redo is possible and undo is not");
    const auto redone = call ("redo", "{}");
    test::check (! failed (redone) && s.tracks[0]->clips.size() == 2 && toolJson (redone)["redone"].toString() == "Add clip", "redo brings the clip back and names it");
    test::check (failed (call ("redo", "{}")) && said (call ("redo", "{}"), "Nothing to redo"), "redo with nothing undone is an error result with the reason");

    test::check (! failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}")) && s.tracks[0]->chain.size() == 1, "add_plugin puts a plugin on the track");
    const auto undonePlugin = call ("undo", "{}");
    test::check (! failed (undonePlugin) && s.tracks[0]->chain.empty()
                 && toolJson (undonePlugin)["undone"].toString() == "Add plugin"
                 && (bool) toolJson (undonePlugin)["can_undo"],
                 "adding a plugin is undone and preserves the prior clip edit");
    const auto undoneClip2 = call ("undo", "{}");
    test::check (! failed (undoneClip2) && s.tracks[0]->clips.size() == 1 && toolJson (undoneClip2)["undone"].toString() == "Add clip",
                 "the prior clip edit is still undone after undoing add_plugin");
    test::check (! failed (call ("redo", "{}")) && s.tracks[0]->clips.size() == 2
                 && ! failed (call ("redo", "{}")) && s.tracks[0]->chain.size() == 1,
                 "redo restores both the clip and the plugin");
    tempFolder().getChildFile ("mcp-undo").deleteRecursively();
}

// The timeline tools of the MCP server (added with the clip model): every one goes through the Editor and answers an error result with a
// reason when a track, clip or marker is not there. A one-second file is at 48 kHz, and the tempo is 120 bpm: a beat is 24000 samples.
void mcpTimelineChecks()
{
    std::printf ("[29] MCP timeline tools: clips, tempo, markers, loop and master; a bad index is an error result with the reason\n");
    tempFolder().getChildFile ("mcp-tl").createDirectory();
    juce::String err;
    const auto wav = makeWav ("mcp-tl/a.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    const auto path = wav.getFullPathName().replace ("\\", "\\\\");
    Session s;
    s.addTrack (wav, "A", err);
    s.addTrack (wav, "B", err);
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto said = [] (const juce::var& r, const char* words) { return toolText (r).contains (words); };

    juce::var list;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}", list);
    const auto tools = server.handle (list)["result"]["tools"];
    int known = 0;
    for (const char* n : { "add_clip", "move_clip", "split_clip", "trim_clip", "delete_clip", "set_clip", "set_tempo", "set_time_signature",
                           "add_marker", "remove_marker", "set_loop", "set_master" })
        for (auto& t : *tools.getArray())
            if (t["name"].toString() == n) ++known;
    test::check (tools.size() == test::kToolCount && known == 12, test::fmt ("tools/list: %d tools, %d of the 12 timeline tools among them", (int) tools.size(), known));

    // clips
    test::check (! failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":1}")) && s.tracks[0]->clips.size() == 2 && s.tracks[0]->clips[1].start == 48000,
                 "add_clip: a file placed at one second");
    test::check (! failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_beats\":4,\"offset_seconds\":0.25,\"length_seconds\":0.5}"))
                     && s.tracks[0]->clips.size() == 3 && s.tracks[0]->clips[2].start == 96000 && s.tracks[0]->clips[2].offset == 12000 && s.tracks[0]->clips[2].length == 24000,
                 "add_clip: at beat 4 (two seconds), from 0.25 s in the file, for 0.5 s");
    test::check (failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":0,\"length_seconds\":0}")) && said (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":0,\"length_seconds\":0}"), "more than 0")
                     && s.tracks[0]->clips.size() == 3, "add_clip: a zero length is refused, and nothing is added");
    test::check (failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":0,\"offset_seconds\":10}")) && s.tracks[0]->clips.size() == 3,
                 "add_clip: an offset past the end of the file is refused, and nothing is added");
    test::check (failed (call ("add_clip", "{\"track\":9,\"file\":\"" + path + "\",\"start_seconds\":0}")) && said (call ("add_clip", "{\"track\":9,\"file\":\"" + path + "\",\"start_seconds\":0}"), "No track 9"),
                 "add_clip: a track that is not there is an error result");
    test::check (failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":1,\"start_beats\":2}")) && said (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":1,\"start_beats\":2}"), "exactly one"),
                 "add_clip: a start in seconds and in beats at once is refused");
    test::check (failed (call ("split_clip", "{\"track\":0,\"clip\":0,\"at_seconds\":0.5}")) == false && s.tracks[0]->clips.size() == 4 && s.tracks[0]->clips[0].length == 24000
                     && s.tracks[0]->clips[1].start == 24000 && s.tracks[0]->clips[1].offset == 24000 && s.tracks[0]->clips[1].length == 24000,
                 "split_clip: the left piece keeps number 0, the right one is number 1 at the cut");
    test::check (failed (call ("split_clip", "{\"track\":0,\"clip\":0,\"at_seconds\":5}")) && said (call ("split_clip", "{\"track\":0,\"clip\":0,\"at_seconds\":5}"), "inside"),
                 "split_clip: a point outside the clip is refused with the reason");
    test::check (! failed (call ("move_clip", "{\"track\":0,\"clip\":3,\"to_track\":1,\"start_seconds\":0.5}")) && s.tracks[0]->clips.size() == 3 && s.tracks[1]->clips.size() == 2
                     && s.tracks[1]->clips[1].start == 24000, "move_clip: a clip goes to another track, appended there");
    test::check (failed (call ("move_clip", "{\"track\":0,\"clip\":9,\"start_seconds\":0}")) && said (call ("move_clip", "{\"track\":0,\"clip\":9,\"start_seconds\":0}"), "No clip 9"),
                 "move_clip: a clip that is not there is an error result");
    test::check (failed (call ("move_clip", "{\"track\":0,\"clip\":0,\"to_track\":7,\"start_seconds\":1}")) && said (call ("move_clip", "{\"track\":0,\"clip\":0,\"to_track\":7,\"start_seconds\":1}"), "No track 7"),
                 "move_clip: a track that is not there is an error result");
    test::check (! failed (call ("move_clip", "{\"track\":1,\"clip\":0,\"start_seconds\":0.25}")) && s.tracks[1]->clips[0].start == 12000, "move_clip: along its own track");
    test::check (! failed (call ("trim_clip", "{\"track\":0,\"clip\":0,\"end_seconds\":0.25}")) && s.tracks[0]->clips[0].length == 12000, "trim_clip: the right edge to 0.25 s");
    test::check (failed (call ("trim_clip", "{\"track\":0,\"clip\":0}")) && said (call ("trim_clip", "{\"track\":0,\"clip\":0}"), "Give the new"), "trim_clip: no edge given is refused");
    test::check (! failed (call ("trim_clip", "{\"track\":0,\"clip\":0,\"start_seconds\":0.1}")) && s.tracks[0]->clips[0].start == 4800 && s.tracks[0]->clips[0].offset == 4800
                     && s.tracks[0]->clips[0].length == 7200, "trim_clip: the left edge to 0.1 s, the audio stays where it is");
    test::check (failed (call ("trim_clip", "{\"track\":0,\"clip\":9,\"start_seconds\":0.1}")) && said (call ("trim_clip", "{\"track\":0,\"clip\":9,\"start_seconds\":0.1}"), "No clip 9"),
                 "trim_clip: a clip that is not there is an error result");
    test::check (! failed (call ("delete_clip", "{\"track\":0,\"clip\":1}")) && s.tracks[0]->clips.size() == 2 && s.tracks[0]->clips[1].start == 48000, "delete_clip");
    test::check (failed (call ("delete_clip", "{\"track\":0,\"clip\":42}")) && said (call ("delete_clip", "{\"track\":0,\"clip\":42}"), "No clip 42"), "delete_clip: a clip that is not there is an error result");
    test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_db\":-6,\"mute\":true,\"name\":\"Intro\"}")) && std::abs (s.tracks[0]->clips[0].gainDb + 6.0f) < 1e-4f
                     && s.tracks[0]->clips[0].mute && s.tracks[0]->clips[0].name == "Intro", "set_clip: gain, mute and name");
    test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"fade_in_seconds\":0.01}")) && s.tracks[0]->clips[0].fadeIn == 480 && s.tracks[0]->clips[0].fadeOut == 0,
                 "set_clip: a fade in of 0.01 s, the fade out left as it was");
    test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0}")) && said (call ("set_clip", "{\"track\":0,\"clip\":0}"), "Give at least one"), "set_clip: nothing to set is refused");
    test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"name\":\"  \"}")) && s.tracks[0]->clips[0].name == "Intro", "set_clip: an empty name is refused and nothing changes");

    // tempo, time signature, markers, loop, master
    test::check (! failed (call ("set_tempo", "{\"bpm\":140,\"beat\":4}")) && std::abs (s.tempo.bpmAtBeat (4.0) - 140.0) < 1e-6 && std::abs (s.tempo.bpmAtBeat (0.0) - 120.0) < 1e-6,
                 "set_tempo: 140 bpm from beat 4, 120 before it");
    test::check (failed (call ("set_tempo", "{\"bpm\":500}")) && said (call ("set_tempo", "{\"bpm\":500}"), "20 to 300"), "set_tempo: a tempo outside 20 to 300 is refused");
    test::check (failed (call ("set_tempo", "{\"bpm\":100,\"beat\":-1}")) && said (call ("set_tempo", "{\"bpm\":100,\"beat\":-1}"), "0 or more"), "set_tempo: a beat before the start is refused");
    test::check (failed (call ("set_tempo", "{\"beat\":4}")) && said (call ("set_tempo", "{\"beat\":4}"), "Give 'bpm'"), "set_tempo: no bpm is refused");
    test::check (! failed (call ("set_time_signature", "{\"numerator\":6,\"denominator\":8}")) && s.tempo.meters.front().numerator == 6 && s.tempo.meters.front().denominator == 8, "set_time_signature: 6/8");
    test::check (failed (call ("set_time_signature", "{\"numerator\":3,\"denominator\":3}")) && said (call ("set_time_signature", "{\"numerator\":3,\"denominator\":3}"), "denominator")
                     && s.tempo.meters.front().denominator == 8, "set_time_signature: a denominator that is not a power of two is refused");
    const auto verse = call ("add_marker", "{\"name\":\"Verse\",\"at_beats\":2}");
    test::check (! failed (verse) && (int) toolJson (verse)["added_index"] == 0 && s.markers.size() == 1 && s.markers[0].start == 48000, "add_marker: at beat 2, with its number in the answer");
    const auto unnamed = call ("add_marker", "{\"at_seconds\":0.5}");
    test::check (! failed (unnamed) && s.markers.size() == 2 && s.markers[0].name == "Marker" && s.markers[1].name == "Verse" && (int) toolJson (unnamed)["added_index"] == 0,
                 "add_marker: no name gives 'Marker'; the markers stay in time order");
    test::check (! failed (call ("remove_marker", "{\"marker\":0}")) && s.markers.size() == 1 && s.markers[0].name == "Verse", "remove_marker");
    test::check (failed (call ("remove_marker", "{\"marker\":5}")) && said (call ("remove_marker", "{\"marker\":5}"), "No marker 5"), "remove_marker: a marker that is not there is an error result");
    test::check (! failed (call ("set_loop", "{\"start_beats\":0,\"end_seconds\":1}")) && s.loopOn && s.loopStart == 0 && s.loopEnd == 48000, "set_loop: from 0 to one second, on by default");
    test::check (failed (call ("set_loop", "{\"start_seconds\":1,\"end_seconds\":0.5}")) && said (call ("set_loop", "{\"start_seconds\":1,\"end_seconds\":0.5}"), "after its start"),
                 "set_loop: an end before the start is refused");
    test::check (! failed (call ("set_loop", "{\"start_seconds\":0,\"end_seconds\":1,\"on\":false}")) && ! s.loopOn, "set_loop: on false switches it off");
    test::check (! failed (call ("set_master", "{\"master_db\":-3}")) && std::abs (s.masterDb + 3.0f) < 1e-4f, "set_master: -3 dB");
    test::check (failed (call ("set_master", "{\"master_db\":20}")) && said (call ("set_master", "{\"master_db\":20}"), "-100 to +12") && std::abs (s.masterDb + 3.0f) < 1e-4f,
                 "set_master: out of range is refused and the master stays");

    // the track settings go through the Editor too
    test::check (! failed (call ("set_track", "{\"track\":0,\"gain_db\":-2,\"pan\":0.5,\"mute\":true,\"solo\":true,\"name\":\"Lead\"}")) && std::abs (s.tracks[0]->gainDb + 2.0f) < 1e-4f
                     && std::abs (s.tracks[0]->pan - 0.5f) < 1e-6f && s.tracks[0]->mute && s.tracks[0]->solo && s.tracks[0]->name == "Lead", "set_track: fader, pan, mute, solo and name");
    test::check (! failed (call ("set_track", "{\"track\":0,\"name\":\"\"}")) && s.tracks[0]->name == "Lead", "set_track: an empty name leaves the name");
    test::check (failed (call ("set_track", "{\"track\":9,\"gain_db\":-1}")) && said (call ("set_track", "{\"track\":9,\"gain_db\":-1}"), "No track 9"), "set_track: a track that is not there is an error result");

    // project_info shows all of it
    const auto d = toolJson (call ("project_info", "{}"));
    test::check (d["tracks"][0]["clips"].size() == 2 && d["tempo"].size() == 2 && d["markers"].size() == 1 && ! (bool) d["loop"]["on"]
                     && std::abs ((double) d["master_db"] + 3.0) < 1e-4 && d["time_signature"].toString() == "6/8",
                 "project_info: the clips, tempo, markers, loop, master and time signature");

    // add_clip with sampleRate == 0 and start_seconds: 0 sets the session sampleRate from the first file
    {
        Session emptyRateSession;
        emptyRateSession.tracks.push_back (std::make_unique<Track>());
        emptyRateSession.tracks[0]->name = "Empty";
        McpServer emptyServer (emptyRateSession);
        const auto r0 = toolCall (emptyServer, "add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":0}");
        test::check (! (bool) r0["isError"] && std::abs (emptyRateSession.sampleRate - 48000.0) < 1e-6
                         && emptyRateSession.tracks[0]->clips.size() == 1,
                     "add_clip with sampleRate == 0 and start_seconds: 0 succeeds and sets session rate");
    }
}

// [41] Takes and the MCP track name: a take the timeline cannot take does not stop the others (the first reason is reported, the files stay);
// set_track with a blank name is refused before anything is applied (no setting changes, no undo step).
void takeAndNameChecks()
{
    std::printf ("[41] A take that cannot be placed does not stop the others, and the first reason is reported; set_track with a blank name changes nothing and pushes no undo step\n");
    tempFolder().getChildFile ("takes41").createDirectory();
    const auto good = makeWav ("takes41/good.wav", 44100.0, 2, 44100, 0.5f, 440.0);
    const auto missing = tempFolder().getChildFile ("takes41/missing.wav");   // never written: addClip cannot read it
    juce::String err;
    Session s;
    s.addEmptyTrack ("A");
    s.addEmptyTrack ("B");
    Editor ed (s);
    juce::String first;
    test::check (! ed.addClip (0, missing, 0, 0, 44100, first).valid() && first.isNotEmpty(), "a missing file cannot be added as a clip, and the reason is given");

    const std::vector<Recorder::Finished> takes { { 0, missing, 44100 }, { 1, good, 44100 } };
    juce::String problem;
    test::check (! finishRecording (takes, 0, 0, ed, problem) && s.tracks[1]->clips.size() == 1 && s.tracks[0]->clips.empty(),
                 "the first take fails, and the second one still lands on its track as a clip");
    test::check (problem == first, "the reason returned is the first take's, and the take's file is kept");
    test::check (missing.getParentDirectory().getNumberOfChildFiles (juce::File::findFiles) == 1 && good.existsAsFile(), "the files stay on disk (the good take's file is there)");

    // the first reason is kept when a later take fails for another reason too (a track that is not there)
    juce::String again;
    const std::vector<Recorder::Finished> more { { 0, missing, 44100 }, { 7, good, 44100 } };
    test::check (! finishRecording (more, 0, 0, ed, again) && again == first, "a later failure does not replace the first reason");

    // MCP set_track: a blank name is refused before the fader and pan are applied, and pushes no undo step
    Session m;
    m.addTrack (good, "M", err);
    McpServer server (m);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const float gainBefore = m.tracks[0]->gainDb, panBefore = m.tracks[0]->pan;
    const auto blank = call ("set_track", "{\"track\":0,\"gain_db\":-6,\"pan\":0.5,\"name\":\"   \"}");
    test::check (failed (blank) && toolText (blank).isNotEmpty(), "set_track with a blank name is an error result with a reason");
    test::check (m.tracks[0]->gainDb == gainBefore && m.tracks[0]->pan == panBefore && m.tracks[0]->name == "M",
                 "and the fader, pan and name are unchanged");
    test::check (failed (call ("undo", "{}")) && toolText (call ("undo", "{}")).contains ("Nothing to undo"), "and no undo step was pushed");
    missing.getParentDirectory().deleteRecursively();
}

// [43] R2.2: MCP copy_chain null-checks to_tracks and rejects non-array or empty to_tracks before touching state or undo.
void mcpCopyChainChecks()
{
    std::printf ("[43] MCP copy_chain: missing, non-array, empty or invalid to_tracks fails without touching state or undo\n");
    tempFolder().getChildFile ("mcp-copy").createDirectory();
    const auto wav = makeWav ("mcp-copy/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "A", err);
    s.addTrack (wav, "B", err);
    s.setChain (0, { "test gain" }, err);
    setGain (s, 0, 0, -6.0);
    s.setChain (1, { "test delay" }, err);

    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    test::check (! failed (call ("set_master", "{\"master_db\":-1}")), "seed undo history with a master edit");

    for (const auto* badCopy : { "{\"from_track\":0}",
                                 "{\"from_track\":0,\"to_tracks\":null}",
                                 "{\"from_track\":0,\"to_tracks\":\"1\"}",
                                 "{\"from_track\":0,\"to_tracks\":1}",
                                 "{\"from_track\":0,\"to_tracks\":true}",
                                 "{\"from_track\":0,\"to_tracks\":{}}",
                                 "{\"from_track\":0,\"to_tracks\":[]}",
                                 "{\"from_track\":0,\"to_tracks\":[1,\"\"]}",
                                 "{\"from_track\":0,\"to_tracks\":[1,null]}",
                                 "{\"from_track\":0,\"to_tracks\":[1,99]}" })
    {
        const auto r = call ("copy_chain", badCopy);
        test::check (failed (r) && toolText (r).isNotEmpty(), juce::String ("copy_chain refused: ") + badCopy);
        test::check (s.tracks[1]->chain.size() == 1 && s.tracks[1]->chain[0]->plugin == "Test Delay", "copy_chain error left target chain untouched");
    }
    test::check (! failed (call ("undo", "{}")) && std::abs (s.masterDb) < 1e-4f, "failed copy_chain did not clear undo");

    test::check (! failed (call ("copy_chain", "{\"from_track\":0,\"to_tracks\":[1]}")) && s.tracks[1]->chain.size() == 1
                     && s.tracks[1]->chain[0]->plugin == "Test Gain" && std::abs (gainOf (s, 1, 0) + 6.0) < 0.01,
                 "valid copy_chain copies chain and state");
    tempFolder().getChildFile ("mcp-copy").deleteRecursively();
}

// [47] R3.13: MCP set_chain rejects missing, non-array, or non-string plugins while preserving explicit [].
void mcpSetChainChecks()
{
    std::printf ("[47] MCP set_chain: missing, non-array or non-string plugins fails without wiping chain or undo; [] clears\n");
    tempFolder().getChildFile ("mcp-setchain").createDirectory();
    const auto wav = makeWav ("mcp-setchain/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "A", err);
    s.setChain (0, { "test gain" }, err);

    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    test::check (! failed (call ("set_master", "{\"master_db\":-1}")), "seed undo history");

    for (const auto* badChain : { "{\"track\":0}",
                                  "{\"track\":0,\"plugins\":null}",
                                  "{\"track\":0,\"plugins\":\"Test Gain\"}",
                                  "{\"track\":0,\"plugins\":123}",
                                  "{\"track\":0,\"plugins\":true}",
                                  "{\"track\":0,\"plugins\":{}}",
                                  "{\"track\":0,\"plugins\":[123]}",
                                  "{\"track\":0,\"plugins\":[null]}",
                                  "{\"track\":0,\"plugins\":[false]}",
                                  "{\"track\":0,\"plugins\":[\"Test Gain\",{}]}" })
    {
        const auto r = call ("set_chain", badChain);
        test::check (failed (r) && toolText (r).isNotEmpty(), juce::String ("set_chain refused: ") + badChain);
        test::check (s.tracks[0]->chain.size() == 1 && s.tracks[0]->chain[0]->plugin == "Test Gain", "set_chain error left track chain intact");
    }
    test::check (! failed (call ("undo", "{}")) && std::abs (s.masterDb) < 1e-4f, "failed set_chain did not clear undo");

    test::check (! failed (call ("set_chain", "{\"track\":0,\"plugins\":[]}")) && s.tracks[0]->chain.empty(),
                 "set_chain with explicit [] clears the chain");
    tempFolder().getChildFile ("mcp-setchain").deleteRecursively();
}

// [48] R3.14: findTrack, findSlot, indexArg, move_plugin and related MCP parsers reject blank/missing/non-numeric/overflow args.
void mcpIndexValidationChecks()
{
    std::printf ("[48] MCP validation: findTrack, findSlot, move_plugin, indexArg and sibling parsers reject coercible args\n");
    tempFolder().getChildFile ("mcp-idx").createDirectory();
    const auto wav = makeWav ("mcp-idx/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "A", err);
    s.addTrack (wav, "B", err);
    s.addEmptyTrack (""); // ensure whitespace-only "   " never matches an empty-named track

    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };

    // Direct Session::findTrack checks
    test::check (s.findTrack (0, err) == 0 && s.findTrack ("0", err) == 0 && s.findTrack (" 1 ", err) == 1
                     && s.findTrack ("b", err) == 1 && s.findTrack (1.0, err) == 1,
                 "findTrack accepts valid int, digit string, name and integral double");
    for (const auto& bad : { juce::var(), juce::var (false), juce::var (true), juce::var (""), juce::var ("   "),
                             juce::var (0.5), juce::var (-0.5), juce::var (std::numeric_limits<double>::quiet_NaN()),
                             juce::var (std::numeric_limits<double>::infinity()),
                             juce::var ((juce::int64) 4294967296LL), juce::var ("4294967296"),
                             juce::var ("99999999999999999999"), juce::var ("-1"),
                             juce::var (juce::Array<juce::var>()), juce::var (new juce::DynamicObject()) })
        test::check (s.findTrack (bad, err) < 0 && err.isNotEmpty(), "findTrack rejects invalid/coercible var");

    // remove_track, move_clip to_track, delete_clip indexArg
    for (const char* badTrack : { "", "   ", "4294967296" })
        test::check (failed (call ("remove_track", "{\"track\":\"" + juce::String (badTrack) + "\"}")) && s.tracks.size() == 3,
                     "remove_track rejects blank/overflow string");
    for (const char* badJson : { "{\"track\":null}", "{\"track\":false}", "{\"track\":true}", "{\"track\":0.5}",
                                 "{\"track\":{}}", "{\"track\":[]}", "{\"track\":4294967296}" })
        test::check (failed (call ("remove_track", badJson)) && s.tracks.size() == 3, juce::String ("remove_track rejects ") + badJson);
    test::check (failed (call ("move_clip", "{\"track\":1,\"clip\":0,\"to_track\":null,\"start_seconds\":0}")) && s.tracks[1]->clips.size() == 1,
                 "move_clip rejects null to_track");
    test::check (failed (call ("delete_clip", "{\"track\":0,\"clip\":0.5}")) && failed (call ("delete_clip", "{\"track\":0,\"clip\":4294967296}"))
                     && s.tracks[0]->clips.size() == 1,
                 "indexArg rejects float and int64 overflow");

    // set_track empty name no-op preserved
    test::check (! failed (call ("set_track", "{\"track\":0,\"name\":\"\"}")) && s.tracks[0]->name == "A",
                 "set_track empty name remains a valid no-op");

    // move_plugin, findSlot, add_plugin position, bypass_plugin, set_parameter, load_preset
    test::check (! failed (call ("set_chain", "{\"track\":0,\"plugins\":[\"Test Gain\",\"Test Delay\"]}")), "set two plugins for slot checks");
    for (const char* badMove : { "{\"track\":0,\"from\":1}",
                                 "{\"track\":0,\"from\":0,\"to\":null}",
                                 "{\"track\":0,\"from\":0,\"to\":false}",
                                 "{\"track\":0,\"from\":0,\"to\":\"\"}",
                                 "{\"track\":0,\"from\":0,\"to\":\"1\"}",
                                 "{\"track\":0,\"from\":0,\"to\":0.5}",
                                 "{\"track\":0,\"from\":0,\"to\":4294967296}",
                                 "{\"track\":0,\"from\":-1,\"to\":1}" })
    {
        test::check (failed (call ("move_plugin", badMove)) && s.tracks[0]->chain[0]->plugin == "Test Gain",
                     juce::String ("move_plugin rejects ") + badMove);
    }
    test::check (! failed (call ("move_plugin", "{\"track\":0,\"from\":0,\"to\":1}")) && s.tracks[0]->chain[0]->plugin == "Test Delay",
                 "valid move_plugin reorders chain");

    for (const char* badSlot : { "{\"track\":0}",
                                 "{\"track\":0,\"slot\":null}",
                                 "{\"track\":0,\"slot\":false}",
                                 "{\"track\":0,\"slot\":true}",
                                 "{\"track\":0,\"slot\":\"\"}",
                                 "{\"track\":0,\"slot\":\"   \"}",
                                 "{\"track\":0,\"slot\":0.5}",
                                 "{\"track\":0,\"slot\":4294967296}",
                                 "{\"track\":0,\"slot\":\"4294967296\"}",
                                 "{\"track\":0,\"slot\":{}}" })
    {
        test::check (failed (call ("remove_plugin", badSlot)) && s.tracks[0]->chain.size() == 2,
                     juce::String ("remove_plugin rejects ") + badSlot);
        test::check (failed (call ("list_parameters", badSlot)), juce::String ("list_parameters rejects ") + badSlot);
        test::check (failed (call ("list_presets", badSlot)), juce::String ("list_presets rejects ") + badSlot);
    }
    test::check (failed (call ("bypass_plugin", "{\"track\":0,\"slot\":\"   \",\"bypass\":true}")) && ! s.tracks[0]->chain[0]->bypass,
                 "bypass_plugin rejects blank slot");
    test::check (failed (call ("bypass_plugin", "{\"track\":0,\"slot\":0,\"bypass\":null}")) && ! s.tracks[0]->chain[0]->bypass,
                 "bypass_plugin rejects non-bool bypass");
    test::check (failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"position\":null}"))
                     && failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"position\":0.5}"))
                     && failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"position\":false}"))
                     && failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"position\":-1}"))
                     && failed (call ("add_plugin", "{\"track\":0,\"plugin\":true}"))
                     && s.tracks[0]->chain.size() == 2,
                 "add_plugin rejects bad position and non-string plugin");
    test::check (failed (call ("set_parameter", "{\"track\":0,\"slot\":1,\"parameter\":false,\"value\":0.1}"))
                     && failed (call ("set_parameter", "{\"track\":0,\"slot\":1,\"parameter\":-1.0,\"value\":0.1}"))
                     && failed (call ("set_parameter", "{\"track\":0,\"slot\":1,\"parameter\":\"4294967296\",\"value\":0.1}"))
                     && failed (call ("set_parameter", "{\"track\":0,\"slot\":1,\"parameter\":0,\"value\":null}"))
                     && failed (call ("set_parameter", "{\"track\":0,\"slot\":1,\"parameter\":0,\"text\":false}"))
                     && std::abs (gainOf (s, 0, 1)) < 0.01,
                 "set_parameter rejects boolean/negative-double/overflow parameter and non-numeric value/non-string text");
    test::check (failed (call ("load_preset", "{\"track\":0,\"slot\":1,\"preset\":false}"))
                     && failed (call ("load_preset", "{\"track\":0,\"slot\":1,\"preset\":true}"))
                     && failed (call ("load_preset", "{\"track\":0,\"slot\":1,\"preset\":-1.0}"))
                     && failed (call ("load_preset", "{\"track\":0,\"slot\":1,\"preset\":\"4294967296\"}"))
                     && std::abs (gainOf (s, 0, 1)) < 0.01,
                 "load_preset rejects boolean, negative double and overflow preset");
    test::check (! failed (call ("load_preset", "{\"track\":0,\"slot\":1,\"preset\":1.0}"))
                     && std::abs (gainOf (s, 0, 1) - 6.0) < 0.01,
                 "load_preset accepts non-negative integral double 1.0");
    test::check (! failed (call ("set_parameter", "{\"track\":0,\"slot\":1,\"parameter\":0.0,\"value\":0.5}"))
                     && std::abs (gainOf (s, 0, 1)) < 0.01,
                 "set_parameter accepts non-negative integral double 0.0");
    tempFolder().getChildFile ("mcp-idx").deleteRecursively();
}

// Pink noise that repeats after `period` samples (every line of its spectrum 1 / f in power, random phase). The file is one period and three quarters
// of an analysis frame, so the frames cover each part of the period equally often and no error of a short random sample is left: what is off is the method.
// It was at most 0.22 dB off with bands of their true width and 1.4 to 7.6 dB with whole bins summed, so 0.5 dB tells the two apart at every rate.
// `shapeDb`, if given, is a filter: how many dB a line of the spectrum gets, by its frequency at `rate`. Another `seed` is another noise.
static juce::AudioBuffer<float> pinkFile (int order, const std::function<double (double)>& shapeDb = {}, double rate = 48000.0, int seed = 1)
{
    const int period = 1 << order;
    juce::Random random (seed);
    std::vector<float> data (static_cast<size_t> (2 * period), 0.0f);
    for (int k = 1; k < period / 2; ++k)
    {
        const double phase = juce::MathConstants<double>::twoPi * random.nextDouble(), shape = shapeDb ? shapeDb (rate * k / period) : 0.0,
                     amp = std::pow (10.0, shape / 20.0) / std::sqrt (static_cast<double> (k));
        data[static_cast<size_t> (2 * k)] = data[static_cast<size_t> (2 * (period - k))] = static_cast<float> (amp * std::cos (phase));
        data[static_cast<size_t> (2 * k + 1)] = static_cast<float> (amp * std::sin (phase));
        data[static_cast<size_t> (2 * (period - k) + 1)] = -data[static_cast<size_t> (2 * k + 1)];
    }
    juce::dsp::FFT (order).performRealOnlyInverseTransform (data.data());
    float peak = 0.0f;
    for (int i = 0; i < period; ++i)
        peak = std::max (peak, std::abs (data[static_cast<size_t> (i)]));
    juce::AudioBuffer<float> buf (2, period + period * 3 / 16);
    for (int i = 0; i < buf.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            buf.setSample (ch, i, 0.5f * data[static_cast<size_t> (i % period)] / peak);
    return buf;
}

void analyzeChecks()
{
    std::printf ("[51] DSP analysis (Analyze.h)\n");

    // 1. Pink-like multi-sine + 1 kHz resonance spike (+12 dB)
    {
        constexpr double sr = 48000.0;
        constexpr int n = 48000 * 2;
        juce::AudioBuffer<float> buf (2, n);
        buf.clear();

        // Equal energy per 1/6-octave band (flat in constant-Q)
        for (int b = 0; b < analyze::kNumSpectrumBands; ++b)
        {
            const double f = 20.0 * std::pow (2.0, b / 6.0);
            if (f > 18000.0)
                break;
            const double phase = b * 1.2345;
            const float amp = (std::abs (f - 1000.0) < 80.0) ? 0.08f : 0.02f;
            for (int i = 0; i < n; ++i)
            {
                const float s = amp * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * f * i / sr + phase));
                buf.addSample (0, i, s);
                buf.addSample (1, i, s);
            }
        }

        const auto r = analyze::analyzeBuffer (buf, sr, "flat", -14.0);
        test::check (r.valid, "analyzeBuffer returns valid result");
        bool found1kRing = false;
        for (const auto& ring : r.resonanceRings)
            if (std::abs (ring.freqHz - 1000.0) < 160.0 && ring.standOutDb >= 4.0)
                found1kRing = true;
        test::check (found1kRing, "resonance spike at 1 kHz detected as ring");
        test::check (juce::JSON::toString (r.toVar()).contains ("resonance_rings"), "toVar serializes spectrum and rings");
    }

    // 1b. The targets are the suite's curves, so Olympus and Themis compare a master with the same curve and tolerance
    {
        const std::pair<const char*, const char*> targets[] = { { "flat", "Flat (pink)" }, { "modern_pop", "Modern Pop / Streaming" }, { "electronic", "EDM / Club" },
                                                                { "rock", "Rock" }, { "acoustic", "Acoustic / Jazz" }, { "pop", "Modern Pop / Streaming" }, { "streaming", "Modern Pop / Streaming" } };
        for (const auto& [key, name] : targets)
        {
            const auto profile = analyze::getTargetProfile (key);
            double worst = 1.0e9;
            for (const auto& t : pdsp::tonalTargets())
                if (t.name == name)
                {
                    worst = 0.0;
                    for (size_t b = 0; b < t.medianDb.size(); ++b)
                        worst = std::max ({ worst, std::abs (profile.targetDb[b] - t.medianDb[b]), std::abs (profile.toleranceDb[b] - t.halfWidthDb[b]) });
                }
            const juce::String wanted = juce::String (name).startsWith ("Modern") ? "modern_pop" : key;
            test::check (worst < 1.0e-4 && profile.name == wanted, test::fmt ("target '%s' is the suite's %s curve and tolerance (%.4f dB off)", key, name, worst));
        }
        const auto edm = analyze::getTargetProfile ("electronic");
        test::check (std::abs (edm.targetDb.front() - edm.targetDb.back() - 6.0) < 1.0e-4 && std::abs (analyze::getTargetProfile ("flat").toleranceDb.front() - 3.0) < 1.0e-4,
                     "electronic is 6 dB higher at 20 Hz than at 20 kHz, and flat allows 3 dB");
    }

    // 1c. The bands are measured right at every sample rate, the low ones included, where a band is a few FFT bins wide or less
    {
        const auto worstOff = [] (const analyze::AnalysisResult& r, double toHz)
        {
            std::pair<double, double> worst { 0.0, 0.0 }; // dB off flat, and where
            for (size_t b = 0; b < r.measuredDb.size() && r.bandFreqsHz[b] <= toHz; ++b)
                if (std::abs (r.measuredDb[b]) > std::abs (worst.first))
                    worst = { r.measuredDb[b], r.bandFreqsHz[b] };
            return worst;
        };
        for (const auto& [sr, order] : { std::pair<double, int> { 44100.0, 16 }, { 48000.0, 16 }, { 96000.0, 17 }, { 192000.0, 18 } })
        {
            const auto [off, hz] = worstOff (analyze::analyzeBuffer (pinkFile (order), sr, "flat"), 101.0);
            test::check (std::abs (off) <= 0.5, test::fmt ("pink noise at %.0f Hz reads flat from 20 to 100 Hz within 0.5 dB (worst %.2f dB, at %.0f Hz)", sr, off, hz));
        }
        // The 0 dB range reaches 5 kHz: the bands that an 8 kHz file cannot hold must not move the ones it does
        const auto [off, hz] = worstOff (analyze::analyzeBuffer (pinkFile (16), 8000.0, "flat"), 3600.0);
        test::check (std::abs (off) <= 0.5, test::fmt ("pink noise at 8000 Hz reads flat up to 3.6 kHz within 0.5 dB (worst %.2f dB, at %.0f Hz)", off, hz));

        // 1d. A band above what the file's rate carries was not measured: it is not "ok" at 0 dB, and nothing is advised for it
        const auto low = analyze::analyzeBuffer (pinkFile (16), 8000.0, "flat");
        const auto lowJson = low.toVar();
        const auto high = lowJson["spectrum"]["bands"][5];
        test::check (low.bands[5].status == "not_measured" && high["status"].toString() == "not_measured" && high["measured_db"].isVoid() && high["delta_db"].isVoid() && high["target_db"].isVoid()
                         && lowJson["stereo"]["band_correlation"]["High"].isVoid(),
                     "the High band of an 8 kHz file is not measured: null numbers, no correlation");
        test::check (low.bands[4].status == "ok" && low.bands[3].status == "ok" && ! lowJson["spectrum"]["bands"][4]["measured_db"].isVoid(),
                     "the bands an 8 kHz file does reach are still judged");
        test::check (std::none_of (low.recommendations.begin(), low.recommendations.end(), [] (const auto& rec) { return rec.category == "tonal_balance"; }),
                     "no advice is given on a band that was not measured");
        const auto harshOf = [] (const juce::var& json) { return json["spectrum"]["harshness"]; };
        test::check (harshOf (lowJson)["detected"].isVoid() && harshOf (lowJson)["jump_db"].isVoid() && harshOf (lowJson)["worst_freq_hz"].isVoid(),
                     "harshness, 4 to 10 kHz, is not measured in an 8 kHz file either: null numbers");

        // 1e. Harsh is what stands above both sides of 4 to 10 kHz. A steep fall or rise there is a dull or a thin sound, and no cut mends it
        const auto harsh = [&] (const std::function<double (double)>& shapeDb, double sr = 48000.0) { return analyze::analyzeBuffer (pinkFile (16, shapeDb, sr), sr, "flat"); };
        const auto lowPass = [] (double at) { return [at] (double hz) { return -10.0 * std::log10 (1.0 + std::pow (hz / at, 8.0)); }; };   // 24 dB per octave
        const auto highPass = [] (double at) { return [at] (double hz) { return -10.0 * std::log10 (1.0 + std::pow (at / hz, 8.0)); }; };
        const auto bump = [] (double at, double db, double tilt) { return [=] (double hz) { return tilt * std::log2 (hz / 1000.0) + db * std::exp (-std::pow (std::log2 (hz / at) / 0.25, 2.0)); }; };
        const auto advised = [] (const analyze::AnalysisResult& r) { return std::any_of (r.recommendations.begin(), r.recommendations.end(), [] (const auto& rec) { return rec.category == "harshness"; }); };
        for (const double at : { 3000.0, 4000.0, 5000.0, 7000.0 })
        {
            const auto dull = harsh (lowPass (at));
            test::check (! dull.harshness.detected && ! advised (dull) && dull.harshness.jumpDb < 2.0, test::fmt ("a low-pass at %.0f Hz is not harsh (%.1f dB)", at, dull.harshness.jumpDb));
        }
        // Without the whole upper side a spike and a rise look alike, so nothing is said: not "not harsh" either
        for (const double sr : { 16000.0, 22050.0, 24000.0 })
        {
            const auto unknown = harsh (highPass (10000.0), sr);
            test::check (! unknown.harshness.measured && ! advised (unknown) && harshOf (unknown.toVar())["detected"].isVoid(), test::fmt ("a file at %.0f Hz does not say whether it is harsh", sr));
        }
        for (const double sr : { 32000.0, 44100.0, 96000.0 })
        {
            const auto rise = harsh (highPass (10000.0), sr), spike = harsh (bump (6500.0, 17.0, 0.0), sr);
            test::check (rise.harshness.measured && ! rise.harshness.detected && spike.harshness.detected, test::fmt ("at %.0f Hz a rise is not harsh and a spike is", sr));
        }
        // High reaches 20 kHz, this file 8: what is advised for it must lie in the file
        const auto dark = harsh (lowPass (5000.0), 16000.0);
        bool advisedHigh = false, inFile = true;
        for (const auto& rec : dark.recommendations)
            if (rec.category == "tonal_balance" && rec.action.startsWith ("High"))
            {
                advisedHigh = true;
                inFile = rec.action.fromLastOccurrenceOf ("around ", false, false).getDoubleValue() < 7200.0;
            }
        test::check (advisedHigh && inFile, "the advice for a band the file reaches in part names a frequency the file has");
        const auto thin = harsh (highPass (10000.0));
        test::check (! thin.harshness.detected && thin.harshness.jumpDb < 2.0, test::fmt ("nor is a high-pass at 10 kHz (%.1f dB)", thin.harshness.jumpDb));
        for (const double tilt : { 0.0, -3.0 })
            for (const double at : { 5000.0, 6500.0, 8000.0 })
            {
                const auto spiky = harsh (bump (at, 17.0, tilt));
                test::check (spiky.harshness.detected && advised (spiky) && std::abs (std::log2 (spiky.harshness.worstFreqHz / at)) < 0.2,
                             test::fmt ("a 17 dB spike at %.0f Hz on a tilt of %.0f dB per octave is harsh (%.1f dB, at %.0f Hz)", at, tilt, spiky.harshness.jumpDb, spiky.harshness.worstFreqHz));
            }
    }

    // 2. Out-of-phase stereo sine (L = +sin, R = -sin)
    {
        constexpr double sr = 48000.0;
        constexpr int n = 48000;
        juce::AudioBuffer<float> buf (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float s = 0.25f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / sr));
            buf.setSample (0, i, s);
            buf.setSample (1, i, -s);
        }
        const auto r = analyze::analyzeBuffer (buf, sr);
        test::check (r.stereoCorrelationMean < -0.95, "out-of-phase stereo correlation near -1.0");
        test::check (r.monoLossDb > 40.0, "out-of-phase stereo reports high mono loss");
        bool hasPhaseRec = false;
        for (const auto& rec : r.recommendations)
            if (rec.category == "phase" && rec.severity == "bad")
                hasPhaseRec = true;
        test::check (hasPhaseRec, "out-of-phase stereo emits bad phase recommendation");
    }

    // 3. Clipped / hot signal (1.5f peak)
    {
        constexpr double sr = 48000.0;
        constexpr int n = 24000;
        juce::AudioBuffer<float> buf (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float s = 1.5f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / sr));
            buf.setSample (0, i, s);
            buf.setSample (1, i, s);
        }
        const auto r = analyze::analyzeBuffer (buf, sr);
        test::check (r.truePeakDb > 0.0, "clipped signal true peak > 0 dBTP");
        test::check (r.clippedSamples > 0, "clipped signal counts clipped samples");
        bool hasBadHeadroom = false;
        for (const auto& rec : r.recommendations)
            if (rec.category == "headroom" && rec.severity == "bad")
                hasBadHeadroom = true;
        test::check (hasBadHeadroom, "clipped signal emits bad headroom recommendation");
    }

    // 4. BS.1770-4 LUFS accuracy at 44.1 kHz and 48 kHz on -20 dBFS 1 kHz stereo sine (amp = 0.1f)
    for (double sr : { 44100.0, 48000.0 })
    {
        const int n = static_cast<int> (sr * 2.0);
        juce::AudioBuffer<float> buf (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float s = 0.1f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / sr));
            buf.setSample (0, i, s);
            buf.setSample (1, i, s);
        }
        const auto r = analyze::analyzeBuffer (buf, sr);
        test::check (std::abs (r.integratedLufs - (-20.0)) <= 0.02,
                     "LUFS at " + juce::String (sr, 0) + " Hz within +/- 0.02 LU of -20.0 (got " + juce::String (r.integratedLufs, 3) + ")");
    }

    // 5. Silence & NaN/Inf buffer safety
    {
        juce::AudioBuffer<float> nanBuf (2, 8192);
        nanBuf.clear();
        nanBuf.setSample (0, 100, std::numeric_limits<float>::quiet_NaN());
        nanBuf.setSample (1, 200, std::numeric_limits<float>::infinity());
        const auto rNan = analyze::analyzeBuffer (nanBuf, 48000.0);
        test::check (rNan.valid && std::isfinite (rNan.integratedLufs) && std::isfinite (rNan.truePeakDb)
                         && std::isfinite (rNan.stereoCorrelationMean) && std::isfinite (rNan.rmsDistanceDb)
                         && ! rNan.spectrumMeasured && rNan.bands[0].status == "not_measured",
                     "silence/NaN buffer produces finite outputs without crashing, and says the spectrum was not measured");
        const auto silentJson = rNan.toVar();
        const auto* specObj = silentJson["spectrum"].getDynamicObject();
        test::check (specObj != nullptr && specObj->getProperty ("status").toString() == "not_measured"
                         && specObj->getProperty ("rms_distance_db").isVoid()
                         && silentJson["spectrum"]["bands"][0]["measured_db"].isVoid()
                         && silentJson["spectrum"]["bands"][0]["status"].toString() == "not_measured",
                     "a silent file reports not_measured with null spectrum numbers, not a perfect balance at 0 dB");

        juce::AudioBuffer<float> emptyBuf;
        const auto rEmpty = analyze::analyzeBuffer (emptyBuf, 0.0);
        test::check (! rEmpty.valid && std::isfinite (rEmpty.integratedLufs), "empty/0-rate buffer handled safely");

        const auto rNaNSr = analyze::analyzeBuffer (nanBuf, std::numeric_limits<double>::quiet_NaN());
        const auto rInfSr = analyze::analyzeBuffer (nanBuf, std::numeric_limits<double>::infinity());
        test::check (! rNaNSr.valid && ! rInfSr.valid, "NaN and +Inf sampleRate rejected cleanly");

        juce::AudioBuffer<float> hardPan (2, 48000);
        hardPan.clear();
        for (int i = 0; i < 48000; ++i)
            hardPan.setSample (0, i, 0.25f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0)));
        const auto rHardPan = analyze::analyzeBuffer (hardPan, 48000.0);
        test::check (std::abs (rHardPan.stereoCorrelationMean) < 1e-6 && std::abs (rHardPan.stereoCorrelationMin) < 1e-6
                         && std::abs (rHardPan.bandCorrelation[2]) < 1e-6 && rHardPan.lrBalanceDb <= 60.0,
                     "hard-panned stereo reports 0.0 correlation and clamped L/R balance");

        // BS.1770-4: a steady tone has one short-term level, so LRA ~ 0 and the short-term max matches the integrated value
        juce::AudioBuffer<float> steady (1, 48000 * 4);
        for (int i = 0; i < steady.getNumSamples(); ++i)
            steady.setSample (0, i, 0.2f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0)));
        const auto rSteady = analyze::analyzeBuffer (steady, 48000.0);
        test::check (rSteady.valid && rSteady.lraLu < 0.5
                         && std::abs (rSteady.shortTermMaxLufs - rSteady.integratedLufs) < 0.5,
                     "a steady tone has ~0 LRA and its short-term max matches the integrated loudness (half-length hop, mean-relative gate)");

        // Masking reads both channels: hard-panned is ~3 dB below centred at the same amplitude, not ~6 (the mid-only read)
        juce::AudioBuffer<float> centre (2, 48000);
        for (int i = 0; i < 48000; ++i)
        {
            const float x = 0.25f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0));
            centre.setSample (0, i, x);
            centre.setSample (1, i, x);
        }
        analyze::TrackSummary sumPan, sumCentre;
        std::array<double, pdsp::bands::kCount> bandsPan {}, bandsCentre {};
        double loudPan = -120.0, loudCentre = -120.0;
        analyze::analyzeTrackForMasking ("pan", hardPan, 48000.0, sumPan, bandsPan, loudPan);
        analyze::analyzeTrackForMasking ("centre", centre, 48000.0, sumCentre, bandsCentre, loudCentre);
        test::check (std::abs ((bandsCentre[2] - bandsPan[2]) - 3.0) < 1.0,
                     "a hard-panned track reads ~3 dB below the centred one in its band, not ~6 (both channels are measured)");
    }

    // 6. Multitrack masking check at 350 Hz (Low-Mid)
    {
        constexpr double sr = 48000.0;
        constexpr int n = 48000;
        juce::AudioBuffer<float> t1 (2, n), t2 (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float s1 = 0.2f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 350.0 * i / sr));
            const float s2 = 0.18f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 355.0 * i / sr));
            t1.setSample (0, i, s1);
            t1.setSample (1, i, s1);
            t2.setSample (0, i, s2);
            t2.setSample (1, i, s2);
        }
        const auto mr = analyze::analyzeMasking ({ { "Guitar", t1 }, { "Keys", t2 } }, sr);
        test::check (mr.tracks.size() == 2, "analyzeMasking summarizes both tracks");
        bool foundLowMidConflict = false;
        for (const auto& c : mr.conflicts)
            if (c.band == "Low-Mid" && c.overlapDb <= 6.0)
                foundLowMidConflict = true;
        test::check (foundLowMidConflict, "analyzeMasking detects Low-Mid masking conflict at 350 Hz");
        test::check (juce::JSON::toString (mr.toVar()).contains ("Low-Mid"), "MaskingResult::toVar serializes conflicts");
    }
}

void mcpAnalyzeAudioChecks()
{
    std::printf ("[52] MCP analyze_audio: direct file, session mix/stems/masking, single track, and error validation\n");
    tempFolder().getChildFile ("mcp-analyze").createDirectory();
    const auto wavA = makeWav ("mcp-analyze/a.wav", 48000.0, 2, 48000, 0.2f, 400.0);
    const auto wavB = makeWav ("mcp-analyze/b.wav", 48000.0, 2, 48000, 0.18f, 405.0);
    const auto pathA = wavA.getFullPathName().replace ("\\", "\\\\");

    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wavA, "Guitar", err);
    s.addTrack (wavB, "Keys", err);
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };

    test::check (! failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}")), "add_plugin puts Test Gain on track 0");

    // 1. Direct WAV file analysis
    {
        const auto r = call ("analyze_audio", "{\"file\":\"" + pathA + "\",\"target\":\"electronic\",\"target_lufs\":-12.0}");
        const auto j = toolJson (r);
        test::check (! failed (r) && (bool) j["valid"] && j["target_name"].toString() == "electronic"
                         && j["loudness"].isObject() && j["peaks"].isObject()
                         && j["spectrum"].isObject() && j["stereo"].isObject() && j["recommendations"].isArray(),
                     "analyze_audio on file returns loudness, peaks, spectrum, stereo, and recommendations");
    }

    // 2. Full session analysis (mix + tracks + masking)
    {
        const auto r = call ("analyze_audio", "{}");
        const auto j = toolJson (r);
        test::check (! failed (r) && j["mix"].isObject() && (bool) j["mix"]["valid"]
                         && j["tracks"].isArray() && j["tracks"].size() == 2
                         && j["masking"].isObject() && j["masking"]["conflicts"].isArray()
                         && ! j["masking"]["conflicts"].getArray()->isEmpty(),
                     "analyze_audio on 2-track session returns mix, 2 track summaries, and masking conflicts");
    }

    // 3. Single track analysis
    {
        const auto r = call ("analyze_audio", "{\"track\":0}");
        const auto j = toolJson (r);
        test::check (! failed (r) && (bool) j["valid"] && j["loudness"].isObject() && ! j.hasProperty ("mix"),
                     "analyze_audio on track 0 returns single-track analysis");
    }

    // 4. Error cases: muted track, invalid target, and file + track both given
    {
        s.tracks[0]->mute = true;
        const auto rMuted = call ("analyze_audio", "{\"track\":0}");
        test::check (failed (rMuted) && toolText (rMuted).contains ("muted"),
                     "analyze_audio on muted track returns error");
        s.tracks[0]->mute = false;

        const auto rBadTarget = call ("analyze_audio", "{\"file\":\"" + pathA + "\",\"target\":\"unknown_genre\"}");
        test::check (failed (rBadTarget), "analyze_audio with invalid target returns isError");

        const auto rBoth = call ("analyze_audio", "{\"file\":\"" + pathA + "\",\"track\":0}");
        test::check (failed (rBoth), "analyze_audio with both file and track returns isError");

        const auto rBlankTrack = call ("analyze_audio", "{\"track\":\"\"}");
        test::check (failed (rBlankTrack), "analyze_audio with empty track string returns isError");
    }

    // 5. The tonal curve is averaged as Themis averages it: the mid signal, each frame by its shape and not by its level
    {
        using Curve = decltype (analyze::AnalysisResult::measuredDb);
        constexpr double sr = 48000.0;
        const auto curveOf = [] (const juce::AudioBuffer<float>& b) { return analyze::analyzeBuffer (b, sr, "flat").measuredDb; };
        const auto apart = [] (const Curve& x, const Curve& y)
        {
            double worst = 0.0;
            for (size_t b = 0; b < x.size(); ++b)
                worst = std::max (worst, std::isfinite (x[b]) && std::isfinite (y[b]) ? std::abs (x[b] - y[b]) : 1.0e9);
            return worst;
        };
        // `first` and then `second`, each repeated to some 5.5 s, so that the frames that hold both are few
        const auto joined = [] (const juce::AudioBuffer<float>& first, const juce::AudioBuffer<float>& second)
        {
            constexpr int period = 1 << 16, half = 4 * period;
            juce::AudioBuffer<float> both (2, 2 * half);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 2 * half; ++i)
                    both.setSample (ch, i, (i < half ? first : second).getSample (ch, i % period));
            return both;
        };
        const auto scaled = [] (juce::AudioBuffer<float> b, float gain) { b.applyGain (gain); return b; };
        const auto outOfPhase = [] (juce::AudioBuffer<float> b) { b.applyGain (1, 0, b.getNumSamples(), -1.0f); return b; };

        const auto pink = pinkFile (16);
        const auto dull = pinkFile (16, [] (double hz) { return hz > 500.0 ? -4.0 * std::log2 (hz / 500.0) : 0.0; }, sr, 2);

        auto wide = pink;
        const auto highs = pinkFile (16, [] (double hz) { return -10.0 * std::log10 (1.0 + std::pow (5000.0 / hz, 8.0)); }, sr, 3);
        wide.addFrom (0, 0, highs, 0, 0, highs.getNumSamples());
        wide.addFrom (1, 0, highs, 1, 0, highs.getNumSamples(), -1.0f);
        const double widened = apart (curveOf (wide), curveOf (pink));
        test::check (widened <= 0.1, test::fmt ("highs that are only in the side do not change the tonal curve (%.3f dB)", widened));

        // What a curve says of a file's shape: the share of the whole each band has
        const auto sharesOf = [] (const Curve& db)
        {
            Curve shares {};
            for (size_t b = 0; b < db.size(); ++b)
                shares[b] = std::pow (10.0, db[b] / 10.0);
            const double sum = std::accumulate (shares.begin(), shares.end(), 0.0);
            for (double& v : shares)
                v /= sum;
            return shares;
        };
        const auto loudShares = sharesOf (curveOf (joined (pink, pink))), dullShares = sharesOf (curveOf (joined (dull, dull)));
        Curve expected {};
        for (size_t b = 0; b < expected.size(); ++b)
            expected[b] = 10.0 * std::log10 (0.5 * (loudShares[b] + dullShares[b]));
        analyze::detail::normalizeMidBand (expected);
        const auto song = joined (pink, scaled (dull, 0.1f));
        const double off = apart (curveOf (song), expected), fromLoud = apart (curveOf (song), curveOf (pink));
        test::check (off <= 0.3 && fromLoud > 1.0, test::fmt ("a half that is 20 dB quieter counts as much as the loud one (%.2f dB off the mean of the two shapes, %.2f dB from the loud half)", off, fromLoud));

        for (const float gain : { 0.05f, 2.0f })
        {
            const double moved = apart (curveOf (scaled (song, gain)), curveOf (song));
            test::check (moved <= 0.01, test::fmt ("a gain of %.2f on the whole file does not move the curve (%.4f dB)", gain, moved));
        }

        // ... nor does it change which signal a file with next to no mid is read by
        auto nearlySide = outOfPhase (pink);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < nearlySide.getNumSamples(); ++i)
                nearlySide.addSample (ch, i, 0.003f * dull.getSample (0, i));
        const double switched = apart (curveOf (scaled (nearlySide, 0.05f)), curveOf (nearlySide));
        test::check (switched <= 0.01, test::fmt ("... nor the curve of a file with a mid some 50 dB down (%.4f dB)", switched));

        const double noMid = apart (curveOf (outOfPhase (song)), curveOf (song));
        test::check (noMid <= 0.01, test::fmt ("a file without a mid is read by its channels, each frame as much as another (%.4f dB)", noMid));
        // A 16-bit file rounds both channels down, which leaves half a step of noise in the middle: that is not its sound
        auto rounded = outOfPhase (song);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < rounded.getNumSamples(); ++i)
                rounded.setSample (ch, i, std::floor (rounded.getSample (ch, i) * 32768.0f) / 32768.0f);
        const double sixteen = apart (curveOf (rounded), curveOf (song));
        test::check (sixteen <= 0.3, test::fmt ("... nor is the rounding of a 16-bit file taken for its mid (%.2f dB)", sixteen));
        // Its mid is that of the same file with silence there, the frames over the join included
        const double partly = apart (curveOf (joined (pink, outOfPhase (dull))), curveOf (joined (pink, scaled (dull, 0.0f))));
        test::check (partly <= 0.01, test::fmt ("a part without a mid adds nothing to a file that has one elsewhere (%.4f dB)", partly));

        // The gate runs with the song: before the loud part a passage 50 dB down is the sound, after it the tail of a fade
        const auto far = scaled (dull, 0.00316f);
        const double intro = apart (curveOf (joined (far, pink)), curveOf (joined (dull, pink))), outro = apart (curveOf (joined (pink, far)), curveOf (joined (pink, scaled (dull, 0.0f))));
        test::check (intro <= 0.3, test::fmt ("an intro 50 dB below the song counts as much as one at its level (%.2f dB)", intro));
        test::check (outro <= 0.3, test::fmt ("... and the same passage at the end does not count (%.2f dB)", outro));

        juce::AudioBuffer<float> mono (1, song.getNumSamples());
        mono.copyFrom (0, 0, song, 0, 0, song.getNumSamples());
        const double asMono = apart (curveOf (mono), curveOf (song));
        test::check (asMono <= 0.01, test::fmt ("a mono file reads as the same sound in two channels (%.4f dB)", asMono));
    }

    tempFolder().getChildFile ("mcp-analyze").deleteRecursively();
}

// [57] The server's guards, from the 2026-11-21 hunt: a file whose header lies is refused instead of allocated; the arrays that
// instantiate plugins are capped; text a plugin does not read back is refused with nothing changed; a notification is never
// answered and a protocol version the server does not speak is answered with its own; a missing 'file' is named; and the tools
// that touch a hosted plugin instance hold the session's lock.
void mcpGuardsChecks()
{
    std::printf ("[57] MCP guards: the lying WAV header, the caps on set_chain and copy_chain, the text that must round-trip, the protocol, the lock on an instance\n");
    const auto dir = tempFolder().getChildFile ("mcp-guards");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("mcp-guards/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    const auto path = wav.getFullPathName().replace ("\\", "\\\\");
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto said = [] (const juce::var& r, const char* words) { return toolText (r).contains (words); };
    const auto asked = [] (McpServer& srv, const juce::String& json) { juce::var v; juce::JSON::parse (json, v); return srv.handle (v); };

    // 1. add_track names the argument it is missing instead of talking about a file it never looked at
    {
        const auto missing = call ("add_track", "{}");
        test::check (failed (missing) && said (missing, "Give 'file'"), "add_track with no 'file' asks for it: " + toolText (missing));
        const auto notText = call ("add_track", "{\"file\":5}");
        test::check (failed (notText) && said (notText, "path"), "add_track with a 'file' that is not a path says so: " + toolText (notText));
        const auto blank = call ("add_track", "{\"file\":\"\"}");
        test::check (failed (blank) && ! said (blank, "contains no audio"), "add_track with a blank path does not report an empty file: " + toolText (blank));
        const auto null = call ("add_track", "{\"file\":null}");
        test::check (failed (null) && s.tracks.size() == 0, "a null 'file' is refused and makes no track");
        test::check (! failed (call ("add_track", "{\"file\":\"" + path + "\",\"name\":\"A\"}")) && s.tracks.size() == 1,
                     "add_track still adds a track from a real file");
    }

    // 2. analyze_audio refuses what Session::readAudio refuses, instead of allocating what a header claims
    {
        const auto claimed = writeRawWav ("mcp-guards/claim.wav", 48000, 200000000, 0); // 44 bytes claiming 200 MB
        const auto longHead = writeRawWav ("mcp-guards/long.wav", 8000, 240000000, 1);   // claims 60M samples: over two hours at 8 kHz
        const auto manyChannels = writeHugeChannelWav ("mcp-guards/channels.wav");
        const auto empty = writeRawWav ("mcp-guards/empty.wav", 48000, 0, 0);
        const auto jsonOf = [] (const juce::File& f) { return "{\"file\":\"" + f.getFullPathName().replace ("\\", "\\\\") + "\"}"; };
        const auto asFile = [&] (const juce::File& f) { return call ("analyze_audio", jsonOf (f)); };
        const auto claim = asFile (claimed);
        test::check (failed (claim) && said (claim, "corrupt"), "analyze_audio refuses a WAV whose header claims more than the file holds: " + toolText (claim));
        const auto tooLong = asFile (longHead);
        test::check (failed (tooLong) && said (tooLong, "two hours"), "analyze_audio refuses the frames a header declares beyond two hours: " + toolText (tooLong));
        const auto channels = asFile (manyChannels);
        test::check (failed (channels) && said (channels, "corrupt"), "analyze_audio refuses a header with 30000 channels: " + toolText (channels));
        const auto nothing = asFile (empty);
        test::check (failed (nothing), "analyze_audio refuses a header with no samples: " + toolText (nothing));
        const auto stillWorks = asFile (wav);
        test::check (! failed (stillWorks) && (bool) toolJson (stillWorks)["valid"], "analyze_audio still reads a whole file it is given");
    }

    // 3. the arrays that instantiate one plugin (or copy a chain onto one track) per entry are capped
    {
        const auto chainOf = [] (int n) { juce::String items; for (int i = 0; i < n; ++i) items += (i > 0 ? ", " : "") + juce::String ("\"Test Gain\""); return items; };
        const auto over = call ("set_chain", "{\"track\":0,\"plugins\":[" + chainOf (65) + "]}");
        test::check (failed (over) && said (over, "64") && s.tracks[0]->chain.size() == 0,
                     "set_chain refuses 65 plugins with the limit in the reason and leaves the chain alone: " + toolText (over));
        const auto atTheCap = call ("set_chain", "{\"track\":0,\"plugins\":[" + chainOf (64) + "]}");
        test::check (! failed (atTheCap) && s.tracks[0]->chain.size() == 64, "set_chain still takes a chain of 64");
        test::check (! failed (call ("set_chain", "{\"track\":0,\"plugins\":[]}")) && s.tracks[0]->chain.size() == 0, "and [] still clears it");
        juce::String targets;
        for (int i = 0; i < 129; ++i) targets += (i > 0 ? ", " : "") + juce::String ("0");
        const auto wide = call ("copy_chain", "{\"from_track\":0,\"to_tracks\":[" + targets + "]}");
        test::check (failed (wide) && said (wide, "128"), "copy_chain refuses 129 target tracks with the limit in the reason: " + toolText (wide));
        const auto second = call ("add_track", "{\"file\":\"" + path + "\",\"name\":\"B\"}");
        test::check (! failed (second) && s.tracks.size() == 2, "a second track to copy a chain onto");
        test::check (! failed (call ("set_chain", "{\"track\":0,\"plugins\":[\"Test Gain\"]}"))
                         && ! failed (call ("copy_chain", "{\"from_track\":0,\"to_tracks\":[1]}"))
                         && s.tracks[1]->chain.size() == 1,
                     "copy_chain still copies within the cap");
    }

    // 4. set_parameter by text: only text the plugin reads back as that value is taken
    {
        test::check (! failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}")), "Test Gain is on track 0");
        const auto exact = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"-6\"}");
        test::check (! failed (exact) && std::abs (gainOf (s, 0, 0) + 6.0) < 0.2, "the text the plugin shows is taken: " + toolText (exact));
        const auto reformatted = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"12.00\"}");
        test::check (! failed (reformatted) && std::abs (gainOf (s, 0, 0) - 12.0) < 0.2,
                     "text the plugin shows with other decimals is taken (\"12.00\" for \"12\"): " + toolText (reformatted));
        const auto spaced = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\" 12 \"}");
        test::check (! failed (spaced) && std::abs (gainOf (s, 0, 0) - 12.0) < 0.2, "and the same number with the space around it");
        const auto before = gainOf (s, 0, 0);
        const auto junk = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"banana\"}");
        test::check (failed (junk) && said (junk, "gain") && said (junk, "0..1") && std::abs (gainOf (s, 0, 0) - before) < 1e-6,
                     "text the plugin cannot read is refused with the setting named and nothing changed: " + toolText (junk));
        const auto prefixJunk = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"12abc\"}");
        test::check (failed (prefixJunk) && std::abs (gainOf (s, 0, 0) - before) < 1e-6,
                     "a word after the number is refused, not prefix-parsed as the number: " + toolText (prefixJunk));
        const auto clamped = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"500\"}");
        test::check (failed (clamped) && std::abs (gainOf (s, 0, 0) - before) < 1e-6,
                     "text the plugin would clamp to the end of its range is refused, not set at the rail: " + toolText (clamped));
        const auto byValue = call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"value\":0.5}");
        test::check (! failed (byValue) && std::abs (gainOf (s, 0, 0)) < 0.01, "the 'value' path is untouched by the check");
    }

    // 5. the protocol: a version is echoed only when the server speaks it, and a notification is never answered
    {
        const auto version = [&] (const juce::String& wanted)
        {
            return asked (server, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"" + wanted + "\"}}")
                       ["result"]["protocolVersion"].toString();
        };
        test::check (version ("2025-06-18") == "2025-06-18" && version ("2025-03-26") == "2025-03-26" && version ("2024-11-05") == "2024-11-05",
                     "initialize echoes a protocol version the server speaks");
        test::check (version ("2030-01-01") == "2025-06-18", "initialize answers a version it does not speak with its own: " + version ("2030-01-01"));
        test::check (version ("") == "2025-06-18", "and a client that names none gets the server's own");
        test::check (asked (server, "{\"jsonrpc\":\"2.0\",\"method\":\"ping\"}").isVoid(), "a notification naming a known method gets no answer at all");
        test::check (asked (server, "{\"jsonrpc\":\"2.0\",\"method\":\"tools/list\"}").isVoid(), "neither does one naming tools/list");
        test::check ((int) asked (server, "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"nope\"}")["error"]["code"] == -32601,
                     "a request with an id and a bad method still gets -32601");
        test::check ((int) asked (server, "[]")["error"]["code"] == -32600, "an invalid request with no id is still -32600");
        std::istringstream in ("{\"jsonrpc\":\"2.0\",\"method\":\"ping\"}\n{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ping\"}\n");
        std::ostringstream out;
        server.run (in, out);
        const auto outText = juce::String (out.str());
        const auto lines = juce::StringArray::fromLines (outText);
        int answered = 0;
        for (auto& l : lines)
            if (l.trim().isNotEmpty()) ++answered;
        test::check (answered == 1 && (int) juce::JSON::parse (lines[0])["id"] == 7,
                     "on stdio a notification writes nothing and the request after it still writes one line ("
                         + juce::String (answered) + " answered of " + juce::String (lines.size()) + ": " + outText + ")");
    }

    // 6. the instance tools wait for the session's lock while another user holds it (one Session, three users). A test plugin
    // cannot show this from inside itself (the lock is recursive for its own thread), so the check is the wait itself.
    {
        Session s2;
        test::addTestPlugins (s2.catalog);
        test::check (s2.addTrack (wav, "A", err) && err.isEmpty(), "a session of its own for the lock check: " + err);
        McpServer srv (s2);
        const auto answer = [&srv] (const char* tool, const juce::String& args) { return toolCall (srv, tool, args); };
        test::check (! (bool) answer ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}")["isError"], "Test Gain is on that track");
        const auto state = toolJson (answer ("get_plugin_state", "{\"track\":0,\"slot\":0}"))["state"].toString();
        test::check (state.isNotEmpty(), "get_plugin_state gives the state to hand back");
        const auto beganFree = juce::Time::getMillisecondCounterHiRes();
        test::check (! (bool) answer ("list_parameters", "{\"track\":0,\"slot\":0}")["isError"]
                         && juce::Time::getMillisecondCounterHiRes() - beganFree < LockHolder::kHoldMs * 0.2,
                     "with the lock free a call comes back at once, so the wait below is the lock and not the work");
        const auto waitsFor = [&] (const char* tool, const juce::String& args)
        {
            LockHolder holder (s2.lock);
            holder.startThread();
            if (! holder.waitUntilHeld()) { holder.stopThread (3000); return false; }
            const auto began = juce::Time::getMillisecondCounterHiRes();
            const auto r = answer (tool, args);
            const auto took = juce::Time::getMillisecondCounterHiRes() - began;
            holder.stopThread (3000);
            return ! (bool) r["isError"] && took >= LockHolder::kHoldMs * 0.5;
        };
        const auto answersAtOnce = [&] (const char* tool, const juce::String& args)
        {
            LockHolder holder (s2.lock);
            holder.startThread();
            if (! holder.waitUntilHeld()) { holder.stopThread (3000); return false; }
            const auto began = juce::Time::getMillisecondCounterHiRes();
            const auto r = answer (tool, args);
            const auto took = juce::Time::getMillisecondCounterHiRes() - began;
            holder.stopThread (3000);
            return (bool) r["isError"] && took < LockHolder::kHoldMs * 0.5;
        };
        test::check (waitsFor ("list_parameters", "{\"track\":0,\"slot\":0}"), "list_parameters waits for the session's lock before it reads the plugin");
        test::check (waitsFor ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"value\":0.5}"), "set_parameter waits for it before it writes");
        test::check (waitsFor ("get_plugin_state", "{\"track\":0,\"slot\":0}"), "get_plugin_state waits for it");
        test::check (waitsFor ("set_plugin_state", "{\"track\":0,\"slot\":0,\"state\":\"" + state + "\"}"), "set_plugin_state waits for it");
        test::check (waitsFor ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Boost\"}"), "load_preset waits for it");
        test::check (waitsFor ("list_presets", "{\"track\":0,\"slot\":0}"), "list_presets waits for it");
        test::check (answersAtOnce ("set_plugin_state", "{\"track\":0,\"slot\":0,\"state\":\"!!not base64!!\"}"),
                     "and the text it cannot decode is refused at once, outside the lock (the instance is never touched): "
                         + toolText (answer ("set_plugin_state", "{\"track\":0,\"slot\":0,\"state\":\"\"}")));
    }

    dir.deleteRecursively();
}

// [125] Two programs that change the settings file at once, and a snapshot whose audio does not fit in memory at this session's rate.
void sharedFileChecks()
{
    std::printf ("[125] The settings file between two programs; a snapshot too long to convert\n");
    const auto dir = tempFolder().getChildFile ("shared-125");
    dir.createDirectory();
    const auto file = dir.getChildFile ("settings.xml"), held = dir.getChildFile ("held");
    juce::ChildProcess other;
    const bool started = other.start (juce::StringArray { juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName(), "--hold-settings", file.getFullPathName() });
    for (int i = 0; i < 1000 && ! held.exists(); ++i)
        juce::Thread::sleep (10);
    test::check (started && held.exists(), "another program is in the middle of a change");
    Settings mine;
    mine.saveShared (file, [] (Settings& st) { st.addRecent ("/from/this.olympus"); });
    other.waitForProcessToFinish (10000);
    const auto now = Settings::load (file);
    test::check (now.recentProjects.contains ("/from/the/other.olympus") && now.recentProjects.contains ("/from/this.olympus"), "this one waits for it, and both changes are in the file");

    juce::String err;
    const auto lengthy = makeWav ("shared-125-long.wav", 8000.0, 1, 22500000, 0.1f, 0.0, 100, 16); // 47 minutes at 8 kHz; at 768 kHz more samples than an int counts
    std::unique_ptr<juce::XmlElement> xml;
    {
        Session low;
        test::check (low.addTrack (lengthy, "Long", err) && low.sampleRate == 8000.0, "a long recording at 8 kHz");
        xml = low.toXml ({});
    }
    Session high;
    Editor ed (high);
    test::check (high.adoptRate (768000.0, err) && high.addEmptyTrack ("Mine") == 0, "a session at 768 kHz");
    juce::String why;
    test::check (! high.restoreEditXml (*xml, nullptr, &why) && why.contains ("cannot be resampled"), "a snapshot whose audio would not fit is refused: " + why);
    test::check (high.tracks.size() == 1 && high.tracks[0]->name == "Mine" && high.sampleRate == 768000.0, "... and the session is as it was");
    lengthy.deleteFile();
}
