// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: the protocol, the settings it shares with the window, refusals, dry runs and the journal.

#include "../Mcp.h"

namespace olympus
{
bool McpServer::loadProject (const juce::File& file, juce::String& error)
{
    const auto stamp = FileStamp::of (file);   // before the read: a change during it counts as one
    if (! session.load (file, error)) return false;
    projectStamp = stamp;
    return true;
}

void McpServer::setSettingsFile (const juce::File& file)
{
    settingsFile = file;
    if (file != juce::File())
    {
        const auto st = Settings::load (file);
        recent = st.recentProjects;
        templateFolder = st.templateFolder;
        exportProfiles = st.exportProfiles;
        session.catalog.setUnlicensed (st.unlicensedPlugins);
        session.catalog.setLibraries (st.libraries);
    }
}

juce::var McpServer::handle (const juce::var& request)
{
    session.dropRetired();   // the server has no timer
    if (! request.isObject() || ! request["method"].isString())
    {
        const auto id = request.isObject() ? request.getProperty ("id", juce::var()) : juce::var();
        return failure (id, -32600, "Invalid Request");
    }
    const auto method = request["method"].toString();
    const auto id = request["id"];
    // A notification carries no id, so it is never answered, whatever its method names (an answer would carry an id no
    // client sent). The check sits before the dispatch below, so a notification naming a known method ("ping") stays silent too;
    // an invalid request is still answered above, and a request that does have an id is answered by the dispatch or with -32601.
    if (! request.hasProperty ("id"))
        return {};
    if (method == "initialize")
    {
        // The versions this server speaks, newest last. The client's is echoed only when it is one of them; agreeing to an
        // unknown version would tell an agent that the server follows a protocol it has not implemented.
        static constexpr const char* kOwnProtocol = "2025-06-18";
        const auto requested = request["params"]["protocolVersion"].toString();
        const auto version = (requested == "2024-11-05" || requested == "2025-03-26" || requested == kOwnProtocol)
                                 ? requested : juce::String (kOwnProtocol);
        auto result = object ({ { "protocolVersion", version },
                                { "capabilities", object ({ { "tools", object ({}) }, { "resources", object ({}) }, { "prompts", object ({}) } }) },
                                { "serverInfo", object ({ { "name", "olympus" }, { "version", "1.0.0" } }) },
                                { "instructions", instructions() } });
        return reply (id, result);
    }
    if (method == "ping")
        return reply (id, object ({}));
    if (method == "tools/list")
        return reply (id, object ({ { "tools", tools() } }));
    if (method == "tools/call")
    {
        const auto name = request["params"]["name"].toString();
        const auto args = request["params"]["arguments"];
        juce::String error;
        const auto callArgs = args.getDynamicObject() != nullptr ? args : object ({});
        juce::var out;
        const bool dryRun = callArgs["dry_run"].isBool() && (bool) callArgs["dry_run"];
        // an argument that is ignored in silence would look like a setting that was made (dry_run has its own answer below)
        const auto listed = tools();
        const auto named = callArgs.clone();
        if (dryRun) named.getDynamicObject()->removeProperty ("dry_run");
        for (const auto& t : *listed.getArray())
            if (t["name"].toString() == name) error = pmcp::unknownArgument (t["inputSchema"], named);
        refreshShared(); // what the user has may have been changed in the window
        if (error.isEmpty() && dryRun && ! hasOwnDryRun (name) && ! readOnlyTool (name))
        {
            if (! batchable (name, callArgs))
                error = name + " has no dry_run: it writes files, opens or saves a project, or moves the history, so it cannot be tried and put back.";
            else
                out = genericDryRun (name, callArgs, error);
        }
        else if (error.isEmpty())
            out = call (name, callArgs, error);
        const bool failed = error.isNotEmpty();
        if (! dryRun)
        {
            journalRecord (name, callArgs, failed, error);
            if (! readOnlyTool (name)) ++kept; // also when it was refused: the journal has it
        }
        // A picture travels as an image of its own, not as text: a client shows it to the model instead of making it read base64.
        juce::String picture;
        if (! failed && out.isObject() && out.hasProperty (listen::Tools::kImageProperty))
        {
            picture = out[listen::Tools::kImageProperty].toString();
            out.getDynamicObject()->removeProperty (listen::Tools::kImageProperty);
        }
        const auto evidence = failed || dryRun ? juce::String() : evidenceFor (name, callArgs, out); // a dry run says what would be, which is no evidence of what is
        // measured numbers are rounded already; written with fifteen decimals, 18.9 would read 18.899999999999999
        const bool measured = name == "analyze_audio" || listen::Tools::handles (name) || name == "check_stems" || name == "check_midi" || pmcp::Harness::handles (name);
        const auto text = failed ? error : juce::JSON::toString (out, true, measured ? 3 : 15);
        juce::Array<juce::var> content;
        content.add (object ({ { "type", "text" }, { "text", text } }));
        if (picture.isNotEmpty())
            content.add (object ({ { "type", "image" }, { "data", picture }, { "mimeType", "image/png" } }));
        if (evidence.isNotEmpty())
            content.add (object ({ { "type", "text" }, { "text", pmcp::Harness::label (evidence) } }));
        auto result = object ({ { "content", content }, { "isError", failed } });
        // A refusal that carries its reason and fix (tempo tools) also says them as fields an agent can read.
        if (failed && out.isObject() && out.hasProperty ("why"))
            result.getDynamicObject()->setProperty ("structuredContent", out);
        else if (failed)
            result.getDynamicObject()->setProperty ("structuredContent", structuredRefusal (name, error));
        return reply (id, result);
    }
    if (method == "resources/list")
    {
        juce::Array<juce::var> list;
        for (const auto& r : resourceList())
            list.add (object ({ { "uri", r.uri }, { "name", r.name }, { "description", r.description }, { "mimeType", "application/json" } }));
        return reply (id, object ({ { "resources", list } }));
    }
    if (method == "resources/read")
    {
        const auto uri = request["params"]["uri"].toString();
        for (const auto& r : resourceList())
        {
            if (uri != r.uri) continue;
            juce::String error;
            refreshShared();
            const auto out = call (r.tool, object ({}), error);
            if (error.isNotEmpty()) return failure (id, -32603, error);
            juce::Array<juce::var> contents;
            contents.add (object ({ { "uri", r.uri }, { "mimeType", "application/json" }, { "text", juce::JSON::toString (out, true) } }));
            return reply (id, object ({ { "contents", contents } }));
        }
        return failure (id, -32002, "Resource not found: " + uri + " (resources/list names them)");
    }
    if (method == "prompts/list")
    {
        juce::Array<juce::var> list;
        for (const auto& pr : promptList())
        {
            juce::Array<juce::var> args;
            if (pr.argument != nullptr)
                args.add (object ({ { "name", pr.argument }, { "description", pr.argumentAbout }, { "required", false } }));
            list.add (object ({ { "name", pr.name }, { "description", pr.description }, { "arguments", args } }));
        }
        return reply (id, object ({ { "prompts", list } }));
    }
    if (method == "prompts/get")
    {
        const auto promptName = request["params"]["name"].toString();
        for (const auto& pr : promptList())
        {
            if (promptName != pr.name) continue;
            auto text = juce::String::fromUTF8 (pr.text);
            const auto given = pr.argument != nullptr ? request["params"]["arguments"][pr.argument].toString().trim() : juce::String();
            text = text.replace ("{arg}", given.isNotEmpty() ? given : juce::String (pr.argumentDefault != nullptr ? pr.argumentDefault : ""));
            juce::Array<juce::var> messages;
            messages.add (object ({ { "role", "user" }, { "content", object ({ { "type", "text" }, { "text", text } }) } }));
            return reply (id, object ({ { "description", pr.description }, { "messages", messages } }));
        }
        return failure (id, -32602, "Unknown prompt: " + promptName + " (prompts/list names them)");
    }
    return failure (id, -32601, "Method not found: " + method);
}

void McpServer::run (std::istream& in, std::ostream& out)
{
    std::string line;
    while (std::getline (in, line))
    {
        if (juce::String (line).trim().isEmpty()) continue;
        juce::var request;
        const auto parsed = juce::JSON::parse (juce::String (line), request);
        const auto response = parsed.wasOk() ? handle (request) : failure (juce::var(), -32700, "Parse error");
        if (! response.isVoid())
            out << juce::JSON::toString (response, true).toStdString() << "\n" << std::flush;
    }
}

const std::vector<McpServer::Resource>& McpServer::resourceList()
{
    static const std::vector<Resource> list {
        { "olympus://project", "The session", "The whole session now: tracks, faders, chains, clips, latency (what project_info answers).", "project_info" },
        { "olympus://capabilities", "Capabilities and limits", "What this build can do and where it stops (what get_capabilities answers).", "get_capabilities" },
        { "olympus://snapshots", "Snapshots", "The named checkpoints of the project (what list_snapshots answers).", "list_snapshots" },
        { "olympus://tempo_map", "The tempo map", "Tempo points and meters with ticks, samples and seconds (what get_tempo_map answers).", "get_tempo_map" },
        { "olympus://plugins", "Installed plugins", "The plugins installed and available to host (what list_plugins answers).", "list_plugins" },
        { "olympus://library", "The user's sounds", "Which models, kits and libraries of each plugin the user has and has not (what list_library answers).", "list_library" },
        { "olympus://plugin_notes", "Guide and session notes", "What Olympus is for and the warnings/info notes about this session (what plugin_notes answers).", "plugin_notes" } };
    return list;
}

const std::vector<McpServer::Prompt>& McpServer::promptList()
{
    static const std::vector<Prompt> list {
        { "mix_stems", "Mix a folder of stems into a balanced stereo mix.", "folder", "The folder with the stems", "the folder you were given",
          "Mix the stems in {arg}. Call get_capabilities first. Then new_project, add_track for each stem, save_snapshot named 'stems in', set_chain or add_plugin on each track, and set levels with set_track. "
          "A track may be a recording, an audio file or a MIDI track with any installed instrument (list_plugins, set_instrument); the chain after it is the same, and an instrument or effect the user already chose stays. "
          "Keep the order of the mixing chain and insert only what a measurement asks for: Harmonia Pitch first (one solo voice that needs tuning), Hermes Level, Apollo Curve, Iris Prism, Nemesis Hush, Hera Bond, Dionysus Warmth, "
          "and Hestia Space last, on every stem that shares a band with another. Echo Repeat and Aether Hall go on buses fed by sends, at MIX 100 %. "
          "Call describe_arrangement to learn which part leads where, and describe_mix for how loud each track is against the rest, how much of it is heard and what covers it: set faders and pans from its numbers before any EQ, and cut the covering track where it says. After each group of changes call analyze_audio on the session mix and compare it with the target, and compare_audio with the snapshot to see what the change did once loudness is matched; use batch for several edits that belong together, restore_snapshot if a step makes it worse. "
          "Finish with save_project and render_stems." },
        { "master_mix", "Master a stereo mix to a loudness target with the Pantheon chain.", "target_lufs", "Integrated loudness in LUFS", "-14",
          "Master the mix in this session to {arg} LUFS integrated and -1 dBTP. save_snapshot first. Put the mastering chain on the master with set_chain on the master bus or add_plugin, in this order; the last three always, the others only where a measurement asks for them: "
          "Apollo Curve, Iris Prism, Nemesis Hush, Atlas Span, Hera Bond, Dionysus Warmth, Hephaestus Forge, Castor Pair, Aegis Ceiling, Hermes Level, Themis Verdict. Reach the loudness with the GAIN of Aegis Ceiling; the two after it only measure. Call measure_over_time to find where the peaks and the loud bars are, check each stage with measure_plugin and analyze_audio and the whole with compare_audio against the snapshot, "
          "then export_mix (dry_run first) with normalise_to set to the target, which only makes up the last fraction of a dB and stays under the true-peak ceiling, and read the 'analysis' of each file it answers." },
        { "arrange_song", "Improve the arrangement of the song in this session.", "goal", "What the song should do or be like", "a clear build with one high point",
          "Work on the arrangement of this session towards: {arg}. save_snapshot first. Call describe_arrangement, describe_harmony and describe_rhythm, and view_audio if you can see pictures; tell the user in plain words what the song does now, bar by bar. "
          "Before you give a part to an instrument, list_library says which sounds of it the user has. Then change who plays when before adding anything: mute or delete parts to make room, add_midi_clip and add_notes for a part that is missing, automation or level for builds; put markers on the sections. Keep notes in the key and parts out of each other's range unless the user wants otherwise. "
          "After each change call describe_arrangement again and check that its 'change' line says what you meant. Compare with the snapshot at the end and list for the user what to listen for, since you cannot hear it." },
        { "design_sound", "Shape an instrument's sound towards a description.", "sound", "The sound wanted, in words", "the sound the user described",
          "Shape a sound towards: {arg}. Put the words into numbers first: attack, whether it holds, brightness over time, harmonics, noise, movement, width. Call list_library: use only plugins and sounds the user has, and ask about the ones it does not know. Put an instrument on a MIDI track (add_track, set_instrument), try list_presets for a near start, and call describe_sound at the notes and velocities the part will play. "
          "Change one or two parameters, call describe_sound again and keep the change only if its numbers moved the right way. Then add effects and check each with measure_plugin. Tell the user what you changed and why, and ask them to listen: you cannot." },
        { "check_session", "Look over the session for problems before a render.", nullptr, nullptr, nullptr,
          "Call project_info, get_capabilities and plugin_notes, and list the tracks that are muted, missing audio, or have a chain with a bypassed plugin. "
          "Call check_stems and check_midi for faults in the tracks and the notes, and analyze_audio on the session mix for loudness, true peak, phase and tonal balance. Change nothing. "
          "Give every number you are about to report to check_claims, and report what it confirms; a finding marked suspected is a lead, not a fault." } };
    return list;
}

juce::var McpServer::object (std::initializer_list<Pair> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items) o->setProperty (k, v);
    return juce::var (o);
}

juce::File McpServer::resolvePath (const juce::String& p)
{
    if (p.isEmpty())
        return {};
    return juce::File::isAbsolutePath (p) ? juce::File (p)
                                          : juce::File::getCurrentWorkingDirectory().getChildFile (p);
}

juce::String McpServer::instructions()
{
    return juce::String ("Olympus is a session host for the Pantheon plugin suite. Typical use: new_project, add_track for each stem (a WAV or other audio file), "
           "set_chain or add_plugin to put plugins on a stem, set_parameter / load_preset to set them (get_plugin_state / set_plugin_state keep and restore a whole plugin state; plugin_notes gives the GUIDE and the session's notes), save_project (the user opens the .olympus file "
           "in the Olympus window to edit further), render_stems to write one WAV per stem. The timeline: add_clip places a file on a track at a "
           "position (seconds or beats), add_midi_clip makes an empty MIDI clip, split_clip / move_clip / trim_clip / duplicate_clip / delete_clip / set_clip edit clips (its gain line, its layer), set_layering "
           "turns layered clips and crossfades on or off, set_tempo, set_time_signature, "
           "add_marker / set_marker / remove_marker, get_automation / set_automation, set_loop and set_master set the rest. save_scene, recall_scene and diff_scenes keep and compare mixes. Tracks, clips, markers and plugin slots are numbered from 0; a track may also "
           "be named, a plugin may be given by the start of its name ('hermes'). Call list_plugins first: only plugins that are installed can be used. "
           "An installed plugin may hold only some of its maker's sounds (models, kits, libraries, amps), and no plugin tells which: list_library says what the user has, has not and has not said. Never suggest or name a sound as theirs from what you know of the product; ask about an unknown one, and keep the answer with set_library; for a few plugins detect_library can look first. "
           "Parameter values are 0..1, or text as the plugin shows it ('-3.0 dB'). Nothing is played: this server only edits and renders. "
           "Use analyze_audio for DSP mixing and mastering analysis of the session mix/stems, a single track, or an audio file "
           "(loudness, true peak, tonal balance, resonance, harshness, phase/mono compatibility, and inter-track masking). "
           "You do not need to hear to work here: describe_arrangement says how the song moves, describe_harmony its key and chords, describe_sound what one note sounds like, measure_plugin what a plugin does to sound, "
           "describe_mix how loud each track is against the rest, how much of it is heard and what covers it, describe_chain what each plugin does to the song as it plays (its gain reduction, where and in which band), measure_over_time the numbers bar by bar with the moments that matter, "
           "describe_rhythm the timing, swing and patterns of the parts, compare_audio what a change did with loudness matched, and view_audio draws a spectrogram. Listen this way before and after a change, and ask the user to judge by ear what numbers cannot settle. "
           "check_stems finds faults in the tracks or in audio files (clipping, clicks, dropouts, dead or inverted channels, copies), check_midi in the notes (hung, doubled, out of key, off the grid): run them before a mix, and again on what you rendered.")
           + pmcp::Harness::instructions();
}

juce::var McpServer::tool (const char* name, const char* description, std::initializer_list<Pair> properties, std::initializer_list<const char*> required)
{
    juce::Array<juce::var> req;
    for (auto* r : required) req.add (juce::String (r));
    auto props = object (properties);
    return object ({ { "name", name }, { "description", juce::String::fromUTF8 (description) },
                     { "inputSchema", object ({ { "type", "object" }, { "properties", props }, { "required", req } }) } });
}

juce::var McpServer::refuse (const TempoMap::Refusal& r, juce::String& error)
{
    error = juce::String::fromUTF8 ((r.why + " " + r.fix).c_str());
    return object ({ { "why", juce::String::fromUTF8 (r.why.c_str()) }, { "fix", juce::String::fromUTF8 (r.fix.c_str()) } });
}

juce::var McpServer::tempoMapJson (const TempoMap& m)
{
    const double rate = m.sampleRate;
    const auto secondsOf = [rate] (double sample) { return rate > 0.0 ? sample / rate : 0.0; };
    juce::Array<juce::var> points;
    for (std::size_t i = 0; i < m.points.size(); ++i)
    {
        const double sample = m.beatsToSamples (m.points[i].beat);
        points.add (object ({ { "index", (int) i }, { "beat", m.points[i].beat }, { "ticks", (juce::int64) beatsToTicks (m.points[i].beat) },
                              { "bpm", m.points[i].bpm }, { "ramp", m.rampsFrom (i) }, { "sample", (juce::int64) std::llround (sample) },
                              { "seconds", secondsOf (sample) } }));
    }
    juce::Array<juce::var> meters;
    for (std::size_t i = 0; i < m.meters.size(); ++i)
    {
        const double beat = m.beatOfBar (m.meters[i].bar);
        meters.add (object ({ { "index", (int) i }, { "bar", m.meters[i].bar }, { "beat", beat },
                              { "sample", (juce::int64) std::llround (m.beatsToSamples (beat)) },
                              { "numerator", m.meters[i].numerator }, { "denominator", m.meters[i].denominator } }));
    }
    return object ({ { "points", points }, { "meters", meters }, { "sample_rate", rate }, { "ticks_per_beat", (int) kTicksPerBeat } });
}

bool McpServer::parseColour (const juce::var& v, juce::uint32& out, juce::String& error)
{
    const auto text = v.isString() ? v.toString().trim() : juce::String();
    if (text.equalsIgnoreCase ("auto")) { out = 0; return true; }
    if (text.length() == 7 && text.startsWithChar ('#') && text.substring (1).containsOnly ("0123456789abcdefABCDEF"))
    {
        out = 0xFF000000u | ((juce::uint32) text.substring (1).getHexValue64() & 0x00FFFFFFu);
        return true;
    }
    error = "'colour' must be \"auto\" or \"#RRGGBB\".";
    return false;
}

bool McpServer::linkFlag (const juce::var& obj, const char* key, bool& out, juce::String& error)
{
    if (! obj.isObject() || ! obj.hasProperty (key)) return true;
    if (! obj[key].isBool()) { error = juce::String ("'") + key + "' must be true or false."; return false; }
    out = (bool) obj[key];
    return true;
}

juce::var McpServer::engineNodeJson (const Session::EngineNodeReport& node)
{
    juce::Array<juce::var> plugins;
    for (const auto& name : node.plugins)
        plugins.add (name);
    auto* o = new juce::DynamicObject();
    o->setProperty ("kind", node.kind);
    if (node.track >= 0)
        o->setProperty ("track", node.track);
    o->setProperty ("name", node.name);
    o->setProperty ("frozen", node.frozen);
    o->setProperty ("plugins", plugins);
    o->setProperty ("load_percent_average", 100.0 * node.loadAverage);
    o->setProperty ("load_percent_peak", 100.0 * node.loadPeak);
    return juce::var (o);
}

juce::StringArray McpServer::engineAdvice (const std::vector<Session::EngineNodeReport>& nodes, double peakPercent, juce::int64 overBudget,
                                       juce::int64 blocks, int blockFrames)
{
    juce::StringArray out;
    if (nodes.empty())
        return out;
    const auto& slow = nodes.front();
    if (peakPercent < 70.0 && overBudget == 0)
    {
        out.add ("Measured fine: the busiest block took " + juce::String (peakPercent, 1) + "% of its time, and no block of " + juce::String (blocks)
                 + " was over budget at " + juce::String (blockFrames) + " frames. This machine, offline, is not the audio device: the device's buffer,"
                 " its driver and the other applications are not in this number.");
        return out;
    }
    const juce::String slowLabel = slow.kind == "master" ? juce::String ("the master chain")
                                 : slow.kind == "bus" ? "bus " + juce::String (slow.track) + " ('" + slow.name + "')"
                                 : "track " + juce::String (slow.track) + " ('" + slow.name + "')";
    out.add ("Peak load is " + juce::String (peakPercent, 1) + "% with " + juce::String (overBudget) + " block(s) over budget. The slowest node is "
             + slowLabel + ", averaging " + juce::String (100.0 * slow.loadAverage, 1) + "% of a block.");
    if (slow.kind == "track" && slow.freezable)
        out.add ("Freeze it: set_track {\"track\": " + juce::String (slow.track) + ", \"frozen\": true} renders its chain once to a file and plays that"
                 " file, so its plugins stop running.");
    else if (slow.kind == "track" && slow.frozen)
        out.add ("It is already frozen, so its plugins are not what costs the time now: look at its clips and sends, or at the other tracks.");
    else if (slow.kind == "track" && slow.postFader)
        out.add ("It has a post-fader plugin, so it cannot be frozen: set_plugin_point {\"track\": " + juce::String (slow.track)
                 + ", \"slot\": N, \"point\": \"pre\"} first, or bypass_plugin.");
    else if (slow.kind == "track")
        out.add ("It has no plugin or synth that set_track frozen could bake, so there is nothing to freeze: its time is in its clips, fader and sends.");
    else if (slow.plugins.isEmpty())
        out.add ("It has no plugin to bypass: its time is the sum of the tracks sent to it, so look at those.");
    else
    {
        juce::String slots;
        for (int i = 0; i < slow.plugins.size(); ++i)
            slots << (i > 0 ? ", " : "") << juce::String (i) << " " << slow.plugins[i];
        const juce::String target = slow.kind == "master" ? juce::String ("\"master\"") : juce::String (slow.track);
        out.add ("bypass_plugin {\"track\": " + target + ", \"slot\": N, \"bypass\": true} switches one of its plugins off (slots: " + slots + ").");
    }
    return out;
}

juce::var McpServer::placeAt (const TempoMap& map, juce::int64 samples)
{
    const auto bb = map.barBeatAt ((double) samples);
    return object ({ { "samples", samples }, { "seconds", (double) samples / map.sampleRate }, { "bar", bb.bar }, { "beat", bb.beat + bb.fraction } });
}

bool McpServer::numberArg (const juce::var& a, const char* key, double& value, juce::String& error)
{
    if (! a.hasProperty (key))
        return true;
    if (! finiteNumber (a[key], value))
    {
        error = juce::String (key) + " must be a number.";
        return false;
    }
    return true;
}

bool McpServer::dryRunArg (const juce::var& a, bool& dryRun, juce::String& error)
{
    dryRun = false;
    if (! a.hasProperty ("dry_run"))
        return true;
    if (! a["dry_run"].isBool())
    {
        error = "'dry_run' must be true or false.";
        return false;
    }
    dryRun = (bool) a["dry_run"];
    return true;
}

juce::var McpServer::sceneChangesJson (const std::vector<Editor::SceneChange>& changes)
{
    juce::Array<juce::var> list;
    for (const auto& c : changes)
    {
        auto entry = object ({ { "where", c.where }, { "field", c.field }, { "from", c.from }, { "to", c.to }, { "text", c.text } });
        if (c.track >= 0) entry.getDynamicObject()->setProperty ("track", c.track);
        if (c.slot >= 0) entry.getDynamicObject()->setProperty ("slot", c.slot);
        if (c.target >= 0) entry.getDynamicObject()->setProperty ("target", c.target);
        list.add (entry);
    }
    return juce::var (list);
}

juce::var McpServer::structuredRefusal (const juce::String& toolName, const juce::String& why)
{
    juce::StringArray required, optional;
    const auto list = baseTools();
    if (const auto* arr = list.getArray())
        for (const auto& t : *arr)
        {
            if (t["name"].toString() != toolName) continue;
            if (const auto* req = t["inputSchema"]["required"].getArray())
                for (const auto& r : *req) required.add (r.toString());
            if (auto* props = t["inputSchema"]["properties"].getDynamicObject())
                for (const auto& prop : props->getProperties())
                    if (! required.contains (prop.name.toString())) optional.add (prop.name.toString());
        }
    juce::String fix = "Check the arguments of " + toolName + " against tools/list";
    if (required.size() > 0) fix << " (required: " << required.joinIntoString (", ") << ")";
    if (optional.size() > 0) fix << " (optional: " << optional.joinIntoString (", ") << ")";
    fix << "; project_info gives the track, clip and plugin numbers, get_capabilities the limits. Nothing was changed.";
    return object ({ { "why", why }, { "fix", fix } });
}

juce::var McpServer::toolAnnotations (const juce::String& n)
{
    const bool isRead = readOnlyTool (n);
    const bool writesExternal = (n == "save_project" || n == "render_stems" || n == "export_mix" || n == "export_midi"
                                 || n == "set_journal_file" || n == "import_session" || n == "import_midi"
                                 || n == "open_project" || n == "new_from_template" || n == "set_template_folder");
    const bool isDestructive = ! isRead && (n.startsWith ("remove_") || n.startsWith ("delete_")
                                            || n == "new_project" || n == "open_project" || n == "new_from_template"
                                            || n == "save_project" || n == "render_stems" || n == "export_mix"
                                            || n == "export_midi" || n == "set_clip_effects" || n == "set_journal_file"
                                            || n == "restore_snapshot" || n == "recall_scene" || n == "replay_journal"
                                            || n == "set_chain" || n == "set_instrument" || n == "set_automation");
    const bool isIdempotent = isRead || n == "save_project" || n == "set_parameter" || n == "set_plugin_state"
                              || n == "set_plugin_wet" || n == "set_plugin_point" || n == "bypass_plugin"
                              || n == "load_preset" || n == "set_master" || n == "set_tempo" || n == "set_time_signature"
                              || n == "set_loop" || n == "set_grid" || n == "set_punch" || n == "set_layering" || n == "set_marker" || n == "set_automation_mode"
                              || n == "set_template_folder" || n == "set_library" || n == "set_export_profile" || n == "set_journal_file";
    return object ({ { "readOnlyHint", isRead },
                     { "destructiveHint", isDestructive },
                     { "idempotentHint", isIdempotent },
                     { "openWorldHint", writesExternal } });
}

juce::var McpServer::tools()
{
    auto list = baseTools();
    if (auto* arr = list.getArray())
        for (auto& t : *arr)
        {
            const auto n = t["name"].toString();
            if (auto* obj = t.getDynamicObject())
                obj->setProperty ("annotations", toolAnnotations (n));
            auto props = t["inputSchema"]["properties"];
            if (props.getDynamicObject() == nullptr || props.hasProperty ("dry_run") || readOnlyTool (n) || ! batchable (n, juce::var()))
                continue;
            props.getDynamicObject()->setProperty ("dry_run", prop ("boolean", "true: run the call, answer what it would answer and whether it would change the session, then put everything back (no undo step, not dirty)"));
        }
    return list;
}

void McpServer::recordRecent (const juce::File& file)
{
    if (file == juce::File()) return;
    changeShared ([&file] (Settings& st) { st.addRecent (file.getFullPathName()); });
}

void McpServer::changeShared (const std::function<void (Settings&)>& change)
{
    Settings st;
    st.recentProjects = recent;
    st.templateFolder = templateFolder;
    st.exportProfiles = exportProfiles;
    st.unlicensedPlugins = session.catalog.unlicensed();
    st.libraries = session.catalog.libraries();
    if (settingsFile != juce::File()) st.updateShared (settingsFile, change);
    else change (st);
    takeShared (st);
}

juce::var McpServer::savedProfilesVar() const
{
    juce::Array<juce::var> list;
    for (const auto& p : exportProfiles)
        list.add (object ({ { "name", p.name }, { "bits", p.bits }, { "dither", p.dither }, { "normalise", exportmix::normaliseName ((exportmix::Normalise) p.normalise) }, { "target", p.target },
                            { "ceiling_dbtp", p.ceilingDb }, { "format", p.format }, { "channels", p.mono ? "mono" : "stereo" }, { "sample_rate", p.sampleRate }, { "stems", p.stems } }));
    return juce::var (list);
}

bool McpServer::exportSettings (const juce::var& a, exportmix::Options& o, juce::String& error)
{
    if (a.hasProperty ("profile"))
    {
        refreshShared();
        const auto wanted = a["profile"].isString() ? a["profile"].toString() : juce::String();
        if (exportmix::findProfile (wanted) != nullptr) o.profile = wanted;
        else if (const auto* saved = findSaved (exportProfiles, wanted)) exportmix::applySaved (*saved, o);
        else
        {
            juce::StringArray own;
            for (const auto& p : exportProfiles) own.add (p.name);
            error = "'profile' must be one of: " + exportmix::profileNames() + (own.isEmpty() ? juce::String() : ", or a saved one: " + own.joinIntoString (", ")) + ".";
            return false;
        }
    }
    if (a.hasProperty ("bits"))
    {
        int bits = 0;
        if (! wholeNumber (a["bits"], bits) || (bits != 16 && bits != 24 && bits != 32))
        { error = "'bits' must be 16, 24 or 32."; return false; }
        o.bits = bits;
    }
    if (a.hasProperty ("dither"))
    {
        if (! a["dither"].isBool()) { error = "'dither' must be true or false."; return false; }
        o.dither = (bool) a["dither"] ? 1 : 0;
    }
    if (a.hasProperty ("format"))
    {
        if (! a["format"].isString() || exportmix::detail::extensionOf (a["format"].toString().toLowerCase()).isEmpty())
        { error = "'format' must be \"wav\" (default), \"flac\" or \"aiff\"."; return false; }
        o.format = a["format"].toString().toLowerCase();
    }
    if (a.hasProperty ("channels"))
    {
        const auto ch = a["channels"].isString() ? a["channels"].toString() : juce::String();
        if (ch == "stereo") o.channels = 2;
        else if (ch == "mono") o.channels = 1;
        else { error = "'channels' must be \"stereo\" (as the session, the default) or \"mono\" (left and right averaged)."; return false; }
    }
    if (a.hasProperty ("normalise_to"))
    {
        const auto& n = a["normalise_to"];
        const bool hasLufs = n.isObject() && n.hasProperty ("lufs");
        const bool hasPeak = n.isObject() && n.hasProperty ("true_peak_db");
        if (hasLufs == hasPeak)
        { error = "'normalise_to' must be an object with exactly one of 'lufs' (integrated loudness, e.g. -14) or 'true_peak_db' (e.g. -1)."; return false; }
        double v = 0.0;
        if (! finiteNumber (n[hasLufs ? "lufs" : "true_peak_db"], v) || v < -60.0 || v > 0.0)
        { error = "The target in 'normalise_to' must be a number from -60 to 0."; return false; }
        o.normalise = (int) (hasLufs ? exportmix::Normalise::Loudness : exportmix::Normalise::TruePeak);
        o.target = v;
    }
    if (a.hasProperty ("ceiling_db"))
    {
        double v = 0.0;
        if (! finiteNumber (a["ceiling_db"], v) || v < -60.0 || v > 0.0)
        { error = "'ceiling_db' must be a number from -60 to 0 (dBTP)."; return false; }
        o.ceilingSet = true;
        o.ceilingDb = v;
    }
    if (a.hasProperty ("sample_rate"))
    {
        int hz = 0;
        if (! wholeNumber (a["sample_rate"], hz) || hz == 0 || ! isExportRate (hz))
        { error = "'sample_rate' must be 44100, 48000, 88200, 96000, 176400 or 192000 (leave it out for the session's)."; return false; }
        o.sampleRate = hz;
    }
    if (a.hasProperty ("stems"))
    {
        if (! a["stems"].isBool()) { error = "'stems' must be true or false."; return false; }
        o.stems = (bool) a["stems"];
    }
    return true;
}

void McpServer::refreshShared()
{
    Settings st;
    if (settingsFile == juce::File() || ! st.refreshShared (settingsFile)) return;
    takeShared (st);
}

void McpServer::takeShared (const Settings& st)
{
    recent = st.recentProjects;
    templateFolder = st.templateFolder;
    exportProfiles = st.exportProfiles;
    // the window may have changed what the user has: an answer given before that no longer holds
    const auto text = [this]
    {
        juce::XmlElement all ("All");
        for (const auto& l : session.catalog.libraries()) l.write (all);
        return all.toString() + session.catalog.unlicensed().joinIntoString ("\n");
    };
    const auto before = text();
    session.catalog.setUnlicensed (st.unlicensedPlugins);
    session.catalog.setLibraries (st.libraries);
    if (text() != before) ++kept;
}

int McpServer::afterLastMarker (const std::vector<juce::var>& entries)
{
    for (int i = (int) entries.size() - 1; i >= 0; --i)
        if (entries[(size_t) i].hasProperty ("event"))
            return i + 1;
    return 0;
}

void McpServer::journalRecord (const juce::String& toolName, const juce::var& args, bool failed, const juce::String& errorText)
{
    juce::var entry;
    const auto now = juce::Time::getCurrentTime().toISO8601 (true);
    if (toolName == "new_project" || toolName == "open_project" || toolName == "new_from_template" || toolName == "save_project")
    {
        if (failed) return;
        if (toolName != "save_project") { journal.clear(); journalTruncated = false; }
        if (toolName == "save_project" || toolName == "open_project") recordRecent (session.projectFile);
        entry = object ({ { "seq", ++journalSeq }, { "time", now }, { "event", toolName == "save_project" ? "save" : toolName }, { "path", args["path"] } });
    }
    else if (readOnlyTool (toolName) || toolName.endsWith ("_journal") || toolName == "undo" || toolName == "redo" || (toolName != "batch" && ! batchable (toolName, args)))
        return;
    else
        entry = object ({ { "seq", ++journalSeq }, { "time", now }, { "tool", toolName }, { "arguments", args }, { "ok", ! failed }, { "error", failed ? errorText : juce::String() } });
    journal.push_back (entry);
    if (journal.size() > 10000) { journal.erase (journal.begin(), journal.begin() + (std::ptrdiff_t) (journal.size() - 10000)); journalTruncated = true; }
    if (journalFile != juce::File())
        journalFile.appendText (juce::JSON::toString (entry, true).replaceCharacters ("\n\r", "  ") + "\n");
}

bool McpServer::readOnlyTool (const juce::String& n)
{
    static const char* const reads[] = { "project_info", "plugin_notes", "diff_scenes", "convert_time", "describe_midi", "detect_transients", "analyze_audio", "check_stems", "check_midi", "check_claims", "detect_library" };
    if (listen::Tools::handles (n)) return true;
    if (n.startsWith ("list_") || n.startsWith ("get_"))
        return true;
    for (const char* r : reads)
        if (n == r) return true;
    return false;
}

bool McpServer::hasOwnDryRun (const juce::String& n)
{
    const auto list = baseTools();
    if (const auto* arr = list.getArray())
        for (const auto& t : *arr)
            if (t["name"].toString() == n)
                return t["inputSchema"]["properties"].hasProperty ("dry_run");
    return false;
}

juce::var McpServer::genericDryRun (const juce::String& toolName, const juce::var& a, juce::String& error)
{
    auto args = a.clone();
    args.getDynamicObject()->removeProperty ("dry_run");
    juce::var inner, after;
    bool changed = false;
    const auto before = editor.captureSnapshot();
    const bool ok = editor.runBatch ("Dry run", [&] (juce::String& err)
    {
        juce::String e;
        inner = call (toolName, args, e);
        if (e.isNotEmpty()) { err = e; return false; }
        if (const auto x = editor.captureSnapshot()) after = snapshots::summaryOf (*x);
        return true;
    }, true, changed, error);
    if (! ok)
    {
        error = "Dry run: " + error + " Nothing was changed.";
        return {};
    }
    return object ({ { "dry_run", true }, { "would_change", changed }, { "result", inner },
                     { "now", before != nullptr ? snapshots::summaryOf (*before) : juce::var() }, { "after", after } });
}

juce::var McpServer::call (const juce::String& name, const juce::var& a, juce::String& error)
{
    static constexpr CallPart kParts[] = { &McpServer::callProject, &McpServer::callLibrary, &McpServer::callMidi, &McpServer::callTimeline, &McpServer::callEngine,
                                           &McpServer::callHistory, &McpServer::callChecks, &McpServer::callMix, &McpServer::callOnTrack };
    for (const auto part : kParts)
    {
        bool handled = true;
        auto result = (this->*part) (name, a, error, handled);
        if (handled) return result;
    }
    error = "Unknown tool '" + name + "'.";
    return {};
}
} // namespace olympus
