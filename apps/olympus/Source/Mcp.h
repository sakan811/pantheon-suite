// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Advice.h"
#include "Analyze.h"
#include "Dawproject.h"
#include "Edit.h"
#include "Export.h"
#include "ListenTools.h"
#include "OlympusLimits.h"
#include "MidiTools.h"
#include "Session.h"
#include "SessionImport.h"
#include "Settings.h"
#include "Snapshots.h"
#include "Tempo.h"
#include "UI/Diagnostics.h"

#include <pantheon/ui/PresetFiles.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

// A Model Context Protocol server over stdio (one JSON message per line, JSON-RPC 2.0), so an agent can build the session of a
// song: add the tracks and clips, put a chain of the suite's plugins on each, set the plugins' settings, lay out the tempo, markers
// and loop, save the project and render the stems. It edits the project the way the window does (the same Session, and every timeline
// edit through the Editor, so the same lock and undo steps), and a saved project opens in the window for the editing that is left. It
// does not play audio, and it reads and writes only the paths it is given.
namespace olympus
{
class McpServer
{
public:
    explicit McpServer (Session& s) : session (s), ownEditor (std::make_unique<Editor> (s)), editor (*ownEditor) { keepSnapshotFiles(); }
    // A server whose tools edit the caller's editor: the window's Lib menu runs its import this way, so the undo steps are the window's.
    McpServer (Session& s, Editor& e) : session (s), editor (e) { keepSnapshotFiles(); }
    ~McpServer() { session.removeFileKeeper (this); }
    McpServer (const McpServer&) = delete;
    McpServer& operator= (const McpServer&) = delete;

    // Loads a project and remembers its file as it was before the read, so save_project sees a change made since (open_project, and the server's
    // main for --project: a load past the server would leave that out).
    bool loadProject (const juce::File& file, juce::String& error)
    {
        const auto stamp = FileStamp::of (file);   // before the read: a change during it counts as one
        if (! session.load (file, error)) return false;
        projectStamp = stamp;
        return true;
    }

    // One tool, as the server runs it for a call (the window's import calls its tools through this).
    juce::var callTool (const juce::String& name, const juce::var& a, juce::String& error) { return call (name, a, error); }

    // The window's engine report (engine.json, Diagnostics.h) that get_engine_stats reads as "window". Empty: none is read. The server and the
    // window are separate processes, so the report is the only way the window's own load reaches an agent.
    void setWindowReport (const juce::File& file) { windowReport = file; }

    // The settings file the recent list and the template folder are kept in (Settings.h). Empty (the default): they live for this run only, and
    // nothing is written; the server's own main sets the real one, a test sets its own.
    void setSettingsFile (const juce::File& file)
    {
        settingsFile = file;
        if (file != juce::File())
        {
            const auto st = Settings::load (file);
            recent = st.recentProjects;
            templateFolder = st.templateFolder;
            exportProfiles = st.exportProfiles;
        }
    }

    // One incoming message; the reply, or a void var for a notification (which has none).
    juce::var handle (const juce::var& request)
    {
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
            if (callArgs.hasProperty ("dry_run") && callArgs["dry_run"].isBool() && (bool) callArgs["dry_run"] && ! hasOwnDryRun (name) && ! readOnlyTool (name))
            {
                if (! batchable (name, callArgs))
                    error = name + " has no dry_run: it writes files, opens or saves a project, or moves the history, so it cannot be tried and put back.";
                else
                    out = genericDryRun (name, callArgs, error);
            }
            else
                out = call (name, callArgs, error);
            const bool failed = error.isNotEmpty();
            if (! (callArgs.hasProperty ("dry_run") && callArgs["dry_run"].isBool() && (bool) callArgs["dry_run"]))
                journalRecord (name, callArgs, failed, error);
            // A picture travels as an image of its own, not as text: a client shows it to the model instead of making it read base64.
            juce::String picture;
            if (! failed && out.isObject() && out.hasProperty (listen::Tools::kImageProperty))
            {
                picture = out[listen::Tools::kImageProperty].toString();
                out.getDynamicObject()->removeProperty (listen::Tools::kImageProperty);
            }
            // measured numbers are rounded already; written with fifteen decimals, 18.9 would read 18.899999999999999
            const bool measured = name == "analyze_audio" || listen::Tools::handles (name);
            const auto text = failed ? error : juce::JSON::toString (out, true, measured ? 3 : 15);
            juce::Array<juce::var> content;
            content.add (object ({ { "type", "text" }, { "text", text } }));
            if (picture.isNotEmpty())
                content.add (object ({ { "type", "image" }, { "data", picture }, { "mimeType", "image/png" } }));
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

    // Reads lines from `in` until it ends, answering each on `out`.
    void run (std::istream& in, std::ostream& out)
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

private:
    Session& session;
    std::unique_ptr<Editor> ownEditor;  // the server's own editor, when it was not given one
    Editor& editor; // every timeline edit goes through it (the lock, the undo steps); the server never edits the timeline any other way
    juce::File windowReport;
    juce::File settingsFile;
    juce::StringArray recent;       // list_recent: the projects opened or saved, newest first
    juce::String templateFolder;    // set_template_folder
    std::vector<SavedExportProfile> exportProfiles;   // set_export_profile
    std::vector<juce::var> journal;     // get_journal: what changed the session since the project was opened or made
    bool journalTruncated = false;
    juce::File journalFile;             // set_journal_file: every entry is also appended here, one JSON object a line
    int journalSeq = 0;
    // The open project's file as this server last read or wrote it: save_project does not replace what somebody else (the window) wrote since.
    struct FileStamp
    {
        juce::File file;
        juce::Time modified;
        juce::int64 size = 0;
        static FileStamp of (const juce::File& f) { return { f, f.getLastModificationTime(), f.getSize() }; }
        bool changedSince() const { return file.existsAsFile() && (file.getLastModificationTime() != modified || file.getSize() != size); }
    };
    FileStamp projectStamp;

    // A render must not replace a file that only a snapshot still plays (Session::canWriteOver).
    void keepSnapshotFiles()
    {
        session.addFileKeeper ({ this, "in a saved snapshot", [this] (std::set<juce::String>& paths) { snapshotStore.collectFiles (session.projectFile, paths); } });
    }
    snapshots::Store snapshotStore; // save_snapshot and the others: in memory, for the project file they were taken in

    // What one call is allowed to spin up: every entry of these arrays instantiates a plugin (or copies a chain onto a track),
    // so an unbounded array would make one tool call build thousands of instances.
    static constexpr int kMaxPluginsPerChain = 64;   // set_chain
    static constexpr int kMaxChainTargets = 128;     // copy_chain

    // What resources/read serves: a tool that reads, answered as a document an agent can fetch without a call.
    struct Resource { const char* uri; const char* name; const char* description; const char* tool; };
    static const std::vector<Resource>& resourceList()
    {
        static const std::vector<Resource> list {
            { "olympus://project", "The session", "The whole session now: tracks, faders, chains, clips, latency (what project_info answers).", "project_info" },
            { "olympus://capabilities", "Capabilities and limits", "What this build can do and where it stops (what get_capabilities answers).", "get_capabilities" },
            { "olympus://snapshots", "Snapshots", "The named checkpoints of the project (what list_snapshots answers).", "list_snapshots" },
            { "olympus://tempo_map", "The tempo map", "Tempo points and meters with ticks, samples and seconds (what get_tempo_map answers).", "get_tempo_map" },
            { "olympus://plugins", "Installed plugins", "The plugins installed and available to host (what list_plugins answers).", "list_plugins" },
            { "olympus://plugin_notes", "Guide and session notes", "What Olympus is for and the warnings/info notes about this session (what plugin_notes answers).", "plugin_notes" } };
        return list;
    }

    // What prompts/get serves: a way of working, in the tools of this server. `{arg}` is the one argument.
    struct Prompt { const char* name; const char* description; const char* argument; const char* argumentAbout; const char* argumentDefault; const char* text; };
    static const std::vector<Prompt>& promptList()
    {
        static const std::vector<Prompt> list {
            { "mix_stems", "Mix a folder of stems into a balanced stereo mix.", "folder", "The folder with the stems", "the folder you were given",
              "Mix the stems in {arg}. Call get_capabilities first. Then new_project, add_track for each stem, save_snapshot named 'stems in', set_chain or add_plugin on each track, and set levels with set_track. "
              "Call describe_arrangement to learn which part leads where. After each group of changes call analyze_audio on the session mix and compare it with the target, and compare_audio with the snapshot to see what the change did once loudness is matched; use batch for several edits that belong together, restore_snapshot if a step makes it worse. "
              "Finish with save_project and render_stems." },
            { "master_mix", "Master a stereo mix to a loudness target with the Pantheon chain.", "target_lufs", "Integrated loudness in LUFS", "-14",
              "Master the mix in this session to {arg} LUFS integrated and -1 dBTP. save_snapshot first. Put the mastering chain on the master with set_chain on the master bus or add_plugin, check each stage with measure_plugin and analyze_audio and the whole with compare_audio against the snapshot, "
              "then export_mix with normalise_to set to the target (dry_run first) and read the 'analysis' of each file it answers." },
            { "arrange_song", "Improve the arrangement of the song in this session.", "goal", "What the song should do or be like", "a clear build with one high point",
              "Work on the arrangement of this session towards: {arg}. save_snapshot first. Call describe_arrangement and describe_harmony, and view_audio if you can see pictures; tell the user in plain words what the song does now, bar by bar. "
              "Then change who plays when before adding anything: mute or delete parts to make room, add_midi_clip and add_notes for a part that is missing, automation or level for builds; put markers on the sections. Keep notes in the key and parts out of each other's range unless the user wants otherwise. "
              "After each change call describe_arrangement again and check that its 'change' line says what you meant. Compare with the snapshot at the end and list for the user what to listen for, since you cannot hear it." },
            { "design_sound", "Shape an instrument's sound towards a description.", "sound", "The sound wanted, in words", "the sound the user described",
              "Shape a sound towards: {arg}. Put the words into numbers first: attack, whether it holds, brightness over time, harmonics, noise, movement, width. Put an instrument on a MIDI track (add_track, set_instrument), try list_presets for a near start, and call describe_sound at the notes and velocities the part will play. "
              "Change one or two parameters, call describe_sound again and keep the change only if its numbers moved the right way. Then add effects and check each with measure_plugin. Tell the user what you changed and why, and ask them to listen: you cannot." },
            { "check_session", "Look over the session for problems before a render.", nullptr, nullptr, nullptr,
              "Read olympus://project and olympus://capabilities. Call plugin_notes and list the tracks that are muted, missing audio, or have a chain with a bypassed plugin. "
              "Call analyze_audio on the session mix for loudness, true peak, phase and tonal balance, and report what you find with the numbers, without changing anything." } };
        return list;
    }

    using Pair = std::pair<const char*, juce::var>;
    static juce::var object (std::initializer_list<Pair> items)
    {
        auto* o = new juce::DynamicObject();
        for (auto& [k, v] : items) o->setProperty (k, v);
        return juce::var (o);
    }
    static juce::var reply (const juce::var& id, const juce::var& result) { return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } }); }
    static juce::var failure (const juce::var& id, int code, const juce::String& message)
    {
        return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", object ({ { "code", code }, { "message", message } }) } });
    }
    static juce::File resolvePath (const juce::String& p)
    {
        if (p.isEmpty())
            return {};
        return juce::File::isAbsolutePath (p) ? juce::File (p)
                                              : juce::File::getCurrentWorkingDirectory().getChildFile (p);
    }

    static juce::String instructions()
    {
        return "Olympus is a session host for the Pantheon plugin suite. Typical use: new_project, add_track for each stem (a WAV or other audio file), "
               "set_chain or add_plugin to put plugins on a stem, set_parameter / load_preset to set them (get_plugin_state / set_plugin_state keep and restore a whole plugin state; plugin_notes gives the GUIDE and the session's notes), save_project (the user opens the .olympus file "
               "in the Olympus window to edit further), render_stems to write one WAV per stem. The timeline: add_clip places a file on a track at a "
               "position (seconds or beats), add_midi_clip makes an empty MIDI clip, split_clip / move_clip / trim_clip / duplicate_clip / delete_clip / set_clip edit clips (its gain line, its layer), set_layering "
               "turns layered clips and crossfades on or off, set_tempo, set_time_signature, "
               "add_marker / set_marker / remove_marker, get_automation / set_automation, set_loop and set_master set the rest. save_scene, recall_scene and diff_scenes keep and compare mixes. Tracks, clips, markers and plugin slots are numbered from 0; a track may also "
               "be named, a plugin may be given by the start of its name ('hermes'). Call list_plugins first: only plugins that are installed can be used. "
               "Parameter values are 0..1, or text as the plugin shows it ('-3.0 dB'). Nothing is played: this server only edits and renders. "
               "Use analyze_audio for DSP mixing and mastering analysis of the session mix/stems, a single track, or an audio file "
               "(loudness, true peak, tonal balance, resonance, harshness, phase/mono compatibility, and inter-track masking). "
               "You do not need to hear to work here: describe_arrangement says how the song moves, describe_harmony its key and chords, describe_sound what one note sounds like, measure_plugin what a plugin does to sound, "
               "compare_audio what a change did with loudness matched, and view_audio draws a spectrogram. Listen this way before and after a change, and ask the user to judge by ear what numbers cannot settle.";
    }

    // ---- the tools ------------------------------------------------------------------------------------------------------
    // The descriptions are UTF-8 (they hold "Ø"); a const char* juce::String would read them as ASCII.
    static juce::var prop (const char* type, const char* description) { return object ({ { "type", type }, { "description", juce::String::fromUTF8 (description) } }); }
    static juce::var tool (const char* name, const char* description, std::initializer_list<Pair> properties, std::initializer_list<const char*> required = {})
    {
        juce::Array<juce::var> req;
        for (auto* r : required) req.add (juce::String (r));
        auto props = object (properties);
        return object ({ { "name", name }, { "description", juce::String::fromUTF8 (description) },
                         { "inputSchema", object ({ { "type", "object" }, { "properties", props }, { "required", req } }) } });
    }

    // A refusal: its reason and fix are the isError text and the structured fields "why" and "fix".
    static juce::var refuse (const TempoMap::Refusal& r, juce::String& error)
    {
        error = juce::String::fromUTF8 ((r.why + " " + r.fix).c_str());
        return object ({ { "why", juce::String::fromUTF8 (r.why.c_str()) }, { "fix", juce::String::fromUTF8 (r.fix.c_str()) } });
    }

    // The tempo map as the tools report it: points with their ticks, samples and seconds, meters with their bar's beat and sample.
    static juce::var tempoMapJson (const TempoMap& m)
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

    // A colour argument: "auto" (0, the palette by index) or "#RRGGBB" (opaque ARGB). Anything else is refused with the reason.
    static bool parseColour (const juce::var& v, juce::uint32& out, juce::String& error)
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

    // A link switch of an object (`gain`, `mute`, `solo`, `arm`): absent keeps `out`; anything but true or false is refused.
    static bool linkFlag (const juce::var& obj, const char* key, bool& out, juce::String& error)
    {
        if (! obj.isObject() || ! obj.hasProperty (key)) return true;
        if (! obj[key].isBool()) { error = juce::String ("'") + key + "' must be true or false."; return false; }
        out = (bool) obj[key];
        return true;
    }

    // One node of get_engine_stats: the kind, its track index (absent for the master), name, frozen, plugins and the load in percent.
    static juce::var engineNodeJson (const Session::EngineNodeReport& node)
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

    // The advice of get_engine_stats. A peak of 70 % or more, or any block over budget, names the slowest node and the remedy that works for its
    // kind; otherwise the measure says it went fine, and that this offline measure is not the audio device.
    static juce::StringArray engineAdvice (const std::vector<Session::EngineNodeReport>& nodes, double peakPercent, juce::int64 overBudget,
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

    // A position as the timeline tools report it: samples, seconds, and the bar and beat (1-based, the beat fractional) the tempo map gives it.
    static juce::var placeAt (const TempoMap& map, juce::int64 samples)
    {
        const auto bb = map.barBeatAt ((double) samples);
        return object ({ { "samples", samples }, { "seconds", (double) samples / map.sampleRate }, { "bar", bb.bar }, { "beat", bb.beat + bb.fraction } });
    }

    // An optional number argument: left alone when absent, refused (false, with the reason) when it is not a finite number.
    static bool numberArg (const juce::var& a, const char* key, double& value, juce::String& error)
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

    // An optional dry_run argument: false when absent, refused (false, with the reason) when it is not true or false.
    static bool dryRunArg (const juce::var& a, bool& dryRun, juce::String& error)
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

    // The differences of recall_scene and diff_scenes: `track`, `slot` and `target` are left out where they do not apply, and a side that
    // does not have the thing is null.
    static juce::var sceneChangesJson (const std::vector<Editor::SceneChange>& changes)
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

    // Every refusal carries "why" (what the error says) and "fix": a refusal that gave none of its own gets the tool's arguments to check
    // against, from its schema, and where the numbers come from.
    static juce::var structuredRefusal (const juce::String& toolName, const juce::String& why)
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

    // Standard MCP tool annotations (readOnlyHint, destructiveHint, idempotentHint, openWorldHint) so clients can apply
    // permission and retry policies without guessing from the tool name.
    static juce::var toolAnnotations (const juce::String& n)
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
                                  || n == "set_template_folder" || n == "set_export_profile" || n == "set_journal_file";
        return object ({ { "readOnlyHint", isRead },
                         { "destructiveHint", isDestructive },
                         { "idempotentHint", isIdempotent },
                         { "openWorldHint", writesExternal } });
    }

    // The tools as listed: each one gets MCP annotations, and each one that changes the session and has no dry_run of its own gets the generic one (see genericDryRun).
    static juce::var tools()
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

    // Puts a project file first in the recent list and, when a settings file is set, keeps it there.
    void recordRecent (const juce::File& file)
    {
        if (file == juce::File()) return;
        changeShared ([&file] (Settings& st) { st.addRecent (file.getFullPathName()); });
    }

    // Changes the recent list or the template folder. With a settings file set, on what the file holds now: the window writes them there too.
    void changeShared (const std::function<void (Settings&)>& change)
    {
        Settings st;
        st.recentProjects = recent;
        st.templateFolder = templateFolder;
        st.exportProfiles = exportProfiles;
        if (settingsFile != juce::File()) st.updateShared (settingsFile, change);
        else change (st);
        recent = st.recentProjects;
        templateFolder = st.templateFolder;
        exportProfiles = st.exportProfiles;
    }

    juce::var savedProfilesVar() const
    {
        juce::Array<juce::var> list;
        for (const auto& p : exportProfiles)
            list.add (object ({ { "name", p.name }, { "bits", p.bits }, { "dither", p.dither }, { "normalise", exportmix::normaliseName ((exportmix::Normalise) p.normalise) }, { "target", p.target },
                                { "ceiling_dbtp", p.ceilingDb }, { "format", p.format }, { "channels", p.mono ? "mono" : "stereo" }, { "sample_rate", p.sampleRate }, { "stems", p.stems } }));
        return juce::var (list);
    }

    // The settings of an export that a call names: the profile (one of Olympus' or a saved one), then what overrides it.
    bool exportSettings (const juce::var& a, exportmix::Options& o, juce::String& error)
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

    // Reads the shared ones again before a tool answers from them: the window may have changed them since.
    void refreshShared()
    {
        Settings st;
        if (settingsFile == juce::File() || ! st.refreshShared (settingsFile)) return;
        recent = st.recentProjects;
        templateFolder = st.templateFolder;
        exportProfiles = st.exportProfiles;
    }

    // Where a journal's replay starts: the entry after the last 'event' (a save, an open or a new project), or 0.
    static int afterLastMarker (const std::vector<juce::var>& entries)
    {
        for (int i = (int) entries.size() - 1; i >= 0; --i)
            if (entries[(size_t) i].hasProperty ("event"))
                return i + 1;
        return 0;
    }

    // Writes one entry to the journal (and its file). Only what changed the session is kept: reads are not, and a call that is not
    // accepted is kept as such so the journal says what was tried.
    void journalRecord (const juce::String& toolName, const juce::var& args, bool failed, const juce::String& errorText)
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

    // Tools that only read: they get no generic dry_run, and are not journalled.
    static bool readOnlyTool (const juce::String& n)
    {
        static const char* const reads[] = { "project_info", "plugin_notes", "diff_scenes", "convert_time", "describe_midi", "detect_transients", "analyze_audio" };
        if (listen::Tools::handles (n)) return true;
        if (n.startsWith ("list_") || n.startsWith ("get_"))
            return true;
        for (const char* r : reads)
            if (n == r) return true;
        return false;
    }

    // Whether the tool's own schema has a dry_run (it answers a dry run itself).
    static bool hasOwnDryRun (const juce::String& n)
    {
        const auto list = baseTools();
        if (const auto* arr = list.getArray())
            for (const auto& t : *arr)
                if (t["name"].toString() == n)
                    return t["inputSchema"]["properties"].hasProperty ("dry_run");
        return false;
    }

    // A dry run for a tool that has none of its own: the call runs, then the session, the history and the dirty flag are put back
    // (Editor::runBatch). The answer is what the call would answer, and what the session would hold after it.
    juce::var genericDryRun (const juce::String& toolName, const juce::var& a, juce::String& error)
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

    static juce::var baseTools()
    {
        const auto trackRef = prop ("string", "Track number (from 0) or name");
        const auto chainTargetRef = prop ("string", "Track number (from 0), track name, or 'master' for the master bus");
        const auto slotRef = prop ("string", "Position in the chain (from 0), the plugin's name, or -1 / 'instrument' for a MIDI track's instrument");
        juce::Array<juce::var> list;
        list.add (tool ("list_plugins", "The plugins that are installed (VST3, and Audio Units on macOS) and can be put on a track. With 'query' (a name, a maker, or \"sampler\" / \"amp\") it lists only the matches, each with its maker, kind and how Olympus hosts it (sample players such as Kontakt and SampleTank, amp modellers such as AmpliTube and Helix Native).",
                        { { "query", prop ("string", "Part of a name or maker, or a kind: sampler, amp") } }));
        list.add (tool ("get_capabilities", "What this build can do and where it stops, as numbers an agent can plan with: the tools, the project versions it reads and writes, every limit a tool enforces (chain and copy sizes, scenes, undo steps, render and export lengths, ranges, notes per call), the export profiles, the MIDI ops, the grids, the plugin formats this machine scans, and what is not available (so a limit is never discovered by failing). Changes nothing.", {}));
        list.add (tool ("batch", "Applies a list of tool calls all or nothing, as ONE undo step. Each call is {tool, arguments}; they run in order and each sees what the one before it did (a track added by call 1 is there for call 2), and every call's own answer comes back in 'results'. If any call is refused the whole batch is rolled back: nothing is changed, no undo step is kept, and the refusal names the call ('failed_call', its index and tool) and says why and what would work. dry_run runs it and puts everything back, so 'results' shows what each call would answer. Only tools that edit the session belong in a batch; the ones that write files, open or save a project or move the history (new_project, open_project, new_from_template, save_project, render_stems, export_mix, export_midi, analyze_audio and the other listening tools, get_engine_stats, set_clip_effects, save_snapshot, restore_snapshot, delete_snapshot, set_template_folder, set_journal_file, replay_journal, undo, redo, batch) are refused before anything runs, and so is set_track with 'frozen' (it writes a file).",
                        { { "calls", object ({ { "type", "array" }, { "description", "[{tool, arguments?}], 1 to 50 calls, run in order" },
                                               { "items", object ({ { "type", "object" } }) } }) },
                          { "label", prop ("string", "The name of the undo step (default 'Batch of N calls'); at most 60 characters") },
                          { "dry_run", prop ("boolean", "Run the calls, report each answer, then put everything back; default false") } }, { "calls" }));
        list.add (tool ("save_snapshot", "Keeps the project as it is now under a name, so you can come back to exactly this state after a risky change (cheaper and surer than counting undo steps). A snapshot is the project as save_project would write it, held in memory by this server and, with to_disk, also written as a file in a folder beside the project (NAME.snapshots). The project file itself is never touched; an in-memory snapshot goes when the server stops or a project is opened or created, one written to disk is found again by the next snapshot tool call on the same project file. At most 20; a name already used is refused unless 'replace' is true.",
                        { { "name", prop ("string", "1 to 60 characters; case does not matter") }, { "note", prop ("string", "Why it was taken, up to 200 characters (shown by list_snapshots)") },
                          { "replace", prop ("boolean", "Replace the snapshot of that name; default false") },
                          { "to_disk", prop ("boolean", "Also write it as a file beside the project (NAME.snapshots/), so it outlives the server and is listed again after open_project; needs a saved project. Default: as the snapshot it replaces, else false") } }, { "name" }));
        list.add (tool ("list_snapshots", "The snapshots, oldest first: name, note, when, the project file they belong to, what they hold (tracks, markers, tempo points, scenes, master dB), their size, and whether each is identical to the project now. 'not_shown' counts those the project's folder holds beyond the 20 it can list: delete one and the next appears.", {}));
        list.add (tool ("restore_snapshot", "Puts the project back to a snapshot as ONE undo step ('Restore snapshot NAME'), so undo brings back what it replaced. Refused when the snapshot was taken in another project file (save_project to another path changes where its audio paths point); nothing is changed then. dry_run reports what the snapshot holds against the project now and changes nothing.",
                        { { "name", prop ("string", "The snapshot") }, { "dry_run", prop ("boolean", "Report only; default false") } }, { "name" }));
        list.add (tool ("delete_snapshot", "Deletes a snapshot (it frees one of the 20 places). The project is not touched.", { { "name", prop ("string", "The snapshot") } }, { "name" }));
        list.add (tool ("get_journal", "The session journal: every call that changed the session (tool, arguments, whether it was accepted, when), oldest first, with the saves and the opens between them as 'event' entries. It starts when a project is opened or made, keeps the last 10000 calls, and is also appended to the file set with set_journal_file. Reads only.",
                        { { "limit", prop ("integer", "Most entries to return, newest kept (1 to 1000, default 100)") }, { "since_last_save", prop ("boolean", "Only the entries after the last save or open; default false") } }));
        list.add (tool ("set_journal_file", "Appends every journal entry to a file (JSON lines) as it happens, so the journal survives a crash of this server; 'path' ends in .jsonl, its folder is made. Leave 'path' out to stop. The file is only ever appended to.",
                        { { "path", prop ("string", "Absolute path of the journal file, ending in .jsonl") } }));
        list.add (tool ("replay_journal", "Runs the accepted calls of a journal again, all or nothing and as ONE undo step, to rebuild a session from its last save: open_project the saved file, then replay_journal. Takes the entries after the last save or open of the journal file 'path' (or of this server's journal when 'path' is left out). Calls that cannot run again (files written, projects opened or saved, the journal tools) are skipped and named. dry_run replays and puts everything back.",
                        { { "path", prop ("string", "A journal file (.jsonl); default: this server's own journal") }, { "dry_run", prop ("boolean", "Replay, report, put everything back; default false") } }));
        list.add (tool ("list_recent", "The projects opened or saved last, newest first (at most 10), with whether each file is still there and when it was changed. Kept in the settings file the window uses, when the server was started with one. Reads only.", {}));
        list.add (tool ("set_template_folder", "Sets the folder whose .olympus files are the templates (list_templates, and new_from_template by name). Leave 'path' out to forget it.",
                        { { "path", prop ("string", "Absolute path of an existing folder") } }));
        list.add (tool ("list_templates", "The templates: the .olympus files in a folder (default: the template folder), with their track count, size and date. new_from_template takes one by 'template' (its file name without .olympus). Reads only.",
                        { { "folder", prop ("string", "A folder to list instead of the template folder") } }));
        list.add (tool ("project_info", "The whole session: tracks, faders, chains, latency.", {}));
        list.add (tool ("new_project", "Empties the session. Refused while the open project has unsaved changes, unless 'discard' is true.", { { "name", prop ("string", "Project name") }, { "discard", prop ("boolean", "True to throw away unsaved changes") } }));
        list.add (tool ("open_project", "Opens a saved .olympus project. Refused while the open project has unsaved changes, unless 'discard' is true.", { { "path", prop ("string", "Absolute path of the project file") }, { "discard", prop ("boolean", "True to throw away unsaved changes") } }, { "path" }));
        list.add (tool ("new_from_template", "Starts a new project from a saved .olympus project used as a template: its tracks, plugins and their settings, clips, markers, tempo, scenes and master come over, but the new project has no file (save_project needs a path, so the template can never be overwritten by mistake), is named 'name' (default: the template's file name) and has an empty undo history. The template file is only read. Anything it could not load (a plugin that is not installed, audio that is missing) comes back in 'warnings'. Like open_project it replaces the session, and the snapshots go.",
                        { { "path", prop ("string", "Absolute path of the template (.olympus)") }, { "template", prop ("string", "Instead of path: a template of the template folder, by file name") },
                          { "name", prop ("string", "Name of the new project; 1 to 60 characters") },
                          { "discard", prop ("boolean", "True to throw away unsaved changes of the open project") } }));
        list.add (tool ("save_project", "Saves the project (to `path`, or where it was opened from). Refused, with nothing written, unless 'overwrite' is true: when `path` names an existing file that is not the open project, and when the open project's file was changed on disk (for example in the Olympus window) since this server last opened or saved it.",
                        { { "path", prop ("string", "Absolute path; .olympus is added when it is missing") },
                          { "overwrite", prop ("boolean", "True to replace the existing or changed file; default false") } }));
        list.add (tool ("add_track", "Adds an audio track (from 'file'), a MIDI track (kind='midi'), or a bus/group track (kind='bus').",
                        { { "file", prop ("string", "Absolute path of the audio file (required for kind='audio')") },
                          { "name", prop ("string", "Track name (default: the file's name or track kind)") },
                          { "kind", prop ("string", "Track kind: 'audio' (default), 'midi', or 'bus'") },
                          { "empty", prop ("boolean", "true: an audio track with no clip (no 'file' needed); clips are placed with add_clip") } }));
        list.add (tool ("remove_track", "Removes a track.", { { "track", trackRef } }, { "track" }));
        list.add (tool ("move_track", "Moves a track to another place in the list, one undo step. Outputs, sends, sidechains and mixer scenes keep naming the same tracks and the sound does not change. Answers with the new order (index and name): the numbers of the tracks between the two places change.",
                        { { "track", trackRef }, { "to", prop ("string", "The place it takes: a track number (from 0), or the name of the track whose place it takes") } }, { "track", "to" }));
        list.add (tool ("duplicate_track", "Puts a copy of a track right after it, one undo step: its clips on every playlist, its plugins with their settings, its automation, fader, sends, output, sidechain sources and group. "
                        "The copy is not armed. Nothing is routed to the copy of a bus until you do it. Answers with the copy's number and the new order: the tracks after it have moved down one.",
                        { { "track", trackRef }, { "name", prop ("string", "The copy's name; default: the track's own with 'copy' after it") } }, { "track" }));
        list.add (tool ("set_track", "Fader (dB), pan, stereo width, mute, mute point (mute_pre_sends), solo, solo-isolate, solo-safe, name, frozen state, output bus routing, aux sends, colour, polarity (Ø), group, recording input and arm, or input monitoring of a track.",
                        { { "track", trackRef }, { "gain_db", prop ("number", "Fader in dB") }, { "pan", prop ("number", "-1 (left) .. 1 (right)") },
                          { "width", prop ("number", "Stereo width -1 .. 1: 1 (default) as is, 0 mono, -1 channels swapped") },
                          { "mute", prop ("boolean", "") }, { "solo", prop ("boolean", "") }, { "name", prop ("string", "") },
                          { "mute_pre_sends", prop ("boolean", "true (default): the track's mute silences its pre-fader sends too. false: they keep sounding while it is muted") },
                          { "solo_isolate", prop ("boolean", "Other tracks' solo does not silence this track (its own mute still does)") },
                          { "solo_safe", prop ("boolean", "This track's solo cannot be changed, by a call, a group link or a scene recall") },
                          { "monitor", prop ("string", "Input monitoring of an audio track: \"off\" (default), \"auto\" (its input while the transport is stopped or a take records, else its clips) or \"in\" (always its input)") },
                          { "armed", prop ("boolean", "Armed for the window's REC (this server does not record): not a bus. In an active group that links arm, every member follows. Not an undo step on its own") },
                          { "input_left", prop ("integer", "The device input an audio track records on its left channel, from 0. Not an undo step on its own") },
                          { "input_right", prop ("integer", "The device input of its right channel, from 0, or -1 for a mono input (the left one on both sides)") },
                          { "colour", prop ("string", "\"#RRGGBB\" or \"auto\" (the palette by track index)") },
                          { "polarity", prop ("boolean", "Ø: both channels inverted at the track's source") },
                          { "group", prop ("integer", "Index of a group (from 0), or -1 for none") },
                          { "frozen", prop ("boolean", "Freeze (true) or unfreeze (false) the track") },
                          { "outputTrack", prop ("integer", "Target bus track index (-1 = Master)") },
                          { "sends", object ({ { "type", "array" },
                                               { "description", "Array of {targetTrack, levelDb, preFader, mute} sends (replaces track sends)" },
                                               { "items", object ({ { "type", "object" } }) } }) } }, { "track" }));
        list.add (tool ("add_plugin", "Puts a plugin (at its defaults) in a track's or master bus's chain.",
                        { { "track", chainTargetRef }, { "plugin", prop ("string", "Plugin name or the start of it") },
                          { "position", prop ("integer", "Place in the chain (default: the end)") },
                          { "point", prop ("string", "\"pre\" (default) or \"post\": before or after the track's fader and pan; the master chain has no insert point") },
                          { "sidechainTrack", prop ("integer", "Optional sidechain source track index (-1 = none)") } }, { "track", "plugin" }));
        list.add (tool ("remove_plugin", "Takes a plugin out of a chain, with its automation. With slot -1 it takes out the track's instrument; `automation_lanes_removed` then says how many of its lanes went with it.", { { "track", chainTargetRef }, { "slot", slotRef } }, { "track", "slot" }));
        list.add (tool ("move_plugin", "Moves a plugin to another place in the same chain.", { { "track", chainTargetRef }, { "from", prop ("integer", "") }, { "to", prop ("integer", "") } }, { "track", "from", "to" }));
        list.add (tool ("bypass_plugin", "Switches a plugin of a chain off or on.", { { "track", chainTargetRef }, { "slot", slotRef }, { "bypass", prop ("boolean", "") } }, { "track", "slot", "bypass" }));
        list.add (tool ("set_plugin_point", "Puts a plugin of a track's or bus's chain before the fader (\"pre\", the default) or after the fader and pan (\"post\"). "
                        "The chain keeps its order and slot numbers: the pre slots run in order, then the fader, then the post slots in order. Pre-fader sends tap "
                        "before the fader; post-fader sends, the output, the meter and sidechains follow the post slots. Not on the master chain, an instrument or a frozen track.",
                        { { "track", chainTargetRef }, { "slot", slotRef }, { "point", prop ("string", "\"pre\" or \"post\"") } }, { "track", "slot", "point" }));
        list.add (tool ("set_plugin_wet", "Sets the wet/dry mix (0.0 = dry, 1.0 = wet) and/or sidechain source of a plugin in a chain.",
                        { { "track", chainTargetRef }, { "slot", slotRef },
                          { "wet", prop ("number", "0.0 (dry) .. 1.0 (wet)") },
                          { "sidechainTrack", prop ("integer", "Optional sidechain source track index (-1 = none)") } },
                        { "track", "slot" }));
        list.add (tool ("route_sidechain", "Keys a plugin of a track's chain from another track's signal (its sidechain input), or clears it with \"none\" or -1. "
                        "Refused, and nothing changes, when the plugin has no sidechain input or is not installed, the source is the track itself, a cycle, or the track is frozen. One undo step.",
                        { { "track", chainTargetRef }, { "slot", slotRef },
                          { "source", trackRef } },
                        { "track", "slot", "source" }));
        list.add (tool ("set_chain", "Replaces a track's or master bus's chain with these plugins (at their defaults), in order.",
                        { { "track", chainTargetRef }, { "plugins", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) } }, { "track", "plugins" }));
        list.add (tool ("copy_chain", "Gives other tracks the same chain, with the same settings and sidechain sources, as one track. A source that would be the target itself or make a loop is left off there and named in `sidechains_dropped`.",
                        { { "from_track", trackRef }, { "to_tracks", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) } }, { "from_track", "to_tracks" }));
        list.add (tool ("list_parameters", "The settings of a plugin: id, name, value (0..1), default (0..1) and the text the plugin shows. Use 'query' (substring of id or name) or 'changed_only' to keep context small on large plugins.",
                        { { "track", chainTargetRef }, { "slot", slotRef },
                          { "query", prop ("string", "Optional case-insensitive substring match against parameter id or name") },
                          { "changed_only", prop ("boolean", "true: return only parameters whose value differs from default") } }, { "track", "slot" }));
        list.add (tool ("set_parameter", "Sets one setting, by its value (0..1) or by text.",
                        { { "track", chainTargetRef }, { "slot", slotRef }, { "parameter", prop ("string", "id, name or number from list_parameters") },
                          { "value", prop ("number", "0..1") }, { "text", prop ("string", "As the plugin shows it, e.g. '-3.0 dB'") } }, { "track", "slot", "parameter" }));
        list.add (tool ("list_presets", "The presets of a plugin, where it has any: the factory ones ('presets'), and those the user saved in it when it is a plugin of the suite ('user_presets').", { { "track", chainTargetRef }, { "slot", slotRef } }, { "track", "slot" }));
        list.add (tool ("load_preset", "Loads a preset into a plugin (it replaces the plugin's settings): a factory one by name or number, or one the user saved, by name. A user preset sets what its file holds and leaves the rest (a listening switch, the host's bypass) as it is, named in 'not_in_preset'.", { { "track", chainTargetRef }, { "slot", slotRef }, { "preset", prop ("string", "Name, or the number of a factory preset") }, { "user", prop ("boolean", "true: only the user's own presets; false: only the factory ones. Left out: a factory name first, then the user's") } }, { "track", "slot", "preset" }));
        list.add (tool ("get_plugin_state", "A plugin's complete state (every setting, and what the plugin keeps besides) as base64 text, to keep or to hand to set_plugin_state.", { { "track", chainTargetRef }, { "slot", slotRef } }, { "track", "slot" }));
        list.add (tool ("set_plugin_state", "Restores a state from get_plugin_state into a plugin of the same kind (it replaces all the plugin's settings).",
                        { { "track", chainTargetRef }, { "slot", slotRef }, { "state", prop ("string", "Base64 text from get_plugin_state") } }, { "track", "slot", "state" }));
        list.add (tool ("plugin_notes", "What Olympus is for and not for (the GUIDE text), and the notes it gives about this session (warnings first).", {}));
        list.add (tool ("render_stems", "Writes one WAV per audible track (after its chain and fader, aligned to the audio) and mix.wav, into a folder. Earlier files of the same names are replaced when the whole render succeeded; a file the session uses (a clip, a frozen track, the undo history, the clipboard or a snapshot) is refused, not replaced, and nothing is written.",
                        { { "folder", prop ("string", "Absolute path of the folder (made if needed)") }, { "tail_seconds", prop ("number", "Extra time at the end for tails; default 0") },
                          { "mix", prop ("boolean", "Also write mix.wav; default true") }, { "bits", prop ("integer", "16, 24 or 32 (float, default)") } }, { "folder" }));
        list.add (tool ("export_mix", "Writes the mix as named, measured files: a profile (float, master_24, cd_16, streaming) sets the bit depth, dither and level target, and each can be overridden. The session is rendered once as float, cut into 'ranges' (one file each, named by the range; without ranges one file, mix.wav), set to 'normalise_to' (integrated loudness in LUFS, never past the true-peak ceiling, or a true peak), quantised (dither only when asked) and written; every file is measured again from disk and its 'analysis' (integrated and short-term loudness, range, true peak, sample peak, clipped samples) comes back with the 'gain_db' applied. Nothing is written unless every file can be: a refusal says why and what would work, and a failure leaves the folder as it was. dry_run lists the files and ranges without rendering.",
                        { { "folder", prop ("string", "Absolute path of the folder (made if needed); a file of the same name is replaced, but one the session uses (a clip, a frozen track, the undo history, the clipboard or a snapshot) is refused and nothing is written") },
                          { "profile", prop ("string", "float, master_24 (default), cd_16, streaming, or one saved with set_export_profile") },
                          { "bits", prop ("integer", "16, 24 or 32 (float): overrides the profile") },
                          { "format", prop ("string", "\"wav\" (default), \"flac\" or \"aiff\"; FLAC and AIFF hold 16 or 24 bits") },
                          { "channels", prop ("string", "\"stereo\" (default) or \"mono\" (left and right averaged; the file is measured as played on two speakers)") },
                          { "dither", prop ("boolean", "Triangular dither at 16 or 24 bits: overrides the profile; off is byte-identical to no dither") },
                          { "normalise_to", object ({ { "type", "object" }, { "description", "One of {lufs: -14} (integrated loudness, BS.1770-4) or {true_peak_db: -1}; overrides the profile" } }) },
                          { "ceiling_db", prop ("number", "True-peak ceiling in dBTP for a loudness target; default -1. A target that would pass it stops at it and 'limited_by_ceiling' says so") },
                          { "sample_rate", prop ("integer", "44100, 48000, 88200, 96000, 176400 or 192000 Hz; default the session's") },
                          { "stems", prop ("boolean", "true: also every audible track as a file in the folder 'stems', the whole length, with the same format, rate and bits, but no master gain and no level target") },
                          { "tail_seconds", prop ("number", "Extra time at the end for tails, 0 to 60; default 0") },
                          { "ranges", object ({ { "type", "array" }, { "description", "[{name?, start_seconds, end_seconds}], at most 64, each a file of its own; times are in the mix, with the tail" },
                                                { "items", object ({ { "type", "object" } }) } }) },
                          { "dry_run", prop ("boolean", "true: list the files and ranges, render and write nothing") } }, { "folder" }));
        list.add (tool ("set_export_profile", "Keeps the settings of an export under a name, for export_mix ('profile') and the window's Export dialog; a saved profile of that name is replaced. Everything but the folder, the ranges and the tail is in it. 'delete': true forgets it. It is in the settings file, not in the project, so it is no undo step. Answers with all the saved profiles.",
                        { { "name", prop ("string", "The profile's name, 1 to 60 characters") },
                          { "delete", prop ("boolean", "true: forget the profile of that name") },
                          { "profile", prop ("string", "The profile to start from: float, master_24 (default), cd_16, streaming or a saved one; the rest overrides it") },
                          { "bits", prop ("integer", "16, 24 or 32 (float)") },
                          { "format", prop ("string", "\"wav\", \"flac\" or \"aiff\"") },
                          { "channels", prop ("string", "\"stereo\" or \"mono\"") },
                          { "dither", prop ("boolean", "Triangular dither at 16 or 24 bits") },
                          { "normalise_to", object ({ { "type", "object" }, { "description", "One of {lufs: -14} or {true_peak_db: -1}" } }) },
                          { "ceiling_db", prop ("number", "True-peak ceiling in dBTP for a loudness target") },
                          { "sample_rate", prop ("integer", "As for export_mix") },
                          { "stems", prop ("boolean", "As for export_mix") } }, { "name" }));
        list.add (tool ("analyze_audio",
                        "DSP mixing and mastering analysis (BS.1770-4 LUFS, true peak, LRA, crest/PLR, 1/6-oct tonal balance vs target curve, resonance rings, 4-10 kHz harshness, stereo correlation/mono loss, inter-track masking, and plugin recommendations). Analyzes the session mix and stems by default, or a specific 'track' or audio 'file'.",
                        { { "track", trackRef },
                          { "file", prop ("string", "Optional absolute path of an audio file to analyze directly") },
                          { "target", prop ("string", "Tonal target curve: modern_pop (default), electronic, rock, acoustic, flat") },
                          { "target_lufs", prop ("number", "Target integrated loudness in LUFS (default -14.0)") } }));

        // listening, for an agent that cannot hear (ListenTools.h): words first, numbers behind them; nothing is changed
        list.add (tool ("describe_arrangement",
                        "Hears how the song moves over time: its sections (from the markers when there are two or more, else found where the sound changes), and for each the loudness, attacks per bar, frequency balance, width, which tracks play, and in words what changed from the section before ('3.1 dB louder, Drums enters, brighter'); a map of each track's bars; and notes on what a listener would miss (no contrast, a long stretch without change, parts that never rest, an empty band). Use it before and after changing an arrangement, or with 'file' to learn how a reference is built.",
                        { { "file", prop ("string", "Optional audio file to describe instead of the session") },
                          { "bpm", prop ("number", "With 'file': its tempo. Left out, it is estimated") },
                          { "beats_per_bar", prop ("integer", "With 'file': beats in a bar (default 4)") } }));
        list.add (tool ("describe_harmony",
                        "The key, the chords with their degrees (i, VI, V) and how long each lasts, whether they go round in a loop, each part's range, notes outside the key with where they are, parts that hold notes a semitone apart, and close notes that blur in the bass. Read from the notes of the MIDI tracks when there are any (tracks named like drums are left out), else from the sound of the mix; with 'file' or 'track' from that audio.",
                        { { "tracks", object ({ { "type", "array" }, { "items", object ({}) }, { "description", "Optional MIDI tracks to read (numbers or names)" } }) },
                          { "track", prop ("string", "Optional track to read by its sound instead of the MIDI notes") },
                          { "file", prop ("string", "Optional audio file to read the chords from") },
                          { "per", prop ("string", "How often a chord may change: bar (default), half_bar or beat") },
                          { "bpm", prop ("number", "With 'file': its tempo. Left out, it is estimated") },
                          { "beats_per_bar", prop ("integer", "With 'file': beats in a bar (default 4)") } }));
        list.add (tool ("describe_sound",
                        "What one sound is like, for sound design without ears: plays one note of a MIDI track's instrument and chain on a fresh copy (the session is not touched), or reads one sound from a 'file', and answers in words and numbers: attack, whether it holds or dies away, release, tuning against the played note, first ten harmonics, brightness at the start, middle and end, noise, vibrato, tremolo and width. Change a parameter, call it again, and compare; or describe a sample and match a patch to it.",
                        { { "track", prop ("string", "MIDI track (number from 0, or name)") },
                          { "note", prop ("string", "Note to play, 0-127 or a name (default C4, 60)") },
                          { "velocity", prop ("integer", "1-127 (default 100)") },
                          { "hold_seconds", prop ("number", "How long the note is held, 0.02-8 (default 1)") },
                          { "with_chain", prop ("boolean", "Through the track's plugins (default true) or the instrument alone (false)") },
                          { "file", prop ("string", "An audio file instead of a track") },
                          { "start_seconds", prop ("number", "With 'file': where the sound starts") },
                          { "length_seconds", prop ("number", "With 'file': how much of it to read (at most 15)") } }));
        list.add (tool ("measure_plugin",
                        "What a plugin or a whole chain does to sound with the settings it has now, measured on a fresh copy with test signals: tone (gain in 15 bands), level curve and ratio, attack and release, harmonics added, stereo width, echo times, reverb decay, latency and own noise, summed up in words. Give 'track' and 'slot' for one plugin, 'track' alone for the chain, 'master' for the bus, or 'plugin' (and 'preset') to try one that is not in the session. A plugin's side input is not fed.",
                        { { "track", chainTargetRef }, { "slot", prop ("string", "Position in the chain (from 0) or the plugin's name; left out, the whole chain") },
                          { "plugin", prop ("string", "An installed plugin to measure without adding it") }, { "preset", prop ("string", "With 'plugin': the preset to load first (name or number)") },
                          { "level_dbfs", prop ("number", "Level of the noise used for tone and width (default -18)") } }));
        list.add (tool ("compare_audio",
                        "What changed from A to B with their loudness matched, because the louder of two always seems better: balance per band, punch, contrast, width and how large the difference is, in words and numbers. Give 'snapshot' to compare a saved snapshot (A) with the session now (B), the mix or one 'track'; or 'file_a' and 'file_b'; or 'file_a' alone (a reference) against the session mix.",
                        { { "snapshot", prop ("string", "A snapshot from list_snapshots: A is the snapshot, B is the session now") },
                          { "track", prop ("string", "With 'snapshot': compare this track instead of the mix") },
                          { "file_a", prop ("string", "Audio file A, for example a reference") },
                          { "file_b", prop ("string", "Audio file B; left out, the session mix") } }));
        list.add (tool ("view_audio",
                        "A picture of the sound: the waveform and a spectrogram (time to the right, pitch up, brighter is louder) with bar numbers or markers, as a PNG image. For a model that can see: held notes, drum patterns, build-ups, gaps, hum, resonances, echoes and reverb show. Look at a few bars at a time for detail.",
                        { { "track", trackRef }, { "file", prop ("string", "An audio file instead of the session") },
                          { "start_seconds", prop ("number", "Where the picture starts (default 0)") },
                          { "length_seconds", prop ("number", "How much it shows (default to the end)") } }));

        // the timeline: a position is given as seconds or as beats (quarter notes from the start), exactly one of the two
        const auto pos = [] (const char* what) { return prop ("number", what); };
        const auto clipRef = prop ("integer", "Clip number on the track (from 0)");
        const auto clipKind = prop ("string", "\"audio\" or \"midi\": which clips 'clip' counts. Left out: the MIDI clips of a track that holds no audio clip, else the audio clips");
        const auto markerRef = prop ("integer", "Marker number (from 0, in time order: see project_info)");
        list.add (tool ("add_clip", "Places a clip of an audio file on a track, at a position on the timeline. The file is read into the session (the first file sets its rate).",
                        { { "track", trackRef }, { "file", prop ("string", "Absolute path of the audio file") },
                          { "start_seconds", pos ("Where the clip begins, in seconds from the start") }, { "start_beats", pos ("Where the clip begins, in quarter notes from the start") },
                          { "offset_seconds", pos ("Where in the file it begins, in seconds (default 0)") },
                          { "length_seconds", pos ("How long it plays, in seconds (default: to the end of the file)") } }, { "track", "file" }));
        list.add (tool ("add_midi_clip", "Makes an empty MIDI clip on a MIDI track (add_track kind 'midi'); add_notes, step_sequence and add_controllers fill it. Its number is in the answer ('clip'). One undo step.",
                        { { "track", trackRef }, { "name", prop ("string", "Default: MIDI and a number") },
                          { "start_seconds", pos ("Where the clip begins, in seconds (default 0)") }, { "start_beats", pos ("Where the clip begins, in quarter notes") },
                          { "length_beats", pos ("How long it is, in quarter notes (default: one bar)") }, { "length_seconds", pos ("How long it is, in seconds") } }, { "track" }));
        list.add (tool ("duplicate_clip", "Copies an audio or MIDI clip, right after its end on the same track, with everything it holds. The copy's number is in the answer ('clip'). One undo step.",
                        { { "track", trackRef }, { "clip", clipRef }, { "kind", clipKind } }, { "track", "clip" }));
        list.add (tool ("relink_clip", "Points an audio clip whose file is missing at another file, and with it every clip that misses the same file; 'relinked' says how many. Refused for a clip that has its audio. One undo step.",
                        { { "track", trackRef }, { "clip", clipRef }, { "file", prop ("string", "Absolute path of the audio file") } }, { "track", "clip", "file" }));
        list.add (tool ("move_clip", "Moves a clip along its track, or to another track (appended there) with to_track; a MIDI clip moves to MIDI tracks only, and takes no ripple. With ripple: the clip stays on its track, and the audio and MIDI clips of ripple_tracks (or of its track) that start at or after its old end move by the same amount. Markers, the loop, the punch and automation do not move.",
                        { { "track", trackRef }, { "clip", clipRef }, { "to_track", trackRef },
                          { "start_seconds", pos ("The new start, in seconds") }, { "start_beats", pos ("The new start, in quarter notes") },
                          { "ripple", prop ("boolean", "true: shift the later clips of ripple_tracks along with it (default false)") },
                          { "ripple_tracks", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) },
                          { "kind", clipKind },
                          { "dry_run", prop ("boolean", "With ripple, or on a MIDI clip: true reports and changes nothing (no undo step)") } }, { "track", "clip" }));
        list.add (tool ("split_clip", "Cuts a clip in two at a position inside it. The left piece keeps its number; the right piece is the next one.",
                        { { "track", trackRef }, { "clip", clipRef }, { "at_seconds", pos ("Where to cut, in seconds") }, { "at_beats", pos ("Where to cut, in quarter notes") } },
                        { "track", "clip" }));
        list.add (tool ("trim_clip", "Moves the left and/or the right edge of a clip; the audio stays where it is on the timeline. An edge stops where the clip's audio does. On a MIDI clip the notes stay where they are on the timeline, and those before a new left edge go. A start at or past the end (the new one when it is given) is refused and changes nothing.",
                        { { "track", trackRef }, { "clip", clipRef },
                          { "start_seconds", pos ("New left edge, in seconds") }, { "start_beats", pos ("New left edge, in quarter notes") },
                          { "end_seconds", pos ("New right edge, in seconds") }, { "end_beats", pos ("New right edge, in quarter notes") }, { "kind", clipKind } }, { "track", "clip" }));
        list.add (tool ("stretch_clip", "Stretches a clip in time and/or shifts its pitch, without changing where it starts in the file. Give at most one length: 'ratio' (of the source's length), 'length_seconds' (how long the clip plays), or 'from_bpm' with 'to_bpm' (the ratio is from / to). With none, the length stays and only pitch or quality change. The warp is kept only when no length is given. One undo step; dry_run reports the lengths and changes nothing.",
                        { { "track", trackRef }, { "clip", clipRef }, { "ratio", prop ("number", "New length over the source's length, 0.25 to 4") },
                          { "length_seconds", prop ("number", "Wanted length of the clip as it plays, in seconds") },
                          { "from_bpm", prop ("number", "Tempo the source is at (with to_bpm)") }, { "to_bpm", prop ("number", "Tempo the clip should play at (with from_bpm)") },
                          { "pitch_semitones", prop ("number", "Pitch shift in semitones, -24 to +24") },
                          { "quality", prop ("string", "\"high\" (the default setting) or \"fast\"") },
                          { "dry_run", prop ("boolean", "true: report the lengths, change nothing (no undo step)") } }, { "track", "clip" }));
        list.add (tool ("set_clip_effects", "Renders a chain of plugins onto a clip: the clip's ORIGINAL file goes through the plugins in order (fresh instances, the plugins' latency taken off so the output lines up), and the clip plays the rendered WAV written beside the project. Each plugin is a name, or an object with 'plugin' and 'state' (the base64 that get_plugin_state gives). Applying again renders from the original, so the chain does not stack; plugins: [] restores the original file. A stretched clip keeps its stretch. Its position, length, fades and gain line do not move. One undo step; dry_run resolves the plugins and reports the output length and changes nothing. Not for a MIDI, bus or frozen track.",
                        { { "track", trackRef }, { "clip", clipRef },
                          { "plugins", prop ("array", "Plugins in order: each a name, or {\"plugin\": name, \"state\": base64} (at most 64; [] restores the original)") },
                          { "dry_run", prop ("boolean", "Resolve the plugins and report the output; write nothing, no undo step (default false)") } }, { "track", "clip", "plugins" }));
        list.add (tool ("detect_transients", "Lists the transients (note or drum onsets) inside the part a clip plays, each as a timeline position in samples, seconds, and bar and beat. Read only.",
                        { { "track", trackRef }, { "clip", clipRef }, { "sensitivity", prop ("number", "0 to 1, higher finds more onsets (default 0.5)") } }, { "track", "clip" }));
        list.add (tool ("strip_silence", "Cuts the silent parts out of a clip: one clip per sounding region, each at its own place on the timeline, with short fades at the cut edges. Refused when the clip is silent throughout. A clip with nothing to cut is left as it is. One undo step; dry_run lists the regions and changes nothing.",
                        { { "track", trackRef }, { "clip", clipRef }, { "threshold_db", prop ("number", "Level below which it is silent, -120 to 0 dB (default -50)") },
                          { "min_silence_ms", prop ("number", "Silent gaps shorter than this are kept (default 200)") },
                          { "pad_ms", prop ("number", "Sound kept before and after each region (default 10)") },
                          { "fade_ms", prop ("number", "Fade at each cut edge (default 5)") },
                          { "dry_run", prop ("boolean", "true: list the regions, change nothing (no undo step)") } }, { "track", "clip" }));
        list.add (tool ("conform_to_tempo", "Warps the unmuted audio clips of a track so that their transients land on the nearest line of a grid. A transient within 10 ms of a clip's start moves the clip. Transients that cannot be placed (a stretch outside 0.25 to 4, or a grid line not after the previous one) are skipped and listed with the reason. Every clip is checked before any changes; all clips are one undo step. dry_run lists the plan and changes nothing.",
                        { { "track", trackRef }, { "grid", prop ("string", "Grid: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\" or \"1/32\" (default the snap grid)") },
                          { "sensitivity", prop ("number", "0 to 1, higher finds more transients (default 0.5)") },
                          { "dry_run", prop ("boolean", "true: list the plan, change nothing (no undo step)") } }, { "track" }));
        list.add (tool ("delete_clip", "Removes an audio or MIDI clip from its track (a MIDI clip takes no ripple). With ripple: the audio and MIDI clips of ripple_tracks (or of its track) that start at or after its end move earlier by its length; a clip that starts before the end stays. Markers, the loop, the punch and automation do not move.",
                        { { "track", trackRef }, { "clip", clipRef },
                          { "ripple", prop ("boolean", "true: shift the later clips of ripple_tracks back by its length (default false)") },
                          { "ripple_tracks", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) } }) },
                          { "kind", clipKind },
                          { "dry_run", prop ("boolean", "With ripple, or on a MIDI clip: true reports and changes nothing (no undo step)") } }, { "track", "clip" }));
        list.add (tool ("set_clip", "Gain, fades, mute or name of a clip (give any of them). On a MIDI track the clip is a MIDI clip: it takes 'mute', 'name' and 'lock'. A muted clip is silent in playback and renders, and left out of a track or project export.",
                        { { "track", trackRef }, { "clip", clipRef }, { "gain_db", prop ("number", "Clip gain in dB, -100 to +24") },
                          { "fade_in_seconds", pos ("Fade in from silence, in seconds") }, { "fade_out_seconds", pos ("Fade out to silence, in seconds") },
                          { "mute", prop ("boolean", "") }, { "name", prop ("string", "") },
                          { "lock", prop ("string", "\"beats\": the start stays on its beat when the tempo changes (the sample moves with the map); \"samples\": it stays where it is in samples (the default)") },
                          { "gain_envelope", object ({ { "type", "array" },
                                                       { "description", "The clip's gain line, replacing the whole line: [[seconds_from_clip_start, db], ...], each db -60 to +12, linear in dB between the points and held at the ends. [] clears it." },
                                                       { "items", object ({ { "type", "array" } }) } }) },
                          { "layer", prop ("string", "'top' raises the clip above the others on its track, 'bottom' lowers it below them") }, { "kind", prop ("string", "\"audio\" or \"midi\": which clips 'clip' counts. Left out: the MIDI clips of a MIDI track, the audio clips of any other") } }, { "track", "clip" }));
        list.add (tool ("set_automation_mode", "The mode of an automation lane (created if missing; a plugin slot that does not exist is refused): read plays it; touch records while the control is held; latch records from the first touch until playback stops and holds the last value; write records from the start of a pass until playback stops, then the lane becomes touch. Writing needs live playback in the window: this server cannot play, so it only sets the mode, and the window writes the points while the transport plays.",
                        { { "track", trackRef }, { "target", prop ("string", "\"volume\", \"pan\" or \"plugin:<slot>:<param>\"") },
                          { "mode", prop ("string", "read, touch, latch or write") } }, { "track", "target", "mode" }));
        list.add (tool ("get_automation", "A track's automation lanes: each one's target, name, whether it is on, its mode, its point count and its points as rows (index, seconds, beats, value 0..1, curve, and what the value stands for: dB for the volume, -1..1 for the pan). 'limit' counts the points of all lanes together; to page a long lane give 'target' and 'offset'. Changes nothing.",
                        { { "track", trackRef }, { "target", prop ("string", "One lane: \"volume\", \"pan\" or \"plugin:<slot>:<param>\" (slot -1: the instrument); default: all") },
                          { "offset", prop ("integer", "With 'target': first point to return; default 0") }, { "limit", prop ("integer", "Most points in the answer; default 500, at most 2000") },
                          { "lane_offset", prop ("integer", "Without 'target': first lane to return; default 0 (at most 200 a call)") } }, { "track" }));
        list.add (tool ("set_automation", "Edits one automation lane in one undo step: 'points' replaces all its points (the lane is made if it is missing; [] leaves it empty), 'enabled' switches it on or off, 'delete' true removes it. At most 5000 points; one bad point refuses the call.",
                        { { "track", trackRef }, { "target", prop ("string", "\"volume\", \"pan\" or \"plugin:<slot>:<param>\" (slot -1: the instrument)") },
                          { "points", object ({ { "type", "array" }, { "description", "[{at_seconds or at_beats, value 0..1, curve?}]; the volume also takes 'db' (-100 to 12) and the pan 'pan' (-1 to 1) instead of 'value'; curve to the next point: \"linear\" (default), \"step\" or \"smooth\"" }, { "items", object ({ { "type", "object" } }) } }) },
                          { "enabled", prop ("boolean", "false: the lane keeps its points and is not played") }, { "delete", prop ("boolean", "true: remove the lane and its points (alone, without 'points' or 'enabled')") } }, { "track", "target" }));
        list.add (tool ("set_instrument", "Sets the instrument plugin of a MIDI track, in place of the one it has or of the built-in synth. The automation of the instrument before goes with it: 'automation_lanes_removed' says how many lanes. remove_plugin and bypass_plugin with slot -1 remove and bypass it. One undo step.",
                        { { "track", trackRef }, { "plugin", prop ("string", "Plugin name or the start of it (list_plugins)") } }, { "track", "plugin" }));
        list.add (tool ("comp_take", "Comps a range out of a take (a clip of a take group, from record): a new clip of the take's audio from start to end, on top of the track, so it plays there with the layering's crossfade at its edges. The range must lie inside the take and be at least 1 ms. One undo step.",
                        { { "track", trackRef }, { "clip", clipRef },
                          { "start_seconds", pos ("Where the range begins, in seconds") }, { "start_beats", pos ("Where the range begins, in quarter notes") },
                          { "end_seconds", pos ("Where the range ends, in seconds") }, { "end_beats", pos ("Where the range ends, in quarter notes") } }, { "track", "clip" }));
        list.add (tool ("promote_take", "Puts a take on top of its track, so it plays where it lies (a comp cannot be promoted: promote the take it came from). One undo step.",
                        { { "track", trackRef }, { "clip", clipRef } }, { "track", "clip" }));
        list.add (tool ("list_playlists", "The playlists of a track: each one's name, whether it plays, its clip and MIDI clip counts and where its clips end (seconds). A track with none has one, 'Playlist 1', and it plays.",
                        { { "track", trackRef } }, { "track" }));
        list.add (tool ("new_playlist", "Makes a playlist of a track and plays it: a copy of the playing clips ('current', the default) or none ('empty'). The name is unique on the track; left out, it is the smallest free 'Playlist N'. One undo step.",
                        { { "track", trackRef }, { "name", prop ("string", "Name for the new playlist, unique on the track (left out: the next free 'Playlist N')") },
                          { "from", prop ("string", "'current' (a copy of the playing clips, the default) or 'empty'") } }, { "track" }));
        list.add (tool ("switch_playlist", "Plays another playlist of a track; the clips of the one that plays are kept in it. One undo step.",
                        { { "track", trackRef }, { "name", prop ("string", "The playlist's name") } }, { "track", "name" }));
        list.add (tool ("rename_playlist", "Renames a playlist, the one that plays too. One undo step.",
                        { { "track", trackRef }, { "name", prop ("string", "The playlist's current name") }, { "new_name", prop ("string", "The new name, unique on the track") } },
                        { "track", "name", "new_name" }));
        list.add (tool ("delete_playlist", "Deletes a playlist that does not play, with its clips (undo gets them back). The one that plays cannot be deleted. One undo step.",
                        { { "track", trackRef }, { "name", prop ("string", "The playlist's name") } }, { "track", "name" }));
        list.add (tool ("list_scenes", "The mixer scenes of the project, in the order they were saved: each one's name, track count and master gain.", {}));
        list.add (tool ("save_scene", "Saves the mix as it is now as a named scene in the project: the master gain and master plugin bypasses; each track's fader, pan, stereo width, mute, solo, sends and plugin bypasses; each group's VCA offset. No plugin settings, clips or automation. Names are unique in any case; at most 100 scenes. One undo step.",
                        { { "name", prop ("string", "The scene's name") },
                          { "overwrite", prop ("boolean", "true: replace the scene of this name (default false)") } }, { "name" }));
        list.add (tool ("recall_scene", "Puts a scene back on the mix, one undo step. 'changes' lists what differs (from the mix as it was to the scene), 'skipped' what was not restored and why (a slot or a MIDI track's instrument that now holds another plugin or none, a frozen track's chain or instrument, a send or a group that is gone); a recorded track's sends become the scene's, so a send that is skipped (a feedback cycle, a bus that is gone) is not on the track afterwards, while the fader and the rest stay as recalled. 'automation' the lanes that play over or beside recalled values. Tracks added after the save are not touched. dry_run reports the same and changes nothing.",
                        { { "scene", prop ("string", "The scene's name") },
                          { "dry_run", prop ("boolean", "true: report, change nothing (no undo step)") } }, { "scene" }));
        list.add (tool ("diff_scenes", "What differs from scene 'a' to scene 'b', or, with 'b' left out, from 'a' to the mix as it is now: one entry per difference (track, where, field, from, to) with a sentence. Changes nothing.",
                        { { "a", prop ("string", "A scene's name") }, { "b", prop ("string", "Another scene's name; left out, the current mix") } }, { "a" }));
        list.add (tool ("delete_scene", "Removes a scene from the project. The mix does not change. One undo step.",
                        { { "scene", prop ("string", "The scene's name") } }, { "scene" }));
        list.add (tool ("rename_scene", "Gives a scene another name; one that another scene has, in any case, is refused. One undo step.",
                        { { "scene", prop ("string", "The scene's name now") }, { "new_name", prop ("string", "Its new name") } }, { "scene", "new_name" }));
        list.add (tool ("set_layering", "Layered clips: on, an upper clip covers the clips under it with equal-power crossfades at its edges; off, the clips are summed as in version 3 and older projects. Also the crossfade length.",
                        { { "layered", prop ("boolean", "true: layers and crossfades; false: the clips are summed") },
                          { "crossfade_ms", prop ("integer", "Crossfade length at an upper clip's edges, 0 to 2000 ms (default 10)") } }, {}));
        list.add (tool ("set_tempo", "Sets the tempo from a beat on (a tempo change takes effect at its beat; audio does not follow it, the grid does; a MIDI clip keeps its length in beats).",
                        { { "bpm", prop ("number", "20 to 300") }, { "beat", prop ("number", "Quarter note from the start where it takes effect (default 0: the whole project)") } }, { "bpm" }));
        list.add (tool ("get_tempo_map", "The tempo map: the tempo points (beat, bpm, ramp, and where each sits in ticks, samples and seconds), the meters (bar, beat, sample, time signature), the sample rate and the ticks per beat (1920).", {}));
        list.add (tool ("set_tempo_map", "Replaces the tempo points and/or the meters in one undo step. A value out of range is refused, never clamped, with the reason and the fix, and nothing changes: points strictly increasing in beat, the first at beat 0, bpm 20 to 300; meters strictly increasing in bar, the first at bar 1, numerator 1 to 32, denominator 1, 2, 4, 8, 16 or 32; at most 1000 of each. An omitted list is kept. Beat-locked clips, MIDI clips and markers move with their beats in the same step, and every MIDI clip, locked or not, keeps its length in beats; 'moves' lists each one that moves or changes length (kind clip, midi_clip or marker; track; clip or marker index; from_samples, to_samples; for a MIDI clip whose length changes from_length_samples, to_length_samples). dry_run checks and reports before and after, and the moves, without changing anything.",
                        { { "points", object ({ { "type", "array" }, { "description", "The whole tempo list: [{beat, bpm, ramp?}]; ramp glides linearly to the next point's bpm" },
                                                { "items", object ({ { "type", "object" } }) } }) },
                          { "meters", object ({ { "type", "array" }, { "description", "The whole meter list: [{bar, numerator, denominator}]" },
                                                { "items", object ({ { "type", "object" } }) } }) },
                          { "dry_run", prop ("boolean", "true: check and report, change nothing (no undo step)") } }, {}));
        list.add (tool ("convert_time", "Converts one position through the tempo map to bar and beat, beats, ticks, samples and seconds. Give exactly one of bar (1-based whole bar; with beat, the 1-based beat inside it, fractions allowed), beats, ticks, samples or seconds. Changes nothing.",
                        { { "bar", prop ("number", "1-based bar, a whole number") }, { "beat", prop ("number", "1-based beat inside the bar, fractions allowed; needs bar") },
                          { "beats", prop ("number", "quarter notes from the start of the project") }, { "ticks", prop ("number", "1920 per quarter note") },
                          { "samples", prop ("number", "samples at the session's rate") }, { "seconds", prop ("number", "seconds from the start") } }, {}));
        list.add (tool ("set_time_signature", "Sets the project's time signature.",
                        { { "numerator", prop ("integer", "Beats per bar, 1 to 32") }, { "denominator", prop ("integer", "1, 2, 4, 8, 16 or 32") } }, { "numerator", "denominator" }));
        list.add (tool ("add_marker", "Adds a named marker at a position. Its number is in the answer (added_index).",
                        { { "name", prop ("string", "Default: Marker") }, { "at_seconds", pos ("Where, in seconds") }, { "at_beats", pos ("Where, in quarter notes") },
                          { "lock", prop ("string", "\"beats\": the marker follows its beat when the tempo changes; \"samples\": it stays in samples (the default)") } }, {}));
        list.add (tool ("set_marker", "Moves, renames and/or locks a marker, one undo step. The markers are numbered in time order: 'marker' in the answer is its number afterwards.",
                        { { "marker", markerRef }, { "at_seconds", pos ("Where, in seconds") }, { "at_beats", pos ("Where, in quarter notes") }, { "name", prop ("string", "") },
                          { "lock", prop ("string", "\"beats\": the marker follows its beat when the tempo changes; \"samples\": it stays in samples") } }, { "marker" }));
        list.add (tool ("remove_marker", "Removes a marker.", { { "marker", markerRef } }, { "marker" }));
        list.add (tool ("set_grid", "The grid clips and notes snap to in the window, snapping on or off, and the metronome (heard in the window's playback, never in a render). Give at least one. The metronome is an undo step; the grid and snap are view settings, saved with the project.",
                        { { "grid", prop ("string", "\"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\" or \"1/32\"") }, { "snap", prop ("boolean", "") }, { "metronome", prop ("boolean", "") } }));
        list.add (tool ("get_monitor_chain", "The headphone correction the window plays through (its MONITOR strip), as last saved: the plugins in order, which are bypassed, and whether the whole chain is. It is this computer's, not the project's, and is in no render. Read only: the window owns the chain and would write over a change made here.", {}));
        list.add (tool ("set_loop", "Sets the loop: from start to end (the end must be after the start), on or off (default on).",
                        { { "start_seconds", pos ("in seconds") }, { "start_beats", pos ("in quarter notes") },
                          { "end_seconds", pos ("in seconds") }, { "end_beats", pos ("in quarter notes") }, { "on", prop ("boolean", "Default true") } }, {}));
        list.add (tool ("set_punch", "Sets the punch range: a take recorded with punch on is trimmed to start..end at the stop. Needs layered clips (the session must be layered, or the answer is the reason). The end must be after the start.",
                        { { "start_seconds", pos ("in seconds") }, { "start_beats", pos ("in quarter notes") },
                          { "end_seconds", pos ("in seconds") }, { "end_beats", pos ("in quarter notes") }, { "on", prop ("boolean", "Default true") } }, {}));
        list.add (tool ("set_master", "The master gain: applied to the playback and to mix.wav, never to the stems.",
                        { { "master_db", prop ("number", "-100 to +12 dB") } }, { "master_db" }));
        list.add (tool ("undo", "Undoes the last timeline edit (a clip, the mix, the master, the tempo, a marker, the loop, tracks, or plugins).", {}));
        list.add (tool ("redo", "Redoes the edit that undo took back.", {}));
        list.add (tool ("import_session", "Reads a session file into the open project: a DAWproject file (.dawproject, the open session format of several programs) or an .rpp text session (.rpp, plain text; its audio is referenced where it stands, a missing file is named in skipped, and FX chains, envelopes, sends and folders are named too) as ONE undo step: its audio tracks (with fader, pan and mute) and their audio clips, its note tracks with their note clips (one MIDI clip per clip, notes as they are), the volume and pan automation of its tracks (linear gain, normalised or linear pan), its markers, and, only when the project has no tracks yet, its tempo and meter; its audio is written into 'audio_folder' (default: NAME.import beside the file). Everything it cannot carry over (other automation, plugins, sends, warping, track groups, a clip that is not an audio or note clip) is listed by name in 'skipped'. dry_run reads the file and reports what would come in and what would not, writing nothing. Not for a project made by Olympus: use open_project for that.",
                        { { "path", prop ("string", "Absolute path of a .dawproject or .rpp file") },
                          { "audio_folder", prop ("string", "Folder for the audio of the file (default NAME.import beside it)") },
                          { "dry_run", prop ("boolean", "true: report what would come in and what would not; write nothing") } }, { "path" }));
        list.add (tool ("import_midi", "Reads a Standard MIDI File (type 0 or 1, in beats) into the timeline as one undo step: one new MIDI track per track of the file, or, with 'track', all its notes into one clip on that MIDI track.",
                        { { "path", prop ("string", "Absolute path, or relative to the working directory, of a .mid file") },
                          { "track", prop ("string", "A MIDI track (number from 0 or name): put the notes in one clip on it. Default: new tracks") },
                          { "at_seconds", pos ("Where the clips begin, in seconds (default 0)") }, { "at_beats", pos ("Where the clips begin, in quarter notes (default 0)") },
                          { "use_file_tempo", prop ("boolean", "Set the project's tempo (from the file's first tempo) and time signature. Default false") } }, { "path" }));
        const auto selectProp = object ({ { "type", "object" }, { "description", "Which notes: any of pitch_min, pitch_max (0-127), velocity_min, velocity_max (1-127), channel (1-16), start_beats_min and start_beats_max (beats from the clip's start; a note starts at or after the first and before the second), indices (a list from describe_midi). All that are given must hold; none: every note" } });
        list.add (tool ("describe_midi", "A MIDI track's clips and their notes as a compact table (index, start_beats and duration_beats from the clip's start, pitch, name (60 is C4), velocity, channel), so notes can be read without a picture. 'select' narrows the notes; 'offset' and 'limit' page them (at most 2000 a call), 'controller_offset' and 'controller_limit' its controllers. Changes nothing.",
                        { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'; default: every clip of the track") },
                          { "select", selectProp }, { "offset", prop ("integer", "First matching note to return; default 0") },
                          { "limit", prop ("integer", "Most notes per clip; default 500, at most 2000") },
                          { "controller_offset", prop ("integer", "First controller event to return; default 0") },
                          { "controller_limit", prop ("integer", "Most controller events per clip; default 500, at most 2000 ('controllers_truncated' says there are more)") } }, { "track" }));
        list.add (tool ("delete_notes", "Deletes notes of a MIDI clip by index, one undo step. The indices are the ones describe_midi gives now; the notes after a deleted one move up. One index that is not there refuses the call.",
                        { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                          { "indices", object ({ { "type", "array" }, { "description", "Note numbers from describe_midi, 1 to 2000 of them" }, { "items", object ({ { "type", "integer" } }) } }) } }, { "track", "clip", "indices" }));
        list.add (tool ("transform_notes", "Edits the notes of one MIDI clip in one undo step, by 'op' on the notes 'select' reaches (none: all). Ops and their settings: quantize (grid \"1 bar\"|\"1/2\"|\"1/4\"|\"1/8\"|\"1/16\"|\"1/32\", default the 1/4; strength 0-1, default 1; swing 0-1, default 0); transpose (semitones); move (delta_beats, delta_pitch); resize (delta_beats); humanize (timing_beats, velocity: the most each note moves, seeded, so the same call gives the same result); velocity (exactly one of set 1-127, add, scale); legato; remove_overlaps; reverse; invert. A setting that does not belong to the op is refused. Returns how many notes were selected and changed, and each changed note before and after (at most 200). dry_run returns the same and changes nothing.",
                        { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") }, { "op", prop ("string", "quantize, transpose, move, resize, humanize, velocity, legato, remove_overlaps, reverse, invert or strum") },
                          { "select", selectProp }, { "grid", prop ("string", "quantize: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\" or \"1/32\"") },
                          { "strength", prop ("number", "quantize: 0 to 1; 1 puts the start on the grid, 0.5 half way") }, { "swing", prop ("number", "quantize: 0 to 1; delays every other grid line by that part of half a step") },
                          { "semitones", prop ("integer", "transpose: up (positive) or down; a note stays inside 0-127") }, { "delta_beats", prop ("number", "move: later (positive) or earlier; resize: longer or shorter") },
                          { "delta_pitch", prop ("integer", "move: semitones") }, { "timing_beats", prop ("number", "humanize: the most a start moves, in beats") },
                          { "velocity", prop ("integer", "humanize: the most a velocity moves (0-127)") }, { "set", prop ("integer", "velocity: every note gets this velocity (1-127)") },
                          { "add", prop ("integer", "velocity: added to each note's velocity") }, { "scale", prop ("number", "velocity: each note's velocity times this") },
                          { "spacing_beats", prop ("number", "strum: the gap between one note of a chord and the next, above 0 and at most 4") },
                          { "direction", prop ("string", "strum: \"down\" (low note first, the default) or \"up\"") },
                          { "dry_run", prop ("boolean", "true: report what would change, change nothing (no undo step)") } }, { "track", "clip", "op" }));
        list.add (tool ("add_notes", "Adds notes to a MIDI clip in one undo step (at most 500 a call): each is {start_beats, duration_beats, pitch, velocity?, channel?}, with times in beats from the clip's start, pitch a number 0-127 or a name (\"C4\" is 60, \"F#3\", \"Bb2\"), velocity 1-127 (default 100) and channel 1-16 (default 1). Nothing is added if one note is refused. The answer names the index of the first note added (describe_midi lists them).",
                        { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                          { "notes", object ({ { "type", "array" }, { "description", "[{start_beats, duration_beats, pitch, velocity?, channel?}]" }, { "items", object ({ { "type", "object" } }) } }) } }, { "track", "clip", "notes" }));
        list.add (tool ("add_controllers", "Adds controller events to a MIDI clip in one undo step (at most 500 a call): each is {beats, cc, value, channel?} for a control change (cc 0-127, value 0-127; the sustain pedal is cc 64), {beats, bend, channel?} for a pitch bend (-8192 to 8191, 0 is centre), {beats, pressure, channel?} for channel pressure (0-127; with 'key', a number or a name like \"C4\", the pressure of that key alone) or {beats, program, channel?} for a program change (0-127), with beats from the clip's start. 'clear' true removes the clip's own first; without 'controllers' it only empties the clip's controllers. They play to the track's plugin or synth with the notes, are kept in the project and in an exported MIDI file; describe_midi lists them.",
                        { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                          { "controllers", object ({ { "type", "array" }, { "description", "[{beats, cc, value, channel?}, {beats, bend, channel?}, {beats, pressure, key?, channel?} (the channel's, or one key's) or {beats, program, channel?}]" }, { "items", object ({ { "type", "object" } }) } }) },
                          { "clear", prop ("boolean", "true: remove the clip's controllers first (default false)") } }, { "track", "clip" }));
        list.add (tool ("step_sequence", "Writes a step pattern into a MIDI clip in one undo step: 'lanes' are [{pitch, pattern, velocity?}] where the pattern is a string of steps, 'x' a hit, 'X' an accent, '.' (or '-') a rest, e.g. {\"pitch\":\"C2\",\"pattern\":\"x...x...x...x...\"}. A step is 'step_beats' long (a grid \"1/16\" or a number of beats; default 1/16); the pattern runs 'repeat' times (default 1) from 'start_beats' (default 0). A hit lasts 'gate' of a step (default 0.5). At most 500 notes; nothing is added if one lane is refused.",
                        { { "track", trackRef }, { "clip", prop ("integer", "A MIDI clip number from 0 on 'track'") },
                          { "lanes", object ({ { "type", "array" }, { "description", "[{pitch, pattern, velocity?}]" }, { "items", object ({ { "type", "object" } }) } }) },
                          { "step_beats", prop ("string", "\"1/16\" (default), \"1/8\", \"1/4\", \"1/32\", \"1/2\", \"1 bar\", or a number of beats") },
                          { "start_beats", prop ("number", "Where the pattern starts, in beats from the clip's start; default 0") }, { "repeat", prop ("integer", "How many times the pattern is written, 1 to 64; default 1") },
                          { "velocity", prop ("integer", "Velocity of a hit, 1-127; default 100") }, { "accent_velocity", prop ("integer", "Velocity of an accent, 1-127; default 127") },
                          { "gate", prop ("number", "How much of a step a hit lasts, above 0 and up to 1; default 0.5") } }, { "track", "clip", "lanes" }));
        list.add (tool ("export_midi", "Writes MIDI clips to a Standard MIDI File (type 1, 960 ticks per quarter note; the tempo map and time signature on track 0). An existing file is refused, with nothing written, unless 'overwrite' is true. Not an undo step.",
                        { { "path", prop ("string", "Absolute path ending in .mid, or relative to the working directory") },
                          { "track", prop ("string", "A MIDI track (number from 0 or name). Default: every MIDI track") },
                          { "clip", prop ("integer", "A MIDI clip number from 0 on 'track': exported alone, from beat 0. Default: all unmuted clips of the track") },
                          { "overwrite", prop ("boolean", "True to replace an existing file; default false") } }, { "path" }));
        list.add (tool ("add_group", "Adds a group of tracks (its links: gain, mute, solo and arm, all on by default, move the members together; a VCA offset is set with set_group). One undo step.",
                        { { "name", prop ("string", "Group name") },
                          { "links", object ({ { "type", "object" },
                                               { "description", "Which links are on: {gain, mute, solo, arm}, each true or false (default true)" },
                                               { "items", object ({ { "type", "object" } }) } }) } }, { "name" }));
        list.add (tool ("set_group", "Changes a group: name, active (the links apply only while it is on), the four links, the VCA offset (vca_db, -100 to +12 dB, added to the fader of every member) and colour. One undo step.",
                        { { "group", prop ("integer", "Group index from 0") }, { "name", prop ("string", "") }, { "active", prop ("boolean", "") },
                          { "gain", prop ("boolean", "Link the faders") }, { "mute", prop ("boolean", "Link the mutes") },
                          { "solo", prop ("boolean", "Link the solos") }, { "arm", prop ("boolean", "Link the arms") },
                          { "vca_db", prop ("number", "VCA offset in dB, -100 to +12") },
                          { "colour", prop ("string", "\"#RRGGBB\" or \"auto\"") } }, { "group" }));
        list.add (tool ("remove_group", "Removes a group: its members are in no group, and the groups after it move down one index. One undo step.",
                        { { "group", prop ("integer", "Group index from 0") } }, { "group" }));
        list.add (tool ("get_engine_stats",
                        "Measures the engine offline: plays the session as the device would (processBlock) over `seconds` from `from_seconds`, in blocks of "
                        "`block_frames`, and reports the load of each block against the time it lasts: the whole block, each track's, bus's and the master chain's "
                        "share (slowest first), the plugins on each, and advice (what to freeze or bypass). A muted track, or one a solo leaves silent, is skipped "
                        "and costs little. Changes no project state: not saved, not undoable. This machine offline is not the audio device; the window's own "
                        "figures from its last play or record are in `window`.",
                        { { "seconds", prop ("number", "Seconds to measure: above 0, at most 60 (default 10)") },
                          { "from_seconds", prop ("number", "Where the measure starts, in seconds from the start: 0 or later (default 0)") },
                          { "block_frames", prop ("integer", "Frames per block, from 16 to 8192 (default 512)") },
                          { "parallel", prop ("boolean", "Whether the tracks run on helper threads for this measure only (default: the setting in Settings.h)") } }));
        return list;
    }

    juce::var call (const juce::String& name, const juce::var& a, juce::String& error)
    {
        if (name == "list_plugins")
        {
            const auto query = a["query"].toString();
            if (query.trim().isNotEmpty())
            {
                juce::Array<juce::var> found;
                for (auto& n : session.catalog.names())
                {
                    juce::PluginDescription d;
                    if (! session.catalog.describe (n, d))
                        continue;
                    const auto profile = session.catalog.profileOf (n);
                    if (! profiles::matches (query, d.name, d.manufacturerName, profile))
                        continue;
                    found.add (object ({ { "plugin", n }, { "maker", d.manufacturerName }, { "format", d.pluginFormatName }, { "instrument", d.isInstrument },
                                         { "kind", profiles::kindName (profile.kind) }, { "family", juce::String (profile.family) },
                                         { "how_to_choose_a_sound", juce::String (profile.note) } }));
                }
                return object ({ { "matches", found }, { "note", found.isEmpty() ? "No installed plugin matches '" + query + "'. Call list_plugins without 'query', or rescan the plugin folders." : "" } });
            }
            juce::Array<juce::var> names;
            for (auto& n : session.catalog.names()) names.add (n);
            return object ({ { "installed", names }, { "note", names.isEmpty() ? "None found: plugins are installed as VST3 bundles (or Audio Units on macOS); see the Olympus README for the folders searched." : "" } });
        }
        if (name == "project_info")
            return session.describe();
        if (name == "plugin_notes")
        {
            juce::Array<juce::var> list;
            for (auto& n : adviceFor (session))
                list.add (object ({ { "severity", n.severity == ui::Severity::warning ? "warning" : "info" }, { "text", juce::String (n.text) } }));
            return object ({ { "guide", guideText() }, { "notes", list } });
        }
        // the window asks Save / Don't save before it replaces a project; the server has nobody to ask, so a project with unsaved changes is refused
        // unless the call says "discard": true
        const auto refuseUnsaved = [&]
        {
            bool dirty = false;
            { const juce::ScopedLock sl (session.lock); dirty = session.dirty && ! session.tracks.empty(); }
            const bool discard = a.hasProperty ("discard") && a["discard"].isBool() && (bool) a["discard"];
            if (! dirty || discard) return false;
            error = "The open project has unsaved changes, and this call would replace it. Save it first (save_project), or give \"discard\": true to throw the changes away.";
            return true;
        };
        if (name == "new_project")
        {
            if (refuseUnsaved()) return {};
            session.newProject (a["name"].toString());
            editor.clearUndo();
            snapshotStore.clear();
            return session.describe();
        }
        if (name == "open_project")
        {
            if (refuseUnsaved()) return {};
            if (! loadProject (resolvePath (a["path"].toString()), error)) return {};
            editor.clearUndo();
            snapshotStore.clear();
            auto d = session.describe();
            juce::Array<juce::var> w;
            for (auto& s : session.warnings) w.add (s);
            d.getDynamicObject()->setProperty ("warnings", w);
            return d;
        }
        if (name == "list_recent")
        {
            refreshShared();
            juce::Array<juce::var> items;
            for (const auto& r : recent)
            {
                const juce::File f (r);
                items.add (object ({ { "path", r }, { "name", f.getFileNameWithoutExtension() }, { "exists", f.existsAsFile() },
                                     { "modified", f.existsAsFile() ? f.getLastModificationTime().toISO8601 (true) : juce::String() } }));
            }
            return object ({ { "recent", items }, { "count", items.size() }, { "settings_file", settingsFile.getFullPathName() } });
        }
        if (name == "set_template_folder")
        {
            if (! a.hasProperty ("path") || a["path"].isVoid() || (a["path"].isString() && a["path"].toString().trim().isEmpty()))
            {
                changeShared ([] (Settings& st) { st.templateFolder = {}; });
                return object ({ { "template_folder", "" } });
            }
            const auto f = a["path"].isString() ? resolvePath (a["path"].toString().trim()) : juce::File();
            if (! f.isDirectory()) { error = "'path' must be an existing folder (got '" + a["path"].toString() + "'). Make it, or give another."; return {}; }
            changeShared ([&f] (Settings& st) { st.templateFolder = f.getFullPathName(); });
            return object ({ { "template_folder", templateFolder } });
        }
        if (name == "list_templates")
        {
            refreshShared();
            const auto dir = a["folder"].isString() && a["folder"].toString().trim().isNotEmpty() ? resolvePath (a["folder"].toString().trim()) : juce::File (templateFolder);
            if (dir == juce::File() || ! dir.isDirectory()) { error = "No template folder: give 'folder', or set_template_folder first."; return {}; }
            juce::Array<juce::var> items;
            for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.olympus"))
            {
                const auto xml = juce::parseXML (f);
                if (xml == nullptr || ! xml->hasTagName ("OlympusProject")) continue;
                items.add (object ({ { "template", f.getFileNameWithoutExtension() }, { "path", f.getFullPathName() }, { "name", xml->getStringAttribute ("name") },
                                     { "tracks", snapshots::summaryOf (*xml)["tracks"] }, { "bytes", (juce::int64) f.getSize() }, { "modified", f.getLastModificationTime().toISO8601 (true) } }));
            }
            return object ({ { "templates", items }, { "count", items.size() }, { "folder", dir.getFullPathName() } });
        }
        if (name == "new_from_template")
        {
            refreshShared();
            auto path = a["path"].isString() ? a["path"].toString().trim() : juce::String();
            if (path.isEmpty() && a["template"].isString() && a["template"].toString().trim().isNotEmpty())
            {
                if (templateFolder.isEmpty()) { error = "No template folder is set: give 'path', or set_template_folder first."; return {}; }
                path = juce::File (templateFolder).getChildFile (a["template"].toString().trim() + ".olympus").getFullPathName();
            }
            if (path.isEmpty()) { error = "Give 'path' (a saved .olympus project) or 'template' (a name from list_templates)."; return {}; }
            juce::String newName;
            if (a.hasProperty ("name") && ! a["name"].isVoid())
            {
                newName = a["name"].isString() ? a["name"].toString().trim() : juce::String();
                if (newName.isEmpty() || newName.length() > 60) { error = "'name' must be text of 1 to 60 characters."; return {}; }
            }
            const auto file = resolvePath (path);
            if (refuseUnsaved()) return {};
            if (! session.load (file, error)) return {};
            {
                // the template is read and let go: the new project has no file, so it cannot be saved over the template
                const juce::ScopedLock sl (session.lock);
                session.projectFile = juce::File();
                session.name = newName.isNotEmpty() ? newName : file.getFileNameWithoutExtension();
                session.dirty = true;
            }
            editor.clearUndo();
            snapshotStore.clear();
            auto d = session.describe();
            juce::Array<juce::var> w;
            for (auto& m : session.warnings) w.add (m);
            d.getDynamicObject()->setProperty ("warnings", w);
            d.getDynamicObject()->setProperty ("template", file.getFullPathName());
            return d;
        }
        if (name == "save_project")
        {
            const auto path = a["path"].toString().trim();
            if (a.hasProperty ("path") && ! a["path"].isVoid() && (! a["path"].isString() || path.isEmpty()))
            { error = "Give 'path': a non-empty project path (or omit 'path' to save to the current file)."; return {}; }
            bool overwrite = false;
            if (a.hasProperty ("overwrite") && ! a["overwrite"].isVoid())
            {
                if (! a["overwrite"].isBool()) { error = "'overwrite' must be true or false."; return {}; }
                overwrite = (bool) a["overwrite"];
            }
            const auto asked = path.isNotEmpty() ? resolvePath (path) : session.projectFile;
            if (asked == juce::File()) { error = "No path: this project has not been saved yet."; return {}; }
            const auto file = withProjectExtension (asked);
            if (! overwrite && file.exists() && file != session.projectFile)
            {
                error = file.getFullPathName() + " exists and is not the open project. Give another path, or \"overwrite\": true to replace it.";
                return {};
            }
            if (! overwrite && file == projectStamp.file && projectStamp.changedSince())
            {
                error = file.getFullPathName() + " was changed on disk (for example in the Olympus window) since this server last read or saved it, and saving would replace that. "
                        "Save to another path, open_project it again, or give \"overwrite\": true to replace it.";
                return {};
            }
            if (! session.save (file, error)) return {};
            projectStamp = FileStamp::of (file);
            return object ({ { "saved", session.projectFile.getFullPathName() } });
        }
        if (name == "add_track")
        {
            juce::String kind = "audio";
            if (a.hasProperty ("kind") && ! a["kind"].isVoid())
            {
                if (! a["kind"].isString())
                { error = "'kind' must be 'audio', 'midi', or 'bus'."; return {}; }
                kind = a["kind"].toString().trim().toLowerCase();
                if (kind != "audio" && kind != "midi" && kind != "bus")
                { error = "Unknown track kind '" + a["kind"].toString() + "'. Use 'audio', 'midi', or 'bus'."; return {}; }
            }
            if (kind == "bus")
            {
                if (editor.addBusTrack (a["name"].toString(), error) < 0) return {};
                return session.describe();
            }
            if (kind == "midi")
            {
                editor.addMidiTrack (a["name"].toString());
                return session.describe();
            }
            if (a.hasProperty ("empty") && a["empty"].isBool() && (bool) a["empty"])
            {
                editor.addEmptyTrack (a["name"].toString());
                return session.describe();
            }
            // the file is named before anything reads it: a missing or a non-string 'file' is the caller's mistake, not " contains no audio."
            if (! a.hasProperty ("file") || a["file"].isVoid())
            { error = "Give 'file' (an audio file path)."; return {}; }
            if (! a["file"].isString() || a["file"].toString().trim().isEmpty())
            { error = "'file' must be the path of an audio file (a string)."; return {}; }
            if (! editor.addTrack (resolvePath (a["file"].toString()), a["name"].toString(), error)) return {};
            return session.describe();
        }

        // the timeline that names no track: the tempo, the time signature, markers, the loop and the master
        if (name == "import_session")
        {
            const auto fail = [&error] (const juce::String& why, const juce::String& fix)
            {
                error = why + " " + fix;
                return object ({ { "why", why }, { "fix", fix } });
            };
            if (! a.hasProperty ("path") || ! a["path"].isString() || a["path"].toString().trim().isEmpty())
                return fail ("Give 'path': the absolute path of a .dawproject or .rpp file.", "Export the session from the other program as DAWproject first.");
            const auto file = resolvePath (a["path"].toString().trim());
            bool dryRun = false;
            if (a.hasProperty ("dry_run") && ! a["dry_run"].isVoid())
            {
                if (! a["dry_run"].isBool()) return fail ("'dry_run' must be true or false.", "Leave it out for false.");
                dryRun = (bool) a["dry_run"];
            }
            juce::File folder = file.getParentDirectory().getChildFile (file.getFileNameWithoutExtension() + ".import");
            if (a.hasProperty ("audio_folder") && ! a["audio_folder"].isVoid())
            {
                if (! a["audio_folder"].isString() || a["audio_folder"].toString().trim().isEmpty()) return fail ("'audio_folder' must be a folder path.", "Leave it out for NAME.import beside the file.");
                folder = resolvePath (a["audio_folder"].toString().trim());
            }
            // the file is read and its changes made by sessionimport::run (the same code as the window's Lib menu), through this server's tools
            const auto result = sessionimport::run (session, editor, file, folder, dryRun, [this] (const juce::String& tool, const juce::var& args, juce::String& callError)
            {
                call (tool, args, callError);
            });
            if (! result.ok)
                return fail (result.why, result.fix);
            juce::Array<juce::var> skippedVar;
            for (const auto& x : result.skipped) skippedVar.add (x);
            if (result.dryRun)
                return object ({ { "dry_run", true }, { "tracks", result.tracks }, { "clips", result.clips }, { "markers", result.markers },
                                 { "tempo_bpm", result.tempoBpm }, { "skipped", juce::var (skippedVar) }, { "audio_files", result.audioFiles } });
            juce::Array<juce::var> files;
            for (const auto& f : result.files) files.add (f);
            return object ({ { "imported", true }, { "tracks", result.tracks }, { "clips", result.clips }, { "markers", result.markers },
                             { "tempo_taken", result.tempoTaken }, { "audio_files", juce::var (files) }, { "skipped", juce::var (skippedVar) },
                             { "undo_step", result.undoStep }, { "can_undo", result.canUndo } });
        }
        if (name == "import_midi")
        {
            if (! a.hasProperty ("path") || ! a["path"].isString() || a["path"].toString().trim().isEmpty())
            { error = "Give 'path': the absolute path of a .mid file."; return {}; }
            const auto file = resolvePath (a["path"].toString().trim());
            juce::int64 at = 0;
            if (a.hasProperty ("at_seconds") || a.hasProperty ("at_beats"))
            {
                const auto p = position (a, "at", error);
                if (! p) return {};
                at = *p;
            }
            int intoTrack = -1;
            if (a.hasProperty ("track") && ! a["track"].isVoid())
            {
                intoTrack = session.findTrack (a["track"], error);
                if (intoTrack < 0) return {};
            }
            bool useTempo = false;
            if (a.hasProperty ("use_file_tempo") && ! a["use_file_tempo"].isVoid())
            {
                if (! a["use_file_tempo"].isBool()) { error = "'use_file_tempo' must be true or false."; return {}; }
                useTempo = (bool) a["use_file_tempo"];
            }
            std::vector<int> made;
            if (! editor.importMidiFile (file, at, intoTrack, useTempo, error, &made)) return {};
            juce::Array<juce::var> tracks;
            for (int t : made) tracks.add (t);
            return object ({ { "tracks", tracks }, { "file", file.getFullPathName() } });
        }
        if (name == "add_controllers")
        {
            const auto fail = [&error] (const juce::String& why, const juce::String& fix)
            {
                error = why + " " + fix;
                return object ({ { "why", why }, { "fix", fix } });
            };
            const int track = session.findTrack (a["track"], error);
            if (track < 0) return {};
            int clip = -1;
            if (! wholeNumber (a["clip"], clip)) return fail ("Give 'clip': a MIDI clip number from 0 on the track.", "describe_midi lists the clips.");
            const auto listVar = a["controllers"];
            if (a["clear"].isBool() && (bool) a["clear"] && (listVar.isVoid() || (listVar.getArray() != nullptr && listVar.getArray()->isEmpty())))
            {
                int removed = 0;
                {
                    const juce::ScopedLock sl (session.lock);
                    const auto& clips = session.tracks[(size_t) track]->midiClips;
                    if (juce::isPositiveAndBelow (clip, (int) clips.size())) removed = (int) clips[(size_t) clip].controllers.size();
                }
                if (! editor.setMidiControllers (track, clip, {}, "Clear MIDI controllers", error)) return {};
                return object ({ { "added", 0 }, { "cleared", true }, { "removed", removed }, { "can_undo", editor.canUndo() } });
            }
            if (listVar.getArray() == nullptr || listVar.getArray()->isEmpty())
                return fail ("'controllers' must be a list with at least one entry.", "Give e.g. {\"controllers\":[{\"beats\":0,\"cc\":64,\"value\":127}]}.");
            const auto& list = *listVar.getArray();
            if (list.size() > limits::kControllersPerCall)
                return fail ("At most " + juce::String (limits::kControllersPerCall) + " controller events can be added in one call (got " + juce::String (list.size()) + ").", "Split them over several calls.");
            bool clear = false;
            if (a.hasProperty ("clear") && ! a["clear"].isVoid())
            {
                if (! a["clear"].isBool()) return fail ("'clear' must be true or false.", "Leave it out for false.");
                clear = (bool) a["clear"];
            }
            std::vector<MidiController> events;
            for (int i = 0; i < list.size(); ++i)
            {
                const auto& e = list.getReference (i);
                const auto where = "Controller " + juce::String (i) + ": ";
                if (e.getDynamicObject() == nullptr) return fail (where + "is not an object.", "Each is {beats, cc, value, channel?}, {beats, bend, channel?}, {beats, pressure, key?, channel?} or {beats, program, channel?}.");
                MidiController c;
                if (! finiteNumber (e["beats"], c.beat) || c.beat < 0.0 || c.beat > 1e7) return fail (where + "'beats' must be a number from 0 to 1e7.", "Beats from the clip's start.");
                const bool hasCc = e.hasProperty ("cc"), hasBend = e.hasProperty ("bend"), hasPressure = e.hasProperty ("pressure"), hasProgram = e.hasProperty ("program");
                if ((int) hasCc + (int) hasBend + (int) hasPressure + (int) hasProgram != 1)
                    return fail (where + "give one of 'cc' with 'value', 'bend', 'pressure' and 'program', not both and not neither.", "{beats:0, cc:64, value:127}, {beats:0, bend:2048}, {beats:0, pressure:90}, {beats:0, pressure:90, key:\"C4\"} or {beats:0, program:4}.");
                if (e.hasProperty ("key") && ! hasPressure) return fail (where + "'key' goes with 'pressure'.", "Leave it out.");
                if (hasBend)
                {
                    c.kind = MidiController::Kind::Bend;
                    if (! wholeNumber (e["bend"], c.value) || c.value < -8192 || c.value > 8191) return fail (where + "'bend' must be a whole number from -8192 to 8191.", "0 is centre.");
                }
                else if (hasProgram)
                {
                    c.kind = MidiController::Kind::Program;
                    if (! wholeNumber (e["program"], c.value) || c.value < 0 || c.value > 127) return fail (where + "'program' must be a whole number from 0 to 127.", "0 is the first program.");
                }
                else if (hasPressure)
                {
                    c.kind = e.hasProperty ("key") ? MidiController::Kind::KeyPressure : MidiController::Kind::Pressure;
                    if (! wholeNumber (e["pressure"], c.value) || c.value < 0 || c.value > 127) return fail (where + "'pressure' must be a whole number from 0 to 127.", "0 is none.");
                    if (e.hasProperty ("key") && (c.number = miditools::parsePitch (e["key"])) < 0) return fail (where + "'key' must be a number 0-127 or a note name like \"C4\".", "Leave it out for the pressure of the whole channel.");
                }
                else
                {
                    if (! wholeNumber (e["cc"], c.number) || c.number < 0 || c.number > 127) return fail (where + "'cc' must be a whole number from 0 to 127.", "64 is the sustain pedal, 1 the modulation wheel.");
                    if (! wholeNumber (e["value"], c.value) || c.value < 0 || c.value > 127) return fail (where + "'value' must be a whole number from 0 to 127.", "Give the value with 'cc'.");
                }
                if (e.hasProperty ("channel") && (! wholeNumber (e["channel"], c.channel) || c.channel < 1 || c.channel > 16)) return fail (where + "'channel' must be a whole number from 1 to 16.", "Leave it out for 1.");
                events.push_back (c);
            }
            int added = 0;
            if (! editor.addMidiControllers (track, clip, events, clear, added, error)) return {};
            return object ({ { "added", added }, { "cleared", clear }, { "can_undo", editor.canUndo() } });
        }
        if (name == "add_notes" || name == "step_sequence")
        {
            const auto fail = [&error] (const juce::String& why, const juce::String& fix)
            {
                error = why + " " + fix;
                return object ({ { "why", why }, { "fix", fix } });
            };
            const int track = session.findTrack (a["track"], error);
            if (track < 0) return {};
            int clip = -1;
            if (! wholeNumber (a["clip"], clip)) return fail ("Give 'clip': a MIDI clip number from 0 on the track.", "describe_midi lists the clips.");
            {
                const juce::ScopedLock sl (session.lock);
                if (! session.tracks[(size_t) track]->isMidi) return fail ("Track " + juce::String (track) + " is not a MIDI track.", "Use a track made with add_track kind 'midi'.");
                const int clips = (int) session.tracks[(size_t) track]->midiClips.size();
                if (! juce::isPositiveAndBelow (clip, clips))
                    return fail ("No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String (clips) + ").", "describe_midi lists them.");
            }
            std::vector<MidiNote> toAdd;
            const auto notesVar = a[name == "add_notes" ? "notes" : "lanes"];
            if (notesVar.getArray() == nullptr || notesVar.getArray()->isEmpty())
                return fail ("'" + juce::String (name == "add_notes" ? "notes" : "lanes") + "' must be a list with at least one entry.", name == "add_notes" ? "Give e.g. {\"notes\":[{\"start_beats\":0,\"duration_beats\":1,\"pitch\":\"C4\"}]}." : "Give e.g. {\"lanes\":[{\"pitch\":\"C2\",\"pattern\":\"x...x...\"}]}.");
            if (name == "add_notes")
            {
                const auto& list = *notesVar.getArray();
                if (list.size() > limits::kNotesAddedPerCall)
                    return fail ("At most " + juce::String (limits::kNotesAddedPerCall) + " notes can be added in one call (got " + juce::String (list.size()) + ").", "Split them over several calls.");
                for (int i = 0; i < list.size(); ++i)
                {
                    const auto& n = list.getReference (i);
                    const auto where = "Note " + juce::String (i) + ": ";
                    if (! n.isObject()) return fail (where + "is not an object.", "Each note is {start_beats, duration_beats, pitch, velocity?, channel?}.");
                    MidiNote note;
                    double start = 0.0, dur = 0.0;
                    if (! finiteNumber (n["start_beats"], start) || ! finiteNumber (n["duration_beats"], dur))
                        return fail (where + "'start_beats' and 'duration_beats' must be numbers.", "Give both, in beats from the clip's start.");
                    const int pitch = miditools::parsePitch (n["pitch"]);
                    if (pitch < 0) return fail (where + "'pitch' must be a number 0-127 or a note name like \"C4\".", "60 is C4.");
                    note.startBeat = start; note.durationBeats = dur; note.pitch = pitch;
                    if (n.hasProperty ("velocity") && (! wholeNumber (n["velocity"], note.velocity) || note.velocity < 1 || note.velocity > 127)) return fail (where + "'velocity' must be a whole number from 1 to 127.", "Leave it out for 100.");
                    if (n.hasProperty ("channel") && (! wholeNumber (n["channel"], note.channel) || note.channel < 1 || note.channel > 16)) return fail (where + "'channel' must be a whole number from 1 to 16.", "Leave it out for 1.");
                    toAdd.push_back (note);
                }
            }
            else
            {
                // The JSON types are read here; the numbers and the pattern are checked by miditools::stepNotes, which the dialog uses too.
                miditools::StepSpec spec;
                if (a.hasProperty ("step_beats") && ! a["step_beats"].isVoid())
                {
                    bool found = false;
                    for (const Grid g : kGrids)
                        if (a["step_beats"].isString() && a["step_beats"].toString() == gridName (g)) { spec.stepBeats = session.tempo.gridBeats (g, 0.0); found = true; }
                    if (! found && ! finiteNumber (a["step_beats"], spec.stepBeats))
                        return fail ("'step_beats' must be a grid (\"1/16\", \"1/8\", ...) or a number of beats above 0 and at most 16.", "Leave it out for 1/16.");
                }
                if (a.hasProperty ("start_beats") && ! finiteNumber (a["start_beats"], spec.startBeats)) return fail ("'start_beats' must be a number, 0 or more.", "Leave it out for 0.");
                if (a.hasProperty ("repeat") && ! wholeNumber (a["repeat"], spec.repeat)) return fail ("'repeat' must be a whole number from 1 to 64.", "Leave it out for 1.");
                if (a.hasProperty ("velocity") && ! wholeNumber (a["velocity"], spec.velocity)) return fail ("'velocity' must be a whole number from 1 to 127.", "Leave it out for 100.");
                if (a.hasProperty ("accent_velocity") && ! wholeNumber (a["accent_velocity"], spec.accentVelocity)) return fail ("'accent_velocity' must be a whole number from 1 to 127.", "Leave it out for 127.");
                if (a.hasProperty ("gate") && ! finiteNumber (a["gate"], spec.gate)) return fail ("'gate' must be a number above 0 and up to 1.", "Leave it out for 0.5.");
                const auto& lanes = *notesVar.getArray();
                std::vector<miditools::StepLane> stepLanes;
                for (int i = 0; i < lanes.size(); ++i)
                {
                    const auto& lane = lanes.getReference (i);
                    const auto where = "Lane " + juce::String (i) + ": ";
                    if (! lane.isObject() || ! lane["pattern"].isString()) return fail (where + "needs a 'pattern' string.", "Each lane is {pitch, pattern, velocity?}, e.g. \"x...x...\".");
                    miditools::StepLane sl;
                    sl.pitch = miditools::parsePitch (lane["pitch"]);
                    if (sl.pitch < 0) return fail (where + "'pitch' must be a number 0-127 or a note name like \"C2\".", "60 is C4.");
                    if (lane.hasProperty ("velocity") && (! wholeNumber (lane["velocity"], sl.velocity) || sl.velocity < 1 || sl.velocity > 127)) return fail (where + "'velocity' must be a whole number from 1 to 127.", "Leave it out for the call's velocity.");
                    sl.pattern = lane["pattern"].toString();
                    stepLanes.push_back (sl);
                }
                miditools::StepRefusal refusal;
                if (! miditools::stepNotes (spec, stepLanes, toAdd, refusal)) return fail (refusal.why, refusal.fix);
            }
            int first = 0;
            if (! editor.addMidiNotes (track, clip, toAdd, first, error)) return {};
            return object ({ { "track", track }, { "clip", clip }, { "added", (int) toAdd.size() }, { "first_index", first }, { "note_count", first + (int) toAdd.size() } });
        }

        if (name == "describe_midi" || name == "transform_notes")
        {
            const int track = session.findTrack (a["track"], error);
            if (track < 0) return {};
            miditools::Selection sel;
            if (a.hasProperty ("select") && ! a["select"].isVoid())
            {
                const auto& sv = a["select"];
                if (! sv.isObject()) { error = "'select' must be an object, e.g. {\"pitch_min\": 60, \"pitch_max\": 71}."; return {}; }
                static const char* const keys[] = { "pitch_min", "pitch_max", "velocity_min", "velocity_max", "channel", "start_beats_min", "start_beats_max", "indices" };
                for (const auto& prop : sv.getDynamicObject()->getProperties())
                {
                    bool known = false;
                    for (const char* k : keys) known = known || prop.name.toString() == k;
                    if (! known) { error = "'select' has no '" + prop.name.toString() + "'. It takes: pitch_min, pitch_max, velocity_min, velocity_max, channel, start_beats_min, start_beats_max, indices."; return {}; }
                }
                const auto whole = [&] (const char* key, int lo, int hi, int& out)
                {
                    if (! sv.hasProperty (key)) return true;
                    if (! wholeNumber (sv[key], out) || out < lo || out > hi) { error = "select." + juce::String (key) + " must be a whole number from " + juce::String (lo) + " to " + juce::String (hi) + "."; return false; }
                    return true;
                };
                const auto real = [&] (const char* key, double& out)
                {
                    if (! sv.hasProperty (key)) return true;
                    if (! finiteNumber (sv[key], out)) { error = "select." + juce::String (key) + " must be a number."; return false; }
                    return true;
                };
                if (! whole ("pitch_min", 0, 127, sel.pitchMin) || ! whole ("pitch_max", 0, 127, sel.pitchMax)
                    || ! whole ("velocity_min", 0, 127, sel.velocityMin) || ! whole ("velocity_max", 0, 127, sel.velocityMax)
                    || ! whole ("channel", 1, 16, sel.channel) || ! real ("start_beats_min", sel.startMin) || ! real ("start_beats_max", sel.startMax))
                    return {};
                if (sel.pitchMin > sel.pitchMax || sel.velocityMin > sel.velocityMax || sel.startMin >= sel.startMax)
                { error = "select: a minimum must be below its maximum."; return {}; }
                if (sv.hasProperty ("indices"))
                {
                    const auto* list = sv["indices"].getArray();
                    if (list == nullptr) { error = "select.indices must be a list of note numbers (from describe_midi)."; return {}; }
                    for (const auto& v : *list)
                    {
                        int n = 0;
                        if (! wholeNumber (v, n)) { error = "select.indices must be a list of note numbers (from describe_midi)."; return {}; }
                        sel.indices.push_back (n);
                    }
                    sel.hasIndices = true;
                }
            }
            int clip = -1;
            if (a.hasProperty ("clip") && ! a["clip"].isVoid())
            {
                if (! wholeNumber (a["clip"], clip)) { error = "'clip' must be a MIDI clip number from 0."; return {}; }
            }
            else if (name == "transform_notes") { error = "Give 'clip': a MIDI clip number from 0 on the track (describe_midi lists them)."; return {}; }

            if (name == "describe_midi")
            {
                int offset = 0, limit = limits::kNotesDefaultPerCall;
                if (a.hasProperty ("offset") && (! wholeNumber (a["offset"], offset))) { error = "'offset' must be a whole number from 0."; return {}; }
                if (a.hasProperty ("limit") && (! wholeNumber (a["limit"], limit) || limit < 1 || limit > limits::kNotesPerCall)) { error = "'limit' must be a whole number from 1 to 2000."; return {}; }
                int controllerOffset = 0, controllerLimit = 500;
                if (a.hasProperty ("controller_offset") && (! wholeNumber (a["controller_offset"], controllerOffset) || controllerOffset < 0)) { error = "'controller_offset' must be a whole number from 0."; return {}; }
                if (a.hasProperty ("controller_limit") && (! wholeNumber (a["controller_limit"], controllerLimit) || controllerLimit < 1 || controllerLimit > limits::kControllersListed))
                { error = "'controller_limit' must be a whole number from 1 to " + juce::String (limits::kControllersListed) + "."; return {}; }
                const juce::ScopedLock sl (session.lock);
                if (! session.tracks[(size_t) track]->isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track."; return {}; }
                const auto& clips = session.tracks[(size_t) track]->midiClips;
                if (clip >= (int) clips.size() || (clip < 0 && a.hasProperty ("clip") && ! a["clip"].isVoid()))
                { error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")."; return {}; }
                juce::Array<juce::var> out;
                for (int c = 0; c < (int) clips.size(); ++c)
                    if (clip < 0 || c == clip)
                        out.add (miditools::describeClip (session, c, clips[(size_t) c], miditools::select (clips[(size_t) c], sel), offset, limit, controllerOffset, controllerLimit));
                return object ({ { "track", track }, { "units", object ({ { "start_beats", "beats from the clip's start" }, { "duration_beats", "beats" }, { "pitch", "MIDI note number, 60 is C4" } }) }, { "clips", out } });
            }

            // transform_notes
            std::string opName = a["op"].toString().toStdString();
            const miditools::OpSpec* spec = nullptr;
            for (const auto& sp : miditools::opSpecs()) if (opName == sp.name) spec = &sp;
            if (spec == nullptr)
            { error = "'op' must be one of: quantize, transpose, move, resize, humanize, velocity, legato, remove_overlaps, reverse, invert, strum."; return {}; }
            static const char* const allSettings[] = { "grid", "strength", "swing", "semitones", "delta_beats", "delta_pitch", "timing_beats", "velocity", "set", "add", "scale", "spacing_beats", "direction" };
            for (const char* k : allSettings)
            {
                if (! a.hasProperty (k)) continue;
                bool belongs = false;
                for (const char* own : spec->settings) belongs = belongs || std::string (own) == k;
                if (! belongs)
                { error = "'" + juce::String (k) + "' does not belong to op '" + juce::String (opName) + "'." + (spec->settings.empty() ? juce::String (" It takes no settings.") : juce::String (" Settings for it: ") + [&] { juce::StringArray s2; for (const char* o : spec->settings) s2.add (o); return s2.joinIntoString (", "); }() + "."); return {}; }
            }
            miditools::Op op;
            op.kind = spec->kind;
            if (a.hasProperty ("grid"))
            {
                bool found = false;
                for (const Grid g : kGrids)
                    if (a["grid"].isString() && a["grid"].toString() == gridName (g)) { op.grid = g; found = true; }
                if (! found) { error = "'grid' must be one of: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\", \"1/32\"."; return {}; }
            }
            if (! numberArg (a, "strength", op.strength, error) || ! numberArg (a, "swing", op.swing, error)
                || ! numberArg (a, "delta_beats", op.deltaBeats, error) || ! numberArg (a, "timing_beats", op.timingBeats, error)
                || ! numberArg (a, "scale", op.velocityScale, error))
                return {};
            if (op.strength < 0.0 || op.strength > 1.0) { error = "'strength' must be a number from 0 to 1."; return {}; }
            if (op.swing < 0.0 || op.swing > 1.0) { error = "'swing' must be a number from 0 to 1."; return {}; }
            if (op.timingBeats < 0.0) { error = "'timing_beats' must be 0 or more."; return {}; }
            if (a.hasProperty ("scale") && (op.velocityScale <= 0.0 || op.velocityScale > 10.0)) { error = "'scale' must be a number above 0 and up to 10."; return {}; }
            if (a.hasProperty ("semitones") && (! wholeNumber (a["semitones"], op.semitones) || op.semitones < -127 || op.semitones > 127)) { error = "'semitones' must be a whole number from -127 to 127."; return {}; }
            if (a.hasProperty ("delta_pitch") && (! wholeNumber (a["delta_pitch"], op.deltaPitch) || op.deltaPitch < -127 || op.deltaPitch > 127)) { error = "'delta_pitch' must be a whole number from -127 to 127."; return {}; }
            if (a.hasProperty ("velocity") && (! wholeNumber (a["velocity"], op.velocityRange) || op.velocityRange < 0 || op.velocityRange > 127)) { error = "'velocity' must be a whole number from 0 to 127."; return {}; }
            if (a.hasProperty ("set") && (! wholeNumber (a["set"], op.velocitySet) || op.velocitySet < 1 || op.velocitySet > 127)) { error = "'set' must be a whole number from 1 to 127."; return {}; }
            if (a.hasProperty ("add") && (! wholeNumber (a["add"], op.velocityAdd) || op.velocityAdd < -127 || op.velocityAdd > 127)) { error = "'add' must be a whole number from -127 to 127."; return {}; }
            op.scaleVelocity = a.hasProperty ("scale");
            if (! numberArg (a, "spacing_beats", op.spacingBeats, error)) return {};
            if (a.hasProperty ("direction"))
            {
                const auto dir = a["direction"].isString() ? a["direction"].toString() : juce::String();
                if (dir != "down" && dir != "up") { error = "'direction' must be \"down\" or \"up\"."; return {}; }
                op.strumDown = dir == "down";
            }
            if (spec->kind == miditools::Kind::Strum && (! a.hasProperty ("spacing_beats") || op.spacingBeats <= 0.0 || op.spacingBeats > 4.0)) { error = "op 'strum' needs 'spacing_beats', above 0 and at most 4."; return {}; }
            if (spec->kind == miditools::Kind::Velocity)
            {
                const int given = (int) a.hasProperty ("set") + (int) a.hasProperty ("add") + (int) a.hasProperty ("scale");
                if (given != 1) { error = "op 'velocity' needs exactly one of 'set', 'add' or 'scale'."; return {}; }
            }
            if (spec->kind == miditools::Kind::Transpose && ! a.hasProperty ("semitones")) { error = "op 'transpose' needs 'semitones'."; return {}; }
            if (spec->kind == miditools::Kind::Move && ! a.hasProperty ("delta_beats") && ! a.hasProperty ("delta_pitch")) { error = "op 'move' needs 'delta_beats' and/or 'delta_pitch'."; return {}; }
            if (spec->kind == miditools::Kind::Resize && ! a.hasProperty ("delta_beats")) { error = "op 'resize' needs 'delta_beats'."; return {}; }
            if (spec->kind == miditools::Kind::Humanize && ! a.hasProperty ("timing_beats") && ! a.hasProperty ("velocity")) { error = "op 'humanize' needs 'timing_beats' and/or 'velocity'."; return {}; }
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return {};

            std::vector<MidiNote> before;
            std::vector<int> idx;
            {
                const juce::ScopedLock sl (session.lock);
                if (! session.tracks[(size_t) track]->isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track."; return {}; }
                const auto& clips = session.tracks[(size_t) track]->midiClips;
                if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
                { error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + "); describe_midi lists them."; return {}; }
                before = clips[(size_t) clip].notes;
                idx = miditools::select (clips[(size_t) clip], sel);
            }
            std::vector<MidiNote> after = before;
            bool ok = true;
            if (! idx.empty())
            {
                if (dryRun)
                    ok = editor.previewMidi (track, clip, [&] (juce::String& e) { return miditools::apply (session, editor, track, clip, idx, op, e); }, after, error);
                else
                {
                    ok = miditools::apply (session, editor, track, clip, idx, op, error);
                    if (ok)
                    {
                        const juce::ScopedLock sl (session.lock);
                        after = session.tracks[(size_t) track]->midiClips[(size_t) clip].notes;
                    }
                }
            }
            if (! ok) return {};
            int changed = 0;
            auto diff = miditools::changesVar (before, after, limits::kChangesListed, changed);
            auto* d = diff.getDynamicObject();
            d->setProperty ("track", track);
            d->setProperty ("clip", clip);
            d->setProperty ("op", juce::String (opName));
            d->setProperty ("dry_run", dryRun);
            d->setProperty ("selected", (int) idx.size());
            d->setProperty ("changed", changed);
            if (idx.empty()) d->setProperty ("note", "No note matches 'select', so nothing was done. describe_midi lists the notes.");
            return diff;
        }

        if (name == "export_midi")
        {
            if (! a.hasProperty ("path") || ! a["path"].isString() || a["path"].toString().trim().isEmpty())
            { error = "Give 'path': the absolute path of the .mid file to write."; return {}; }
            const auto file = withMidiExtension (resolvePath (a["path"].toString().trim()));
            int track = -1, clip = -1;
            if (a.hasProperty ("track") && ! a["track"].isVoid())
            {
                track = session.findTrack (a["track"], error);
                if (track < 0) return {};
            }
            if (a.hasProperty ("clip") && ! a["clip"].isVoid())
            {
                if (track < 0) { error = "Give 'track' with 'clip'."; return {}; }
                const auto parsed = parseNonNegativeInt (a["clip"].toString());
                if (! parsed) { error = "'clip' must be a MIDI clip number from 0."; return {}; }
                clip = *parsed;
            }
            if (a.hasProperty ("overwrite") && ! a["overwrite"].isVoid() && ! a["overwrite"].isBool()) { error = "'overwrite' must be true or false."; return {}; }
            if (file.exists() && ! (bool) a["overwrite"])
            {
                error = file.getFullPathName() + " exists. Give another path, or \"overwrite\": true to replace it.";
                return {};
            }
            if (! editor.exportMidi (file, track, clip, error)) return {};
            return object ({ { "exported", file.getFullPathName() } });
        }
        if (name == "set_tempo")
        {
            if (! a.hasProperty ("bpm")) { error = "Give 'bpm' (20 to 300)."; return {}; }
            double bpm = 0.0;
            if (! finiteNumber (a["bpm"], bpm)) { error = "'bpm' must be a number (20 to 300)."; return {}; }
            double beat = 0.0;
            if (a.hasProperty ("beat"))
            {
                if (! finiteNumber (a["beat"], beat) || beat < 0.0)
                { error = "'beat' must be a number 0 or more: quarter notes from the start of the project."; return {}; }
            }
            if (! (bpm >= TempoMap::kMinBpm && bpm <= TempoMap::kMaxBpm)) { error = "'bpm' must be 20 to 300 (got " + juce::String (bpm) + ")."; return {}; }
            if (! editor.setTempo (beat, bpm, error)) return {};
            return session.describe();
        }
        if (name == "get_tempo_map")
        {
            const juce::ScopedLock sl (session.lock);
            return tempoMapJson (session.tempo);
        }
        if (name == "set_tempo_map")
        {
            if (! a.hasProperty ("points") && ! a.hasProperty ("meters"))
                return refuse (TempoMap::Refusal { "Nothing to set: give 'points', 'meters' or both.",
                                                   "Give the list you want: points as [{\"beat\":0,\"bpm\":120}], meters as [{\"bar\":1,\"numerator\":4,\"denominator\":4}]; an omitted list is kept." }, error);
            if (a.hasProperty ("dry_run") && ! a["dry_run"].isBool())
                return refuse (TempoMap::Refusal { "'dry_run' must be true or false.", "Give true (check only) or false (apply), or leave it out." }, error);
            const bool dryRun = a.hasProperty ("dry_run") && (bool) a["dry_run"];

            // The lock is held across the read of the omitted lists and the change, so they are not stale when it lands.
            const juce::ScopedLock sl (session.lock);
            std::vector<TempoPoint> points = session.tempo.points;
            std::vector<MeterPoint> meters = session.tempo.meters;
            if (a.hasProperty ("points"))
            {
                if (! a["points"].isArray())
                    return refuse (TempoMap::Refusal { "'points' must be a list of {beat, bpm, ramp}.", "Give an array, e.g. [{\"beat\":0,\"bpm\":120}]." }, error);
                points.clear();
                int n = 0;
                for (const auto& item : *a["points"].getArray())
                {
                    TempoPoint p;
                    if (! item.isObject() || ! finiteNumber (item["beat"], p.beat) || ! finiteNumber (item["bpm"], p.bpm))
                        return refuse (TempoMap::Refusal { "Point " + std::to_string (n) + " needs a 'beat' and a 'bpm' that are numbers.",
                                                           "Give each point as {\"beat\":4,\"bpm\":140}; the beat is in quarter notes from the start." }, error);
                    if (item.hasProperty ("ramp"))
                    {
                        if (! item["ramp"].isBool())
                            return refuse (TempoMap::Refusal { "Point " + std::to_string (n) + " has a 'ramp' that is not true or false.", "Give \"ramp\":true or \"ramp\":false, or leave it out." }, error);
                        p.ramp = (bool) item["ramp"];
                    }
                    points.push_back (p);
                    ++n;
                }
            }
            if (a.hasProperty ("meters"))
            {
                if (! a["meters"].isArray())
                    return refuse (TempoMap::Refusal { "'meters' must be a list of {bar, numerator, denominator}.", "Give an array, e.g. [{\"bar\":1,\"numerator\":4,\"denominator\":4}]." }, error);
                meters.clear();
                int n = 0;
                for (const auto& item : *a["meters"].getArray())
                {
                    MeterPoint m;
                    if (! item.isObject() || ! wholeNumber (item["bar"], m.bar) || ! wholeNumber (item["numerator"], m.numerator)
                        || ! wholeNumber (item["denominator"], m.denominator))
                        return refuse (TempoMap::Refusal { "Meter " + std::to_string (n) + " needs 'bar', 'numerator' and 'denominator' as whole numbers.",
                                                           "Give each meter as {\"bar\":5,\"numerator\":3,\"denominator\":4}." }, error);
                    meters.push_back (m);
                    ++n;
                }
            }

            const auto before = tempoMapJson (session.tempo);
            TempoMap::Refusal refusal;
            bool changed = false;
            std::vector<Session::BeatMove> moves;
            if (! editor.setTempoMap (points, meters, refusal, dryRun, changed, &moves)) return refuse (refusal, error);
            juce::Array<juce::var> moveList;
            for (const auto& mv : moves)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("kind", mv.kind);
                if (mv.track >= 0) o->setProperty ("track", mv.track);
                o->setProperty (mv.kind == "marker" ? "marker" : "clip", mv.index);
                o->setProperty ("from_samples", juce::String (mv.from));
                o->setProperty ("to_samples", juce::String (mv.to));
                if (mv.fromLength != mv.toLength)
                {
                    o->setProperty ("from_length_samples", juce::String (mv.fromLength));
                    o->setProperty ("to_length_samples", juce::String (mv.toLength));
                }
                if (mv.playlist.isNotEmpty()) o->setProperty ("playlist", mv.playlist); // a clip on a playlist that does not play
                moveList.add (juce::var (o));
            }
            juce::var after;
            if (dryRun)
            {
                TempoMap probe = session.tempo;
                probe.points = points;
                probe.meters = meters;
                after = tempoMapJson (probe);
            }
            else
            {
                after = tempoMapJson (session.tempo);
            }
            return object ({ { "before", before }, { "after", after }, { "changed", changed }, { "applied", ! dryRun }, { "moves", juce::var (moveList) } });
        }
        if (name == "convert_time")
        {
            // Exactly one position; a beat only inside a bar. Every refusal says why and what would work, and nothing is changed.
            static constexpr const char* kKeys[] = { "bar", "beats", "ticks", "samples", "seconds" };
            int given = 0;
            const char* key = nullptr;
            for (auto* k : kKeys)
                if (a.hasProperty (k)) { ++given; key = k; }
            const bool hasBeat = a.hasProperty ("beat");
            if (hasBeat && ! a.hasProperty ("bar"))
                return refuse (TempoMap::Refusal { "'beat' is a place inside a bar, so it needs 'bar'.",
                                                   "Give {\"bar\":5,\"beat\":2} (both 1-based), or 'beats' for quarter notes from the start of the project." }, error);
            if (given != 1)
                return refuse (TempoMap::Refusal { "Give exactly one position: bar, beats, ticks, samples or seconds (got " + std::to_string (given) + ").",
                                                   "Give one, e.g. {\"bar\":5} or {\"seconds\":8}." }, error);

            const juce::ScopedLock sl (session.lock);
            const TempoMap& map = session.tempo;
            if (! (map.sampleRate > 0.0))
                return refuse (TempoMap::Refusal { "The session has no sample rate yet.", "Add an audio file or open a project first, so the rate is set." }, error);

            const std::string k = key;
            double value = 0.0;
            if (! finiteNumber (a[key], value))
                return refuse (TempoMap::Refusal { "'" + k + "' must be a finite number.", "Give a number, not text." }, error);

            double beats = 0.0;
            if (k == "bar")
            {
                if (value < 1.0 || value != std::floor (value) || value > 1.0e7)
                    return refuse (TempoMap::Refusal { "'bar' must be a whole bar number from 1 (got " + TempoMap::numText (value) + ").",
                                                       "Give a bar from 1 up; for a place inside the bar, add 'beat' (1-based)." }, error);
                const int bar = (int) value;
                const double start = map.beatOfBar (bar);
                double offset = 0.0;
                if (hasBeat)
                {
                    double beat = 0.0;
                    if (! finiteNumber (a["beat"], beat) || beat < 1.0)
                        return refuse (TempoMap::Refusal { "'beat' must be a number from 1 (the first beat of the bar).", "Give a beat from 1, e.g. {\"bar\":5,\"beat\":2.5}." }, error);
                    const double length = map.beatsPerBarAt (start);
                    offset = beat - 1.0;
                    if (offset >= length - TempoMap::kGridEps)
                        return refuse (TempoMap::Refusal { "beat " + TempoMap::numText (beat) + " is past the end of bar " + std::to_string (bar) + ", which has "
                                                               + TempoMap::numText (length) + " beats.",
                                                           "Give a beat from 1 up to, not including, " + TempoMap::numText (length + 1) + "; a later beat is in the next bar." }, error);
                }
                beats = start + offset;
            }
            else if (value < 0.0)
            {
                return refuse (TempoMap::Refusal { "'" + k + "' is negative (" + TempoMap::numText (value) + "); a position is 0 or later.",
                                                   "Give 0 or a positive value." }, error);
            }
            else if (k == "beats")
                beats = value;
            else if (k == "ticks")
                beats = value / (double) kTicksPerBeat;
            else if (k == "samples")
                beats = map.samplesToBeats (value);
            else
                beats = map.samplesToBeats (value * map.sampleRate);

            if (beats > TempoMap::kMaxBeat)
                return refuse (TempoMap::Refusal { "The position is past beat 10000000 (" + TempoMap::numText (beats) + "), the longest the map holds.",
                                                   "Give a position before that." }, error);

            const double sample = map.beatsToSamples (beats);
            const auto bb = map.barBeatAt (sample);
            return object ({ { "bar", bb.bar }, { "beat", bb.beat + bb.fraction }, { "beats", beats },
                             { "ticks", (juce::int64) beatsToTicks (beats) }, { "samples", (juce::int64) std::llround (sample) },
                             { "seconds", sample / map.sampleRate } });
        }
        if (name == "set_layering")
        {
            // layered mode and the crossfade length: each is one undo step (a structural change; they are not grouped in a Gesture)
            if (! a.hasProperty ("layered") && ! a.hasProperty ("crossfade_ms"))
            { error = "Give 'layered' (true or false) and/or 'crossfade_ms' (0 to 2000)."; return {}; }
            bool layeredOn = false;
            if (a.hasProperty ("layered"))
            {
                if (! a["layered"].isBool()) { error = "'layered' must be true or false."; return {}; }
                layeredOn = (bool) a["layered"];
            }
            int crossfade = 0;
            if (a.hasProperty ("crossfade_ms") && (! wholeNumber (a["crossfade_ms"], crossfade) || crossfade < 0 || crossfade > 2000))
            { error = "'crossfade_ms' must be a whole number of milliseconds, 0 to 2000."; return {}; }
            if (a.hasProperty ("layered") && ! editor.setLayered (layeredOn)) return {};
            if (a.hasProperty ("crossfade_ms") && ! editor.setCrossfadeMs (crossfade, error)) return {};
            return session.describe();
        }
        if (name == "set_time_signature")
        {
            int num = 0, den = 0;
            if (! a.hasProperty ("numerator") || ! wholeNumber (a["numerator"], num) || num < 1 || num > 32)
            { error = "'numerator' must be a whole number from 1 to 32 (beats per bar)."; return {}; }
            if (! a.hasProperty ("denominator") || ! wholeNumber (a["denominator"], den)
                || (den != 1 && den != 2 && den != 4 && den != 8 && den != 16 && den != 32))
            { error = "'denominator' must be 1, 2, 4, 8, 16 or 32."; return {}; }
            editor.setSignature (num, den);
            return session.describe();
        }
        if (name == "add_marker")
        {
            const auto at = position (a, "at", error);
            if (! at) return {};
            const auto label = a.hasProperty ("name") ? a["name"].toString().trim() : juce::String();
            if (a.hasProperty ("lock") && (! a["lock"].isString() || (a["lock"].toString() != "beats" && a["lock"].toString() != "samples")))
            { error = "'lock' must be 'beats' or 'samples'."; return {}; }
            const bool beatLocked = a.hasProperty ("lock") && a["lock"].toString() == "beats";
            const int index = editor.addMarker (label.isEmpty() ? juce::String ("Marker") : label, *at, beatLocked);
            auto d = session.describe();
            d.getDynamicObject()->setProperty ("added_index", index);
            return d;
        }
        if (name == "set_marker")
        {
            int marker = indexArg (a, "marker", error);
            if (marker < 0) return {};
            const bool moves = a.hasProperty ("at_seconds") || a.hasProperty ("at_beats"), renames = a.hasProperty ("name"), locks = a.hasProperty ("lock");
            if (! moves && ! renames && ! locks) { error = "Give at least one of 'at_seconds', 'at_beats', 'name' or 'lock'."; return {}; }
            // everything is checked before anything changes
            std::optional<juce::int64> at;
            if (moves)
            {
                at = position (a, "at", error);
                if (! at) return {};
            }
            if (renames && (! a["name"].isString() || a["name"].toString().trim().isEmpty())) { error = "'name' must be text that is not empty."; return {}; }
            if (locks && ! lockArg (a["lock"], error)) return {};
            {
                const juce::ScopedLock sl (session.lock);
                if (marker >= (int) session.markers.size()) { error = "No marker " + juce::String (marker) + " (there are " + juce::String ((int) session.markers.size()) + ")."; return {}; }
            }
            {
                Gesture g (editor, "Edit marker");
                if (renames && ! editor.renameMarker (marker, a["name"].toString(), error)) return {};
                // the lock first: an unlocked marker then lands on the sample asked for, not on the nearest tick
                if (locks && ! editor.setMarkerLock (marker, a["lock"].toString() == "beats", error, &marker)) return {};
                if (at && ! editor.moveMarker (marker, *at, error, &marker)) return {};
            }
            const juce::ScopedLock sl (session.lock);
            const auto& m = session.markers[(size_t) marker];
            return object ({ { "marker", marker }, { "name", m.name }, { "at", placeAt (session.tempo, m.start) }, { "lock", m.beatLocked ? "beats" : "samples" } });
        }
        if (name == "remove_marker")
        {
            const int marker = indexArg (a, "marker", error);
            if (marker < 0) return {};
            return editor.removeMarker (marker, error) ? session.describe() : juce::var();
        }
        if (name == "set_grid")
        {
            for (const char* k : { "snap", "metronome" })
                if (a.hasProperty (k) && ! a[k].isBool()) { error = "'" + juce::String (k) + "' must be true or false."; return {}; }
            std::optional<Grid> grid;
            if (a.hasProperty ("grid"))
            {
                for (const Grid g : kGrids)
                    if (a["grid"].isString() && a["grid"].toString().trim().equalsIgnoreCase (gridName (g))) grid = g;
                if (! grid) { error = "'grid' must be one of:"; for (const Grid g : kGrids) error << " \"" << gridName (g) << "\""; return {}; }
            }
            if (! grid && ! a.hasProperty ("snap") && ! a.hasProperty ("metronome")) { error = "Give 'grid', 'snap' or 'metronome'."; return {}; }
            if (grid) editor.setGrid (*grid);
            if (a.hasProperty ("snap")) editor.setSnap ((bool) a["snap"]);
            if (a.hasProperty ("metronome")) editor.setMetronome ((bool) a["metronome"]);
            const juce::ScopedLock sl (session.lock);
            return object ({ { "grid", gridName (session.grid) }, { "snap", session.snapOn }, { "metronome", session.metronomeOn } });
        }
        if (name == "get_monitor_chain")
            return monitorChain (error);
        if (name == "set_loop")
        {
            const auto start = position (a, "start", error);
            if (! start) return {};
            const auto end = position (a, "end", error);
            if (! end) return {};
            if (*end <= *start) { error = "The loop end must be after its start."; return {}; }
            if (a.hasProperty ("on") && ! a["on"].isBool()) { error = "'on' must be true or false."; return {}; }
            editor.setLoop (*start, *end, a.hasProperty ("on") ? (bool) a["on"] : true);
            return session.describe();
        }
        if (name == "set_punch")
        {
            // every argument is checked before the punch is touched: Editor::setPunch refuses with the reason and changes nothing
            if (a.hasProperty ("on") && ! a["on"].isBool()) { error = "'on' must be true or false."; return {}; }
            const auto start = position (a, "start", error);
            if (! start) return {};
            const auto end = position (a, "end", error);
            if (! end) return {};
            if (*end <= *start) { error = "The punch end must be after its start."; return {}; }
            juce::String punchError;
            if (! editor.setPunch (a.hasProperty ("on") ? (bool) a["on"] : true, *start, *end, punchError)) { error = punchError; return {}; }
            return session.describe();
        }
        if (name == "set_master")
        {
            if (! a.hasProperty ("master_db")) { error = "Give 'master_db' (-100 to +12)."; return {}; }
            double db = 0.0;
            if (! finiteNumber (a["master_db"], db)) { error = "'master_db' must be a number (-100 to +12 dB)."; return {}; }
            if (! (db >= -100.0 && db <= 12.0)) { error = "'master_db' must be -100 to +12 dB (got " + juce::String (db) + ")."; return {}; }
            editor.setMasterDb ((float) db);
            return session.describe();
        }
        if (name == "undo" || name == "redo")
        {
            // the same history as the window's Undo and Redo (Editor): the answer names the edit, and both flags say what is left
            const bool undoing = name == "undo";
            const auto label = undoing ? editor.undoLabel() : editor.redoLabel();
            if (undoing ? ! editor.canUndo() : ! editor.canRedo())
            {
                error = undoing ? "Nothing to undo: no edit is in the history."
                                : "Nothing to redo: no edit has been undone.";
                return {};
            }
            if (! (undoing ? editor.undo() : editor.redo()))
            {
                error = "The edit cannot be " + juce::String (undoing ? "undone" : "redone") + ": the number of tracks changed since it was made.";
                return {};
            }
            auto d = session.describe();
            d.getDynamicObject()->setProperty (undoing ? "undone" : "redone", label);
            d.getDynamicObject()->setProperty ("can_undo", editor.canUndo());
            d.getDynamicObject()->setProperty ("can_redo", editor.canRedo());
            return d;
        }

        if (name == "get_engine_stats")
        {
            // every argument is checked before anything runs: a refusal measures nothing and changes nothing
            double seconds = 10.0, fromSeconds = 0.0;
            int blockFrames = 512;
            if (a.hasProperty ("seconds") && (! finiteNumber (a["seconds"], seconds) || seconds <= 0.0 || seconds > 60.0))
                return refuse (TempoMap::Refusal { "'seconds' must be a number above 0 and at most 60.", "Give e.g. {\"seconds\":10}, or leave it out for 10 s." }, error);
            if (a.hasProperty ("from_seconds") && (! finiteNumber (a["from_seconds"], fromSeconds) || fromSeconds < 0.0))
                return refuse (TempoMap::Refusal { "'from_seconds' must be a number, 0 or later.", "Give where the measure starts in seconds, e.g. {\"from_seconds\":0}, or leave it out." }, error);
            if (a.hasProperty ("block_frames") && (! wholeNumber (a["block_frames"], blockFrames) || blockFrames < 16 || blockFrames > 8192))
                return refuse (TempoMap::Refusal { "'block_frames' must be a whole number from 16 to 8192.", "Give e.g. {\"block_frames\":512}, or leave it out for 512." }, error);

            if (a.hasProperty ("parallel") && ! a["parallel"].isBool())
                return refuse (TempoMap::Refusal { "'parallel' must be true or false.", "Give e.g. {\"parallel\":true}, or leave it out for the setting." }, error);
            // the setting is changed for this measure only and put back after it; a render holds the engine, so none is changed then
            const bool previousParallel = session.parallelTracks();
            const bool wantParallel = a.hasProperty ("parallel") ? (bool) a["parallel"] : previousParallel;
            if (session.renderRunning())
                return refuse (TempoMap::Refusal { "A render is running, and it holds the engine.", "Wait for the render to finish, or cancel it, then measure." }, error);
            if (wantParallel != previousParallel)
                session.setParallelTracks (wantParallel);
            TempoMap::Refusal refusal;
            const bool measureOk = session.measureEngine (fromSeconds, seconds, blockFrames, refusal);
            const int workersUsed = session.trackWorkers();
            if (wantParallel != previousParallel)
                session.setParallelTracks (previousParallel);
            if (! measureOk)
                return refuse (refusal, error);

            std::vector<Session::EngineNodeReport> nodes;
            juce::int64 blocks = 0, overBudget = 0;
            double loadSum = 0.0, loadPeak = 0.0, rate = 0.0;
            bool projectOpen = false;
            juce::String openProject;
            {
                const juce::ScopedLock sl (session.lock);
                nodes = session.engineNodesLocked();
                blocks = session.engineStats.whole.blocks;
                loadSum = session.engineStats.whole.loadSum;
                loadPeak = session.engineStats.whole.loadPeak;
                overBudget = session.engineStats.overBudget;
                rate = session.sampleRate;
                openProject = session.projectFile.getFullPathName();
            }
            const double averagePercent = blocks > 0 ? 100.0 * loadSum / (double) blocks : 0.0;
            const double peakPercent = 100.0 * loadPeak;
            const auto measuredJson = object ({ { "blocks", blocks }, { "block_frames", blockFrames }, { "sample_rate", rate },
                                            { "load_percent_average", averagePercent }, { "load_percent_peak", peakPercent },
                                            { "over_budget_blocks", overBudget }, { "parallel", wantParallel },
                                            { "workers", wantParallel ? workersUsed : 0 } });
            juce::Array<juce::var> nodeList;
            for (const auto& node : nodes)
                nodeList.add (engineNodeJson (node));

            // the window's own report: read, not waited for; a missing or corrupt one is a note
            juce::var windowJson;
            juce::StringArray advice = engineAdvice (nodes, peakPercent, overBudget, blocks, blockFrames);
            if (windowReport == juce::File())
            {
                windowJson = object ({ { "note", "This server has no window report path, so the window's own figures are not read." } });
                advice.add ("No window report yet: play or record in the Olympus window, and its load, overruns and ring fill are written beside its log.");
            }
            else
            {
                gui::EngineReport win;
                juce::String note;
                if (gui::readEngineReport (windowReport, win, note))
                {
                    const auto now = juce::Time::currentTimeMillis();
                    windowJson = gui::engineReportToVar (win);   // a var owns its object: the pointer is taken from it, not from a temporary
                    auto* o = windowJson.getDynamicObject();
                    o->setProperty ("path", windowReport.getFullPathName());
                    o->setProperty ("age_seconds", (double) (now - win.writtenAt) / 1000.0);
                    o->setProperty ("project_is_open_here", win.project.isNotEmpty() && juce::File (win.project) == juce::File (openProject));
                    // only this project's report is compared: another project's (or an unsaved session's) figures say nothing about this one
                    if (o->getProperty ("project_is_open_here"))
                        advice.add ("The window's last report (" + juce::String ((now - win.writtenAt) / 1000) + " s old) gives load "
                                    + juce::String (win.loadPercentAverage, 1) + "% average and " + juce::String (win.loadPercentPeak, 1) + "% peak, "
                                    + juce::String (win.overruns) + " overruns, " + juce::String (win.droppedSamples) + " dropped samples and a ring fill of "
                                    + juce::String (win.ringFillPercent, 1) + "%: those are the device's own counts, so trust them over this offline measure.");
                    else if (win.project.isEmpty())
                        advice.add ("The window's last report is for an unsaved session, not this project, so it is not compared with this measure.");
                    else
                        advice.add ("The window's last report is for another project (" + win.project + "), not this one, so it is not compared with this measure.");
                }
                else
                {
                    windowJson = object ({ { "path", windowReport.getFullPathName() }, { "note", note } });
                    advice.add ("No window report yet: play or record in the Olympus window, and its load, overruns and ring fill are written beside its log.");
                }
            }
            juce::Array<juce::var> adviceList;
            for (const auto& line : advice)
                adviceList.add (line);
            return object ({ { "measured", measuredJson }, { "nodes", nodeList },
                             { "slowest", nodes.empty() ? juce::var() : engineNodeJson (nodes.front()) },
                             { "advice", adviceList }, { "window", windowJson } });
        }
        if (listen::Tools::handles (name))
            return listen::Tools (session, editor, snapshotStore).call (name, a, error);
        if (name == "analyze_audio")
        {
            const bool hasFile = a.hasProperty ("file") && ! a["file"].isVoid();
            if (hasFile && (! a["file"].isString() || a["file"].toString().trim().isEmpty()))
            {
                error = "Give a valid 'file' path (or omit 'file').";
                return {};
            }
            const bool hasTrack = a.hasProperty ("track") && ! a["track"].isVoid();
            if (hasTrack && a["track"].isString() && a["track"].toString().trim().isEmpty())
            {
                error = "Give 'track' (a track number from 0, or a track name), or omit 'track' to analyze the whole mix.";
                return {};
            }
            if (hasFile && hasTrack)
            {
                error = "Give either 'file' or 'track', not both.";
                return {};
            }

            juce::String target = "modern_pop";
            if (a.hasProperty ("target") && ! a["target"].isVoid())
            {
                const auto t = a["target"].toString().trim();
                if (t.isNotEmpty())
                {
                    const auto lower = t.toLowerCase();
                    if (lower != "modern_pop" && lower != "pop" && lower != "streaming"
                        && lower != "electronic" && lower != "rock" && lower != "acoustic" && lower != "flat")
                    {
                        error = "Unknown 'target' curve '" + t + "'. Use: modern_pop, electronic, rock, acoustic, or flat.";
                        return {};
                    }
                    target = lower;
                }
            }

            double targetLufs = -14.0;
            if (a.hasProperty ("target_lufs") && ! a["target_lufs"].isVoid())
            {
                if (! (a["target_lufs"].isDouble() || a["target_lufs"].isInt() || a["target_lufs"].isInt64()))
                {
                    error = "'target_lufs' must be a number in [-60.0, 0.0].";
                    return {};
                }
                const double v = (double) a["target_lufs"];
                if (! std::isfinite (v) || v < -60.0 || v > 0.0)
                {
                    error = "'target_lufs' must be between -60.0 and 0.0.";
                    return {};
                }
                targetLufs = v;
            }

            if (hasFile)
            {
                juce::AudioBuffer<float> buf;
                double rate = 0.0;
                if (! listen::readSoundFile (resolvePath (a["file"].toString()), buf, rate, error))
                    return {};
                return listen::shortNumbers (analyze::analyzeBuffer (buf, rate, target, targetLufs).toVar());
            }

            struct TempDirGuard
            {
                juce::File dir;
                ~TempDirGuard() { dir.deleteRecursively(); }
            };
            const TempDirGuard tempGuard {
                juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile ("olympus-analyze-" + juce::Uuid().toString())
            };

            if (hasTrack)
            {
                const int trackIdx = session.findTrack (a["track"], error);
                if (trackIdx < 0)
                    return {};
                juce::String trackName;
                {
                    const juce::ScopedLock sl (session.lock);
                    if (trackIdx < (int) session.tracks.size())
                        trackName = session.tracks[(size_t) trackIdx]->name;
                }

                RenderOptions opts;
                opts.folder = tempGuard.dir;
                opts.writeStems = true;
                opts.writeMix = false;
                opts.bits = 32;
                RenderResult res;
                if (! session.renderStems (opts, res, error))
                    return {};

                const juce::String prefix = juce::String (trackIdx + 1).paddedLeft ('0', 2) + "-";
                juce::File stemFile;
                for (const auto& s : res.stems)
                {
                    const juce::File f (s.file);
                    if (f.getFileName().startsWith (prefix))
                    {
                        stemFile = f;
                        break;
                    }
                }
                if (! stemFile.existsAsFile())
                {
                    error = "Track '" + trackName + "' is muted or not soloed, so it produces no audio.";
                    return {};
                }

                juce::AudioBuffer<float> buf;
                double rate = 0.0;
                if (! listen::readSoundFile (stemFile, buf, rate, error))
                    return {};
                return listen::shortNumbers (analyze::analyzeBuffer (buf, rate > 0.0 ? rate : session.sampleRate, target, targetLufs).toVar());
            }

            RenderOptions opts;
            opts.folder = tempGuard.dir;
            opts.writeStems = true;
            opts.writeMix = true;
            opts.bits = 32;
            RenderResult res;
            if (! session.renderStems (opts, res, error))
                return {};

            analyze::AnalysisResult mixAnalysis;
            double effectiveRate = 0.0;
            {
                juce::AudioBuffer<float> mixBuf;
                double mixRate = 0.0;
                if (! listen::readSoundFile (juce::File (res.mixFile), mixBuf, mixRate, error))
                    return {};
                effectiveRate = mixRate > 0.0 ? mixRate : session.sampleRate;
                mixAnalysis = analyze::analyzeBuffer (mixBuf, effectiveRate, target, targetLufs);
            }

            std::vector<analyze::TrackSummary> trackSummaries;
            std::vector<std::array<double, pdsp::bands::kCount>> trackBands;
            trackSummaries.reserve (res.stems.size());
            trackBands.reserve (res.stems.size());
            double loudestBandDb = -120.0;
            {
                juce::AudioBuffer<float> sb;
                for (const auto& s : res.stems)
                {
                    double sRate = 0.0;
                    if (! listen::readSoundFile (juce::File (s.file), sb, sRate, error))
                        return {};
                    analyze::TrackSummary summary;
                    std::array<double, pdsp::bands::kCount> bands {};
                    analyze::analyzeTrackForMasking (s.track, sb, effectiveRate, summary, bands, loudestBandDb);
                    trackSummaries.push_back (std::move (summary));
                    trackBands.push_back (bands);
                }
            }
            const auto masking = analyze::buildMaskingResult (std::move (trackSummaries), trackBands, loudestBandDb);
            const auto maskingVar = masking.toVar();
            const auto trackList = maskingVar["tracks"];
            maskingVar.getDynamicObject()->removeProperty ("tracks");   // said once, beside it
            return listen::shortNumbers (object ({ { "mix", mixAnalysis.toVar() },
                                                   { "tracks", trackList },
                                                   { "masking", maskingVar } }));
        }

        if (name == "render_stems")
        {
            if (! a.hasProperty ("folder") || ! a["folder"].isString() || a["folder"].toString().trim().isEmpty())
            { error = "Give 'folder': a non-empty folder path."; return {}; }
            RenderOptions o;
            o.folder = resolvePath (a["folder"].toString().trim());
            if (a.hasProperty ("tail_seconds"))
            {
                double tail = 0.0;
                if (! finiteNumber (a["tail_seconds"], tail) || tail < 0.0 || tail > limits::kTailSeconds)
                { error = "'tail_seconds' must be a number from 0 to 60."; return {}; }
                o.tailSeconds = tail;
            }
            if (a.hasProperty ("mix"))
            {
                if (! a["mix"].isBool()) { error = "'mix' must be true or false."; return {}; }
                o.writeMix = (bool) a["mix"];
            }
            if (a.hasProperty ("bits"))
            {
                int bits = 0;
                if (! wholeNumber (a["bits"], bits) || (bits != 16 && bits != 24 && bits != 32))
                { error = "'bits' must be 16, 24 or 32."; return {}; }
                o.bits = bits;
            }
            RenderResult r;
            if (! session.renderStems (o, r, error)) return {};
            juce::Array<juce::var> stems;
            for (auto& s : r.stems) stems.add (object ({ { "track", s.track }, { "file", s.file }, { "peak_db", s.peakDb } }));
            return object ({ { "stems", stems }, { "mix", r.mixFile }, { "mix_peak_db", r.mixPeakDb }, { "seconds", r.seconds } });
        }

        if (name == "save_snapshot" || name == "list_snapshots" || name == "restore_snapshot" || name == "delete_snapshot")
        {
            const auto fail = [&error] (const juce::String& why, const juce::String& fix)
            {
                error = why + " " + fix;
                return object ({ { "why", why }, { "fix", fix } });
            };
            const auto summaryJson = [] (const juce::XmlElement& xml) { return snapshots::summaryOf (xml); };
            snapshotStore.syncFromDisk (session.projectFile);
            if (name == "list_snapshots")
            {
                const auto now = editor.captureSnapshot();
                juce::Array<juce::var> items;
                for (const auto& sn : snapshotStore.all())
                {
                    auto d = summaryJson (*sn.xml);
                    d.getDynamicObject()->setProperty ("name", sn.name);
                    d.getDynamicObject()->setProperty ("note", sn.note);
                    d.getDynamicObject()->setProperty ("created", sn.created);
                    d.getDynamicObject()->setProperty ("project", sn.project.getFullPathName());
                    d.getDynamicObject()->setProperty ("bytes", sn.bytes);
                    d.getDynamicObject()->setProperty ("on_disk", sn.onDisk);
                    d.getDynamicObject()->setProperty ("identical_to_now", now != nullptr && sn.project == session.projectFile && now->isEquivalentTo (sn.xml.get(), true));
                    items.add (d);
                }
                return object ({ { "snapshots", items }, { "count", snapshotStore.size() }, { "max", snapshots::kMaxSnapshots }, { "not_shown", snapshotStore.numNotShown() } });
            }
            if (! a["name"].isString() || a["name"].toString().trim().isEmpty() || a["name"].toString().trim().length() > snapshots::kMaxNameChars)
                return fail ("'name' must be text of 1 to " + juce::String (snapshots::kMaxNameChars) + " characters.", "Give e.g. {\"name\":\"before the mix\"}.");
            const auto snapName = a["name"].toString().trim();
            const int at = snapshotStore.find (snapName);
            if (name == "save_snapshot")
            {
                bool replace = false;
                if (a.hasProperty ("replace") && ! a["replace"].isVoid())
                {
                    if (! a["replace"].isBool()) return fail ("'replace' must be true or false.", "Give {\"replace\":true}, or leave it out.");
                    replace = (bool) a["replace"];
                }
                juce::String note;
                if (a.hasProperty ("note") && ! a["note"].isVoid())
                {
                    if (! a["note"].isString() || a["note"].toString().length() > snapshots::kMaxNoteChars)
                        return fail ("'note' must be text of at most " + juce::String (snapshots::kMaxNoteChars) + " characters.", "Shorten it, or leave it out.");
                    note = a["note"].toString();
                }
                bool toDisk = at >= 0 && snapshotStore.all()[(std::size_t) at].onDisk;
                if (a.hasProperty ("to_disk") && ! a["to_disk"].isVoid())
                {
                    if (! a["to_disk"].isBool()) return fail ("'to_disk' must be true or false.", "Give {\"to_disk\":true}, or leave it out.");
                    toDisk = (bool) a["to_disk"];
                }
                if (toDisk && session.projectFile == juce::File())
                    return fail ("A snapshot can be written to disk only beside a saved project, and this project has no file yet.", "Run save_project first, or leave 'to_disk' out to keep it in memory.");
                if (at >= 0 && ! replace)
                    return fail ("A snapshot called '" + snapshotStore.all()[(std::size_t) at].name + "' exists.", "Give {\"replace\":true} to replace it, or another name.");
                if (at < 0 && snapshotStore.size() >= snapshots::kMaxSnapshots)
                    return fail ("The server keeps at most " + juce::String (snapshots::kMaxSnapshots) + " snapshots and all are used (" + snapshotStore.names() + ").",
                                 "Delete one with delete_snapshot, or replace one with {\"replace\":true}.");
                snapshots::Snapshot sn;
                sn.name = snapName;
                sn.note = note;
                sn.created = juce::Time::getCurrentTime().toISO8601 (true);
                sn.project = session.projectFile;
                sn.xml = editor.captureSnapshot();
                if (sn.xml == nullptr) return fail ("The project could not be captured.", "Try again.");
                sn.bytes = (int) sn.xml->toString().getNumBytesAsUTF8();
                sn.onDisk = toDisk;
                if (toDisk && ! snapshots::Store::writeFile (sn, session.projectFile, error)) return {};
                // the file goes only when it is this project's: after a Save As the other project keeps its own snapshot
                if (! toDisk && at >= 0 && snapshotStore.all()[(std::size_t) at].onDisk && snapshotStore.all()[(std::size_t) at].project == session.projectFile
                    && ! snapshots::Store::deleteFileOf (session.projectFile, snapName, error))
                    return fail (error, "Check that its folder can be written, or save it with {\"to_disk\":true}.");
                auto d = summaryJson (*sn.xml);
                d.getDynamicObject()->setProperty ("on_disk", toDisk);
                d.getDynamicObject()->setProperty ("saved", snapName);
                d.getDynamicObject()->setProperty ("replaced", at >= 0);
                d.getDynamicObject()->setProperty ("bytes", sn.bytes);
                d.getDynamicObject()->setProperty ("project", sn.project.getFullPathName());
                snapshotStore.put (std::move (sn));
                d.getDynamicObject()->setProperty ("count", snapshotStore.size());
                return d;
            }
            if (at < 0)
                return fail ("No snapshot called '" + snapName + "' (" + snapshotStore.names() + ").", "Use a name from list_snapshots.");
            if (name == "delete_snapshot")
            {
                const auto removed = snapshotStore.all()[(std::size_t) at].name;
                if (snapshotStore.all()[(std::size_t) at].onDisk
                    && ! snapshots::Store::deleteFileOf (snapshotStore.all()[(std::size_t) at].project, removed, error))   // beside the project it was taken in
                    return fail (error, "Check that its folder can be written, and delete it again.");
                snapshotStore.remove (at);
                return object ({ { "deleted", removed }, { "count", snapshotStore.size() } });
            }
            // restore_snapshot
            bool dryRun = false;
            if (a.hasProperty ("dry_run") && ! a["dry_run"].isVoid())
            {
                if (! a["dry_run"].isBool()) return fail ("'dry_run' must be true or false.", "Give {\"dry_run\":true}, or leave it out.");
                dryRun = (bool) a["dry_run"];
            }
            const auto sn = snapshotStore.all()[(std::size_t) at];   // a copy: the store is not touched while it restores
            if (sn.project != session.projectFile)
                return fail ("The snapshot '" + sn.name + "' was taken in " + (sn.project == juce::File() ? juce::String ("a project that was not saved yet") : sn.project.getFullPathName())
                                 + ", and the project now is " + (session.projectFile == juce::File() ? juce::String ("not saved") : session.projectFile.getFullPathName()) + ": its audio paths would point to the wrong folder.",
                             "Save the project to the path the snapshot was taken in (save_project) and restore again, or take a new snapshot here.");
            const auto now = editor.captureSnapshot();
            const bool identical = now != nullptr && now->isEquivalentTo (sn.xml.get(), true);
            if (dryRun)
                return object ({ { "dry_run", true }, { "restored", false }, { "would_change", ! identical }, { "snapshot", summaryJson (*sn.xml) }, { "now", now != nullptr ? summaryJson (*now) : juce::var() } });
            if (! editor.restoreSnapshot (*sn.xml, "Restore snapshot '" + sn.name + "'", error))
                return {};
            auto d = session.describe();
            d.getDynamicObject()->setProperty ("restored", sn.name);
            d.getDynamicObject()->setProperty ("can_undo", editor.canUndo());
            return d;
        }

        if (name == "get_journal" || name == "set_journal_file" || name == "replay_journal")
        {
            const auto fail = [&error] (const juce::String& why, const juce::String& fix)
            {
                error = why + " " + fix;
                return object ({ { "why", why }, { "fix", fix } });
            };
            if (name == "set_journal_file")
            {
                if (! a.hasProperty ("path") || a["path"].isVoid() || (a["path"].isString() && a["path"].toString().trim().isEmpty()))
                {
                    journalFile = juce::File();
                    return object ({ { "journal_file", "" } });
                }
                if (! a["path"].isString() || ! a["path"].toString().trim().endsWithIgnoreCase (".jsonl"))
                    return fail ("'path' must be a file name ending in .jsonl.", "Give e.g. {\"path\":\"/music/song.journal.jsonl\"}, or leave it out to stop.");
                const auto f = resolvePath (a["path"].toString().trim());
                if (! f.getParentDirectory().createDirectory().wasOk())
                    return fail ("Cannot make the folder " + f.getParentDirectory().getFullPathName() + ".", "Give a path in a folder that can be written.");
                journalFile = f;
                return object ({ { "journal_file", f.getFullPathName() } });
            }
            if (name == "get_journal")
            {
                int limit = 100;
                if (a.hasProperty ("limit") && (! wholeNumber (a["limit"], limit) || limit < 1 || limit > 1000))
                    return fail ("'limit' must be a whole number from 1 to 1000.", "Give e.g. {\"limit\":100}, or leave it out.");
                bool sinceSave = false;
                if (a.hasProperty ("since_last_save") && ! a["since_last_save"].isVoid())
                {
                    if (! a["since_last_save"].isBool()) return fail ("'since_last_save' must be true or false.", "Give {\"since_last_save\":true}, or leave it out.");
                    sinceSave = (bool) a["since_last_save"];
                }
                const auto from = sinceSave ? afterLastMarker (journal) : 0;
                const int total = (int) journal.size() - from;
                const int first = from + juce::jmax (0, total - limit);
                juce::Array<juce::var> items;
                for (int i = first; i < (int) journal.size(); ++i) items.add (journal[(size_t) i]);
                return object ({ { "entries", items }, { "count", items.size() }, { "total", total }, { "truncated_at_the_start", journalTruncated && ! sinceSave },
                                 { "journal_file", journalFile.getFullPathName() } });
            }
            // replay_journal
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return object ({ { "why", error }, { "fix", "Give {\"dry_run\":true}, or leave it out." } });
            std::vector<juce::var> entries;
            if (a.hasProperty ("path") && ! a["path"].isVoid())
            {
                if (! a["path"].isString() || a["path"].toString().trim().isEmpty())
                    return fail ("'path' must be the path of a journal file.", "Give the .jsonl file set with set_journal_file, or leave 'path' out.");
                const auto f = resolvePath (a["path"].toString().trim());
                if (! f.existsAsFile()) return fail ("There is no journal file " + f.getFullPathName() + ".", "Give the .jsonl file set with set_journal_file.");
                for (const auto& line : juce::StringArray::fromLines (f.loadFileAsString()))
                {
                    juce::var v;
                    if (line.trim().isNotEmpty() && juce::JSON::parse (line, v).wasOk() && v.isObject()) entries.push_back (v);
                }
            }
            else
                entries = journal;
            const int from = afterLastMarker (entries);
            std::vector<juce::var> toRun;
            juce::Array<juce::var> skipped;
            for (int i = from; i < (int) entries.size(); ++i)
            {
                const auto& e = entries[(size_t) i];
                if (! (bool) e["ok"]) continue;     // a refused call changed nothing
                const auto t = e["tool"].toString();
                if ((t != "batch" && ! batchable (t, e["arguments"])) || t.endsWith ("_journal") || t == "set_journal_file")
                    skipped.add (object ({ { "seq", e["seq"] }, { "tool", t }, { "why", "it writes files, opens or saves a project, or is a journal tool" } }));
                else
                    toRun.push_back (e);
            }
            bool changed = false;
            juce::String batchError;
            int ran = 0;
            const bool ok = editor.runBatch ("Replay journal (" + juce::String ((int) toRun.size()) + " calls)", [&] (juce::String& err)
            {
                for (const auto& e : toRun)
                {
                    juce::String e2;
                    const auto args = e["arguments"].getDynamicObject() != nullptr ? e["arguments"] : object ({});
                    call (e["tool"].toString(), args, e2);
                    if (e2.isNotEmpty())
                    {
                        err = "Entry " + e["seq"].toString() + " (" + e["tool"].toString() + ") was refused when replayed: " + e2;
                        return false;
                    }
                    ++ran;
                }
                return true;
            }, dryRun, changed, batchError);
            if (! ok)
                return fail (batchError + " Nothing was changed.", "Open the project the journal was recorded from (open_project) and replay again; the journal assumes the state of its last save.");
            return object ({ { "replayed", ran }, { "skipped", skipped }, { "dry_run", dryRun }, { "changed", changed }, { "applied", ! dryRun && changed } });
        }

        if (name == "batch")
        {
            const auto fail = [&error] (const juce::String& why, const juce::String& fix)
            {
                error = why + " " + fix;
                return object ({ { "why", why }, { "fix", fix } });
            };
            if (! a["calls"].isArray() || a["calls"].getArray()->isEmpty())
                return fail ("'calls' must be a list of {tool, arguments} with at least one call.", "Give e.g. {\"calls\":[{\"tool\":\"set_master\",\"arguments\":{\"master_db\":-3}}]}.");
            const auto callList = a["calls"];   // kept: getArray() points into it
            const auto& calls = *callList.getArray();
            if (calls.size() > limits::kBatchCalls)
                return fail ("A batch holds at most " + juce::String (limits::kBatchCalls) + " calls (got " + juce::String (calls.size()) + ").",
                             "Split it into batches of " + juce::String (limits::kBatchCalls) + " or fewer; each is one undo step.");
            bool dryRun = false;
            if (a.hasProperty ("dry_run") && ! a["dry_run"].isVoid())
            {
                if (! a["dry_run"].isBool()) return fail ("'dry_run' must be true or false.", "Give {\"dry_run\":true}, or leave it out.");
                dryRun = (bool) a["dry_run"];
            }
            auto label = "Batch of " + juce::String (calls.size()) + " call" + (calls.size() == 1 ? "" : "s");
            if (a.hasProperty ("label") && ! a["label"].isVoid())
            {
                const auto given = a["label"].isString() ? a["label"].toString().trim() : juce::String();
                if (given.isEmpty() || given.length() > 60) return fail ("'label' must be text of 1 to 60 characters.", "Give a short name for the undo step, or leave it out.");
                label = given;
            }
            // Every call is checked before the first one runs, so a refusal here has changed nothing.
            const auto toolList = tools();   // kept: getArray() points into it
            for (int i = 0; i < calls.size(); ++i)
            {
                const auto& c = calls.getReference (i);
                const auto where = "Call " + juce::String (i) + " ";
                if (! c.isObject() || ! c["tool"].isString())
                    return fail (where + "has no 'tool'.", "Each call is {\"tool\":\"<name>\",\"arguments\":{...}}.");
                const auto toolName = c["tool"].toString();
                bool known = false;
                if (const auto* list = toolList.getArray())
                    for (const auto& t : *list)
                        known = known || t["name"].toString() == toolName;
                if (! known)
                    return fail (where + "names '" + toolName + "', which is not a tool.", "Use a name from get_capabilities (tools).");
                if (c.hasProperty ("arguments") && ! c["arguments"].isVoid() && c["arguments"].getDynamicObject() == nullptr) // an array also answers isObject()
                    return fail (where + "(" + toolName + ") has 'arguments' that are not an object.", "Give the arguments as an object, or leave them out.");
                // (call() knows no dry_run for a tool that has none of its own: it would run for real)
                if (const auto inner = c["arguments"]["dry_run"]; inner.isBool() && (bool) inner && ! hasOwnDryRun (toolName) && ! readOnlyTool (toolName))
                    return fail (where + "(" + toolName + ") asks for a 'dry_run' of its own.", "Give 'dry_run' to the batch: it runs every call and puts everything back.");
                if (! batchable (toolName, c["arguments"]))
                    return fail (where + "(" + toolName + ") cannot run in a batch: it writes files, opens or saves a project, or moves the undo history, and a batch could not take that back.",
                                 "Run it on its own, before or after the batch.");
            }
            juce::Array<juce::var> results;
            juce::String failureText;
            juce::var failedCall;
            bool changed = false;
            juce::String batchError;
            const bool ok = editor.runBatch (label, [&] (juce::String& err)
            {
                for (int i = 0; i < calls.size(); ++i)
                {
                    const auto toolName = calls.getReference (i)["tool"].toString();
                    const auto args = calls.getReference (i)["arguments"];
                    juce::String callError;
                    auto out = call (toolName, args.getDynamicObject() != nullptr ? args : object ({}), callError);
                    if (callError.isNotEmpty())
                    {
                        err = "Call " + juce::String (i) + " (" + toolName + ") was refused: " + callError;
                        failedCall = object ({ { "index", i }, { "tool", toolName }, { "error", callError } });
                        return false;
                    }
                    results.add (object ({ { "index", i }, { "tool", toolName }, { "result", out } }));
                }
                return true;
            }, dryRun, changed, batchError);
            if (! ok)
            {
                // nothing changed: the calls before the refused one are put back too
                error = batchError + " Nothing was changed.";
                auto refusal = object ({ { "why", batchError }, { "fix", "Fix that call and send the batch again; nothing was applied, so nothing needs undoing." },
                                         { "rolled_back", true } });
                if (failedCall.isObject()) refusal.getDynamicObject()->setProperty ("failed_call", failedCall);
                return refusal;
            }
            return object ({ { "applied", ! dryRun && changed }, { "dry_run", dryRun }, { "changed", changed }, { "calls", calls.size() },
                             { "undo_step", (! dryRun && changed) ? label : juce::String() }, { "results", results },
                             { "can_undo", editor.canUndo() } });
        }

        if (name == "get_capabilities")
        {
            const auto numbers = [] (std::initializer_list<std::pair<const char*, juce::var>> items)
            {
                auto* o = new juce::DynamicObject();
                for (const auto& [k, v] : items) o->setProperty (k, v);
                return juce::var (o);
            };
            juce::Array<juce::var> toolNames;
            const auto toolList = tools();   // kept: getArray() points into it
            if (const auto* list = toolList.getArray())
                for (const auto& t : *list) toolNames.add (t["name"]);
            juce::Array<juce::var> profileList;
            for (const auto& p : exportmix::profiles())
                profileList.add (object ({ { "name", p.name }, { "about", p.about }, { "bits", p.bits }, { "dither", p.dither } }));
            refreshShared();
            juce::Array<juce::var> ops;
            for (const auto& sp : miditools::opSpecs())
            {
                juce::Array<juce::var> settings;
                for (const char* k : sp.settings) settings.add (juce::String (k));
                ops.add (object ({ { "op", sp.name }, { "settings", settings } }));
            }
            juce::Array<juce::var> grids;
            for (const Grid g : kGrids)
                grids.add (juce::String (gridName (g)));
            juce::Array<juce::var> formats;
            formats.add ("VST3");
#if JUCE_PLUGINHOST_AU && JUCE_MAC
            formats.add ("AudioUnit");
#endif
            juce::Array<juce::var> missing;
            for (const char* m : { "live playback or recording over MCP (the window plays and records; the server edits and renders)",
                                   "a plugin window for a clip's effects" })
                missing.add (juce::String::fromUTF8 (m));
            int trackCount = 0;
            double rate = 0.0;
            {
                const juce::ScopedLock sl (session.lock);
                trackCount = (int) session.tracks.size();
                rate = session.sampleRate;
            }
            return object ({
                { "app", "Olympus" },
                { "tool_count", toolNames.size() },
                { "tools", toolNames },
                { "project", numbers ({ { "version_written", kProjectVersion }, { "oldest_version_read", 1 }, { "max_scenes", kMaxScenes },
                                        { "max_plugins_per_clip_effects", kMaxEffectsPerClip }, { "undo_steps", Editor::maxUndoSteps() },
                                        { "min_sample_rate_hz", kMinValidRate }, { "max_sample_rate_hz", kMaxValidRate } }) },
                { "limits", numbers ({ { "plugins_per_chain", kMaxPluginsPerChain }, { "copy_chain_targets", kMaxChainTargets },
                                       { "render_hours", limits::kRenderHours }, { "export_hours", limits::kExportHours },
                                       { "audio_file_hours", limits::kAudioFileHours }, { "tail_seconds", limits::kTailSeconds },
                                       { "export_ranges", limits::kExportRanges }, { "describe_midi_notes_per_call", limits::kNotesPerCall },
                                       { "transform_notes_changes_listed", limits::kChangesListed }, { "notes_added_per_call", limits::kNotesAddedPerCall }, { "controllers_added_per_call", limits::kControllersPerCall },
                                       { "describe_midi_controllers_per_call", limits::kControllersListed }, { "notes_deleted_per_call", limits::kNotesDeletedPerCall },
                                       { "automation_points_set_per_call", limits::kAutomationPointsSet }, { "automation_points_listed_per_call", limits::kAutomationPointsListed },
                                       { "automation_lanes_listed_per_call", limits::kAutomationLanesListed },
                                       { "batch_calls", limits::kBatchCalls }, { "snapshots", snapshots::kMaxSnapshots },
                                       { "snapshot_name_chars", snapshots::kMaxNameChars },
                                       { "listen_bars", limits::kListenBars }, { "describe_harmony_chords_listed", limits::kChordsListed },
                                       { "describe_sound_seconds", limits::kSoundSeconds } }) },
                { "export", object ({ { "profiles", profileList }, { "saved_profiles", savedProfilesVar() }, { "sample_rates", juce::Array<juce::var> { 44100, 48000, 88200, 96000, 176400, 192000 } }, { "stems", true }, { "bits", juce::Array<juce::var> { 16, 24, 32 } }, { "file_formats", juce::Array<juce::var> { "wav", "flac", "aiff" } }, { "channel_layouts", juce::Array<juce::var> { "stereo", "mono" } } }) },
                { "midi", object ({ { "ops", ops }, { "grids", grids } }) },
                { "plugin_formats", formats },
                { "session_now", numbers ({ { "tracks", trackCount }, { "sample_rate_hz", rate } }) },
                { "not_available", missing } });
        }

        if (name == "export_mix")
        {
            if (! a.hasProperty ("folder") || ! a["folder"].isString() || a["folder"].toString().trim().isEmpty())
            { error = "Give 'folder': a non-empty folder path."; return {}; }
            exportmix::Options o;
            o.folder = resolvePath (a["folder"].toString().trim());
            if (! exportSettings (a, o, error)) return {};
            if (a.hasProperty ("tail_seconds"))
            {
                double tail = 0.0;
                if (! finiteNumber (a["tail_seconds"], tail) || tail < 0.0 || tail > limits::kTailSeconds)
                { error = "'tail_seconds' must be a number from 0 to 60."; return {}; }
                o.tailSeconds = tail;
            }
            if (a.hasProperty ("ranges"))
            {
                const auto* list = a["ranges"].getArray();
                if (list == nullptr || list->isEmpty())
                { error = "'ranges' must be a non-empty list of {name?, start_seconds, end_seconds}; leave it out for the whole mix."; return {}; }
                if (list->size() > limits::kExportRanges)
                { error = "At most 64 ranges in one export; split the list across two calls."; return {}; }
                for (int i = 0; i < list->size(); ++i)
                {
                    const auto& r = list->getReference (i);
                    exportmix::Options::Range range;
                    if (! r.isObject() || ! finiteNumber (r["start_seconds"], range.startSeconds) || ! finiteNumber (r["end_seconds"], range.endSeconds))
                    { error = "Range " + juce::String (i + 1) + " must be an object with numbers 'start_seconds' and 'end_seconds' (and optionally a 'name')."; return {}; }
                    if (r.hasProperty ("name"))
                    {
                        if (! r["name"].isString()) { error = "Range " + juce::String (i + 1) + ": 'name' must be text."; return {}; }
                        range.name = r["name"].toString().trim();
                    }
                    o.ranges.push_back (range);
                }
            }
            if (! dryRunArg (a, o.dryRun, error)) return {};
            exportmix::Result r;
            if (! exportmix::run (session, o, r, error)) return {};
            return exportmix::toVar (r);
        }

        if (name == "set_export_profile")
        {
            refreshShared();
            const auto wanted = a["name"].isString() ? a["name"].toString().trim() : juce::String();
            if (wanted.isEmpty()) { error = "Give 'name': the profile's name."; return {}; }
            if (a.hasProperty ("delete") && ! a["delete"].isBool()) { error = "'delete' must be true or false."; return {}; }
            juce::String problem;
            if ((bool) a["delete"])
            {
                if (findSaved (exportProfiles, wanted) == nullptr) { error = "There is no saved profile '" + wanted + "' (get_capabilities lists them; the ones Olympus has cannot be deleted)."; return {}; }
                changeShared ([&wanted] (Settings& st) { std::erase_if (st.exportProfiles, [&wanted] (const SavedExportProfile& p) { return p.name.equalsIgnoreCase (wanted); }); });
            }
            else
            {
                exportmix::Options o;
                SavedExportProfile saved;
                if (! exportSettings (a, o, error) || ! exportmix::toSaved (wanted, o, saved, error)) return {};
                changeShared ([&saved, &problem] (Settings& st) { exportmix::keepSaved (st.exportProfiles, saved, problem); });
                if (problem.isNotEmpty()) { error = problem; return {}; }
            }
            return object ({ { "saved_profiles", savedProfilesVar() } });
        }

        // groups: an index from 0 as describe() lists them; every value is checked before anything is applied
        if (name == "add_group")
        {
            if (! a.hasProperty ("name") || ! a["name"].isString() || a["name"].toString().trim().isEmpty())
            { error = "Give 'name' (the group's name)."; return {}; }
            if (a.hasProperty ("links") && ! a["links"].isObject())
            { error = "'links' must be an object: {gain, mute, solo, arm}, each true or false."; return {}; }
            TrackGroup links;
            if (! linkFlag (a["links"], "gain", links.gain, error) || ! linkFlag (a["links"], "mute", links.mute, error)
                || ! linkFlag (a["links"], "solo", links.solo, error) || ! linkFlag (a["links"], "arm", links.arm, error))
                return {};
            if (editor.addGroup (a["name"].toString(), error, links) < 0) return {};
            return session.describe();
        }
        if (name == "set_group" || name == "remove_group")
        {
            int group = -1;
            if (! a.hasProperty ("group") || ! wholeNumber (a["group"], group)) { error = "Give 'group' (a group index from 0)."; return {}; }
            int count = 0;
            { const juce::ScopedLock sl (session.lock); count = (int) session.groups.size(); }
            if (! juce::isPositiveAndBelow (group, count)) { error = "No group " + juce::String (group) + "."; return {}; }
            if (name == "remove_group")
            {
                if (! editor.removeGroup (group, error)) return {};
                return session.describe();
            }
            TrackGroup value;
            { const juce::ScopedLock sl (session.lock); value = session.groups[(size_t) group]; }
            if (a.hasProperty ("name"))
            {
                if (! a["name"].isString() || a["name"].toString().trim().isEmpty()) { error = "'name' must be a non-empty string."; return {}; }
                value.name = a["name"].toString().trim();
            }
            if (a.hasProperty ("active") && ! a["active"].isBool()) { error = "'active' must be true or false."; return {}; }
            if (a.hasProperty ("active")) value.active = (bool) a["active"];
            if (! linkFlag (a, "gain", value.gain, error) || ! linkFlag (a, "mute", value.mute, error)
                || ! linkFlag (a, "solo", value.solo, error) || ! linkFlag (a, "arm", value.arm, error))
                return {};
            if (a.hasProperty ("vca_db"))
            {
                double vca = 0.0;
                if (! finiteNumber (a["vca_db"], vca) || ! std::isfinite ((float) vca)) { error = "'vca_db' must be a finite number (-100 to +12)."; return {}; }
                value.vcaDb = (float) vca;
            }
            if (a.hasProperty ("colour") && ! parseColour (a["colour"], value.colour, error)) return {};
            if (! editor.setGroup (group, value, error)) return {};
            return session.describe();
        }

        if (name == "list_scenes")
        {
            const juce::ScopedLock sl (session.lock);
            juce::Array<juce::var> list;
            for (const auto& scene : session.scenes)
                list.add (object ({ { "name", scene->name }, { "track_count", scene->recordedCount() }, { "master_db", (double) scene->masterDb } }));
            return object ({ { "scenes", juce::var (list) } });
        }
        if (name == "save_scene")
        {
            if (! a["name"].isString()) { error = "Give 'name': the scene's name (text)."; return {}; }
            if (a.hasProperty ("overwrite") && ! a["overwrite"].isBool()) { error = "'overwrite' must be true or false."; return {}; }
            const auto sceneName = a["name"].toString().trim();
            bool replaced = false;
            if (! editor.saveScene (sceneName, (bool) a["overwrite"], error, &replaced)) return {};
            const juce::ScopedLock sl (session.lock);
            return object ({ { "saved", sceneName }, { "overwritten", replaced }, { "scene_count", (int) session.scenes.size() } });
        }
        if (name == "recall_scene" || name == "delete_scene")
        {
            if (! a["scene"].isString()) { error = "Give 'scene': a scene's name (list_scenes names them)."; return {}; }
            const auto sceneName = a["scene"].toString().trim();
            if (name == "delete_scene")
            {
                if (! editor.deleteScene (sceneName, error)) return {};
                const juce::ScopedLock sl (session.lock);
                return object ({ { "deleted", sceneName }, { "scene_count", (int) session.scenes.size() } });
            }
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return {};
            Editor::SceneRecall recall;
            if (! editor.recallScene (sceneName, dryRun, recall, error)) return {};
            juce::Array<juce::var> skipped, automation;
            for (const auto& s : recall.skipped)
            {
                auto entry = object ({ { "where", s.where }, { "item", s.item }, { "reason", s.reason } });
                if (s.track >= 0) entry.getDynamicObject()->setProperty ("track", s.track);
                skipped.add (entry);
            }
            for (const auto& line : recall.automation) automation.add (line);
            return object ({ { "scene", sceneName }, { "dry_run", dryRun }, { "applied", ! dryRun }, { "changes", sceneChangesJson (recall.changes) },
                             { "skipped", juce::var (skipped) }, { "automation", juce::var (automation) } });
        }
        if (name == "rename_scene")
        {
            if (! a["scene"].isString()) { error = "Give 'scene': a scene's name (list_scenes names them)."; return {}; }
            if (! a["new_name"].isString()) { error = "Give 'new_name': the scene's new name (text)."; return {}; }
            if (! editor.renameScene (a["scene"].toString(), a["new_name"].toString(), error)) return {};
            return object ({ { "renamed", a["scene"].toString().trim() }, { "name", a["new_name"].toString().trim() } });
        }
        if (name == "diff_scenes")
        {
            if (! a["a"].isString()) { error = "Give 'a': a scene's name (list_scenes names them)."; return {}; }
            std::optional<juce::String> other;
            if (a.hasProperty ("b") && ! a["b"].isVoid())
            {
                if (! a["b"].isString()) { error = "'b' must be a scene's name; leave it out to compare with the current mix."; return {}; }
                other = a["b"].toString().trim();
            }
            std::vector<Editor::SceneChange> changes;
            if (! editor.diffScenes (a["a"].toString(), other, changes, error)) return {};
            return object ({ { "a", a["a"].toString().trim() }, { "b", other ? *other : juce::String ("current mix") },
                             { "differences", sceneChangesJson (changes) } });
        }

        // everything below names a track: verify tool name before resolving track
        const bool isCopyChain = (name == "copy_chain");
        const bool isChainTool = name == "add_plugin" || name == "set_chain" || name == "move_plugin"
                                 || name == "remove_plugin" || name == "bypass_plugin" || name == "set_plugin_wet" || name == "set_plugin_point" || name == "route_sidechain"
                                 || name == "list_parameters" || name == "set_parameter"
                                 || name == "get_plugin_state" || name == "set_plugin_state"
                                 || name == "list_presets" || name == "load_preset";
        const bool isTrackTool = isCopyChain || isChainTool
                                 || name == "remove_track" || name == "move_track" || name == "duplicate_track" || name == "set_track" || name == "set_automation_mode"
                                 || name == "add_clip" || name == "move_clip" || name == "split_clip"
                                 || name == "trim_clip" || name == "delete_clip" || name == "set_clip"
                                 || name == "comp_take" || name == "promote_take"
                                 || name == "list_playlists" || name == "new_playlist" || name == "switch_playlist"
                                 || name == "rename_playlist" || name == "delete_playlist"
                                 || name == "stretch_clip" || name == "detect_transients" || name == "strip_silence" || name == "conform_to_tempo"
                                 || name == "set_clip_effects"
                                 || name == "add_midi_clip" || name == "duplicate_clip" || name == "relink_clip" || name == "delete_notes"
                                 || name == "get_automation" || name == "set_automation" || name == "set_instrument";
        if (! isTrackTool)
        {
            error = "Unknown tool '" + name + "'.";
            return {};
        }

        const auto trackArg = isCopyChain ? (a.hasProperty ("from_track") ? a["from_track"] : a["track"]) : a["track"];
        if (trackArg.isVoid())
        {
            error = isCopyChain ? "Give 'from_track' (a track number from 0, or a track name)."
                                : (isChainTool ? "Give 'track' (a track number from 0, a track name, or 'master')."
                                               : "Give 'track' (a track number from 0, or a track name).");
            return {};
        }
        if (isCopyChain)
        {
            const int from = session.findTrack (trackArg, error);
            if (from < 0) return {};
            const auto* arr = a["to_tracks"].getArray();
            if (arr == nullptr) { error = "Give 'to_tracks' (an array of track numbers or names)."; return {}; }
            if (arr->isEmpty()) { error = "Give at least one target track in 'to_tracks'."; return {}; }
            if (arr->size() > kMaxChainTargets)
            { error = "copy_chain writes at most " + juce::String (kMaxChainTargets) + " tracks in one call ('to_tracks' has " + juce::String (arr->size()) + ")."; return {}; }
            std::vector<int> to;
            for (auto& t : *arr)
            {
                const int i = session.findTrack (t, error);
                if (i < 0) return {};
                to.push_back (i);
            }
            juce::StringArray dropped;
            if (! editor.copyChain (from, to, error, &dropped)) return {};
            auto d = session.describe();
            juce::Array<juce::var> lines;
            for (const auto& line : dropped) lines.add (line);
            d.getDynamicObject()->setProperty ("sidechains_dropped", lines);
            return d;
        }
        const bool isMaster = isChainTool && trackArg.isString() && trackArg.toString().trim().equalsIgnoreCase ("master");
        const int track = isMaster ? -1 : session.findTrack (trackArg, error);
        if (! isMaster && track < 0) return {};

        if (name == "set_automation_mode")
        {
            // writing needs live playback in the window: this server sets the mode and the window writes while the transport plays
            if (! a.hasProperty ("target") || ! a["target"].isString()) { error = "Give 'target': \"volume\", \"pan\" or \"plugin:<slot>:<param>\"."; return {}; }
            AutoMode mode = AutoMode::Read;
            if (! a.hasProperty ("mode") || ! a["mode"].isString() || ! parseAutoMode (a["mode"].toString(), mode))
            { error = "'mode' must be read, touch, latch or write."; return {}; }
            if (! editor.setAutomationMode (track, a["target"].toString(), mode, error)) return {};
            return session.describe();
        }
        if (name == "get_automation")
            return automationJson (track, a, error);
        if (name == "set_automation")
            return setAutomation (track, a, error);
        if (name == "set_instrument")
        {
            if (! a["plugin"].isString() || a["plugin"].toString().trim().isEmpty()) { error = "Give 'plugin': the name of an installed plugin (list_plugins)."; return {}; }
            if (! session.tracks[(size_t) track]->isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track: only a MIDI track has an instrument."; return {}; }
            int lanesRemoved = 0;
            if (! editor.setTrackInstrument (track, a["plugin"].toString().trim(), error, &lanesRemoved)) return {};
            const juce::ScopedLock sl (session.lock);
            return object ({ { "track", track }, { "instrument", session.tracks[(size_t) track]->instrument->plugin }, { "automation_lanes_removed", lanesRemoved } });
        }
        if (name == "add_midi_clip")
            return addMidiClip (track, a, error);
        if (name == "duplicate_clip")
        {
            const int clip = indexArg (a, "clip", error);
            bool midi = false;
            if (clip < 0 || ! clipIsMidi (track, a, false, midi, error)) return {};
            if (midi)
            {
                const auto copy = editor.duplicateMidiClip (track, clip, error);
                return copy.valid() ? midiClipJson (track, copy.clip) : juce::var();
            }
            const auto copy = editor.duplicateClip (track, clip, error);
            if (! copy.valid()) return {};
            const juce::ScopedLock sl (session.lock);
            const auto& c = session.tracks[(size_t) track]->clips[(size_t) copy.clip];
            return object ({ { "track", track }, { "clip", copy.clip }, { "kind", "audio" }, { "name", c.name }, { "start", placeAt (session.tempo, c.start) }, { "end", placeAt (session.tempo, c.end()) } });
        }
        if (name == "relink_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            if (! a["file"].isString() || a["file"].toString().trim().isEmpty()) { error = "Give 'file': the absolute path of an audio file."; return {}; }
            {
                const juce::ScopedLock sl (session.lock);
                const auto& clips = session.tracks[(size_t) track]->clips;
                if (clip < (int) clips.size() && clips[(size_t) clip].audio != nullptr)
                { error = "Clip " + juce::String (clip) + " has its audio (" + clips[(size_t) clip].file.getFullPathName() + "): only a clip whose file is missing is relinked."; return {}; }
            }
            const auto file = resolvePath (a["file"].toString().trim());
            int relinked = 0;
            if (! editor.relinkClipAudio (track, clip, file, error, &relinked)) return {};
            return object ({ { "track", track }, { "clip", clip }, { "file", file.getFullPathName() }, { "relinked", relinked } });
        }
        if (name == "delete_notes")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const auto listVar = a["indices"];
            const auto* list = listVar.getArray();
            if (list == nullptr || list->isEmpty()) { error = "Give 'indices': a list of note numbers from describe_midi, with at least one."; return {}; }
            if (list->size() > limits::kNotesDeletedPerCall)
            { error = "At most " + juce::String (limits::kNotesDeletedPerCall) + " notes can be deleted in one call (got " + juce::String (list->size()) + ")."; return {}; }
            std::vector<int> notes;
            for (const auto& v : *list)
            {
                int n = 0;
                if (! wholeNumber (v, n)) { error = "'indices' must be whole numbers from 0 (describe_midi numbers the notes)."; return {}; }
                notes.push_back (n);
            }
            int deleted = 0;
            if (! editor.deleteMidiNotes (track, clip, notes, deleted, error)) return {};
            const juce::ScopedLock sl (session.lock);
            return object ({ { "track", track }, { "clip", clip }, { "deleted", deleted }, { "note_count", (int) session.tracks[(size_t) track]->midiClips[(size_t) clip].notes.size() } });
        }
        if (name == "remove_track")
        {
            if (! editor.removeTrack (track, error)) return {};
            editor.clearClipboard(); // as the window does: the clipboard remembers the copy's track by number, and the tracks after this one have moved up
            return session.describe();
        }
        if (name == "move_track")
        {
            const auto place = a["to"];
            if (place.isVoid() || (place.isString() && place.toString().trim().isEmpty()))
            { error = "Give 'to' (the place it takes: a track number from 0, or a track name)."; return {}; }
            const int to = session.findTrack (place, error);
            if (to < 0 || ! editor.moveTrack (track, to, error)) return {};
            return object ({ { "moved", track != to }, { "from", track }, { "to", to }, { "tracks", trackOrder() } });
        }
        if (name == "duplicate_track")
        {
            if (a.hasProperty ("name") && (! a["name"].isString() || a["name"].toString().trim().isEmpty())) { error = "'name' must be text that is not empty; leave it out for a name of its own."; return {}; }
            juce::StringArray problems;
            const int copy = editor.duplicateTrack (track, a["name"].toString(), error, &problems);
            if (copy < 0) return {};
            juce::Array<juce::var> lines;
            for (const auto& line : problems) lines.add (line);
            return object ({ { "track", copy }, { "copied_from", track }, { "tracks", trackOrder() }, { "problems", lines } });
        }
        if (name == "set_track")
        {
            // every value is checked before anything is applied: a call that fails changes nothing and pushes no undo step
            double gainDb = 0.0, pan = 0.0;
            if (a.hasProperty ("gain_db") && (! finiteNumber (a["gain_db"], gainDb) || ! std::isfinite ((float) gainDb)))
            { error = "'gain_db' must be a finite number."; return {}; }
            if (a.hasProperty ("pan") && (! finiteNumber (a["pan"], pan) || ! std::isfinite ((float) pan)))
            { error = "'pan' must be a finite number (-1 to 1)."; return {}; }
            double width = 1.0;
            if (a.hasProperty ("width") && (! finiteNumber (a["width"], width) || ! std::isfinite ((float) width) || width < -1.0 || width > 1.0))
            { error = "'width' must be a finite number from -1 to 1."; return {}; }
            if (a.hasProperty ("mute") && ! a["mute"].isBool())
            { error = "'mute' must be true or false."; return {}; }
            if (a.hasProperty ("solo") && ! a["solo"].isBool())
            { error = "'solo' must be true or false."; return {}; }
            if (a.hasProperty ("mute_pre_sends") && ! a["mute_pre_sends"].isBool())
            { error = "'mute_pre_sends' must be true or false."; return {}; }
            if (a.hasProperty ("solo_isolate") && ! a["solo_isolate"].isBool())
            { error = "'solo_isolate' must be true or false."; return {}; }
            if (a.hasProperty ("solo_safe") && ! a["solo_safe"].isBool())
            { error = "'solo_safe' must be true or false."; return {}; }
            const bool clearingSafe = a.hasProperty ("solo_safe") && ! (bool) a["solo_safe"];
            if (a.hasProperty ("solo") && ! clearingSafe)
            {
                const juce::ScopedLock sl (session.lock);
                const auto& t = *session.tracks[(size_t) track];
                if (t.soloSafe && t.solo != (bool) a["solo"]) { error = Editor::soloSafeError (track); return {}; }
            }
            if (a.hasProperty ("frozen") && ! a["frozen"].isBool())
            { error = "'frozen' must be true or false."; return {}; }
            if (a.hasProperty ("frozen") && (bool) a["frozen"])
            {
                const juce::ScopedLock sl (session.lock);
                const auto& t = *session.tracks[(size_t) track];
                if (! t.frozen && t.hasPostFader())
                { error = "Track '" + t.name + "' has a post-fader plugin: freeze bakes the chain before the fader. Set it to pre-fader (set_plugin_point) or remove it first."; return {}; }
            }
            const bool renaming = a.hasProperty ("name") && a["name"].toString().isNotEmpty();
            if (renaming && a["name"].toString().trim().isEmpty()) { error = "The name is empty."; return {}; }
            juce::uint32 colour = 0;
            if (a.hasProperty ("colour") && ! parseColour (a["colour"], colour, error)) return {};
            if (a.hasProperty ("polarity") && ! a["polarity"].isBool()) { error = "'polarity' must be true or false."; return {}; }
            MonitorMode monitor = MonitorMode::Off;
            const bool monitorGiven = a.hasProperty ("monitor");
            if (monitorGiven && (! a["monitor"].isString() || ! parseMonitorMode (a["monitor"].toString(), monitor)))
            { error = "'monitor' must be \"off\", \"auto\" or \"in\"."; return {}; }
            if (monitorGiven)
            {
                const juce::ScopedLock sl (session.lock);
                if (session.tracks[(size_t) track]->isBus() || session.tracks[(size_t) track]->isMidi)
                { error = "Track " + juce::String (track) + " has no input to monitor: 'monitor' is for audio tracks."; return {}; }
            }
            const bool armGiven = a.hasProperty ("armed"), inputGiven = a.hasProperty ("input_left") || a.hasProperty ("input_right");
            int inputLeft = 0, inputRight = 1;
            if (armGiven && ! a["armed"].isBool()) { error = "'armed' must be true or false."; return {}; }
            if (armGiven || inputGiven)
            {
                const juce::ScopedLock sl (session.lock);
                const auto& t = *session.tracks[(size_t) track];
                if (t.isBus()) { error = "Track " + juce::String (track) + " is a bus: it records nothing, so it has no input and is not armed."; return {}; }
                if (inputGiven && t.isMidi) { error = "Track " + juce::String (track) + " is a MIDI track: it records every MIDI input, so it has no input to choose."; return {}; }
                inputLeft = t.inputLeft;
                inputRight = t.inputRight;
            }
            if (a.hasProperty ("input_left") && (! wholeNumber (a["input_left"], inputLeft) || inputLeft < 0))
            { error = "'input_left' must be a device input from 0."; return {}; }
            if (a.hasProperty ("input_right") && (! wholeNumber (a["input_right"], inputRight) || inputRight < -1))
            { error = "'input_right' must be a device input from 0, or -1 for a mono input."; return {}; }
            int group = -2; // -2: not given
            if (a.hasProperty ("group"))
            {
                int g = -2;
                if (! wholeNumber (a["group"], g) || g < -1) { error = "'group' must be -1 (none) or a group index from 0."; return {}; }
                const juce::ScopedLock sl (session.lock);
                if (g >= (int) session.groups.size()) { error = "No group " + juce::String (g) + "."; return {}; }
                group = g;
            }

            std::optional<int> nextOutputTrack;
            if (a.hasProperty ("outputTrack"))
            {
                const auto& ov = a["outputTrack"];
                int outIdx = -1;
                if (wholeNumber (ov, outIdx))
                {
                    if (outIdx < -1) { error = "'outputTrack' must be -1 (Master) or a bus track index."; return {}; }
                    if (outIdx >= 0)
                    {
                        const juce::ScopedLock sl (session.lock);
                        if (! juce::isPositiveAndBelow (outIdx, (int) session.tracks.size()))
                        { error = "No bus track " + juce::String (outIdx); return {}; }
                        if (! session.tracks[(size_t) outIdx]->isBus())
                        { error = "Target track '" + session.tracks[(size_t) outIdx]->name + "' is not a bus."; return {}; }
                    }
                    nextOutputTrack = outIdx;
                }
                else if (ov.isString())
                {
                    const auto s = ov.toString().trim();
                    if (s == "-1" || s.equalsIgnoreCase ("master"))
                        nextOutputTrack = -1;
                    else
                    {
                        const int resolved = session.findTrack (ov, error);
                        if (resolved < 0) return {};
                        nextOutputTrack = resolved;
                    }
                }
                else
                {
                    error = "'outputTrack' must be -1 (Master) or a bus track index/name.";
                    return {};
                }
            }

            std::optional<std::vector<AuxSend>> nextSends;
            if (a.hasProperty ("sends"))
            {
                const auto* arr = a["sends"].getArray();
                if (arr == nullptr)
                { error = "'sends' must be an array of {targetTrack, levelDb, preFader, mute}."; return {}; }
                std::vector<AuxSend> parsed;
                parsed.reserve ((size_t) arr->size());
                for (const auto& item : *arr)
                {
                    if (! item.isObject())
                    { error = "Each entry in 'sends' must be an object."; return {}; }
                    if (! item.hasProperty ("targetTrack"))
                    { error = "Each send must specify 'targetTrack'."; return {}; }
                    const int targetIdx = session.findTrack (item["targetTrack"], error);
                    if (targetIdx < 0) return {};
                    {
                        const juce::ScopedLock sl (session.lock);
                        if (targetIdx == track) { error = "A track cannot send to itself."; return {}; }
                        if (! session.tracks[(size_t) targetIdx]->isBus())
                        { error = "Target track '" + session.tracks[(size_t) targetIdx]->name + "' is not a bus."; return {}; }
                    }
                    double lvl = 0.0;
                    if (item.hasProperty ("levelDb") && (! finiteNumber (item["levelDb"], lvl) || ! std::isfinite ((float) lvl)))
                    { error = "Send 'levelDb' must be a finite number."; return {}; }
                    if (item.hasProperty ("preFader") && ! item["preFader"].isBool())
                    { error = "Send 'preFader' must be true or false."; return {}; }
                    if (item.hasProperty ("mute") && ! item["mute"].isBool())
                    { error = "Send 'mute' must be true or false."; return {}; }
                    AuxSend snd;
                    snd.targetTrack = targetIdx;
                    snd.levelDb = juce::jlimit (-100.0f, 12.0f, (float) lvl);
                    snd.preFader = item.hasProperty ("preFader") ? (bool) item["preFader"] : false;
                    snd.mute = item.hasProperty ("mute") ? (bool) item["mute"] : false;
                    parsed.push_back (snd);
                }
                nextSends = std::move (parsed);
            }

            // the changes are applied in this order; a refusal at any step puts back what the earlier ones did when more than one kind of change is given
            const auto applyChanges = [&] (juce::String& err) -> bool
            {
                if (nextOutputTrack && ! editor.setTrackOutput (track, *nextOutputTrack, err))
                    return false;
                if (nextSends && ! editor.setTrackSends (track, *nextSends, err))
                    return false;

                if (a.hasProperty ("frozen"))
                {
                    if ((bool) a["frozen"])
                    {
                        juce::File folder;
                        juce::String trackName;
                        {
                            const juce::ScopedLock sl (session.lock);
                            const auto projName = juce::File::createLegalFileName (session.name.isNotEmpty() ? session.name : "Untitled");
                            folder = session.projectFile != juce::File()
                                         ? session.projectFile.getParentDirectory().getChildFile (projName + " Frozen")
                                         : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Olympus Frozen");
                            if (juce::isPositiveAndBelow (track, (int) session.tracks.size()))
                                trackName = session.tracks[(size_t) track]->name;
                        }
                        const auto trackLegal = juce::File::createLegalFileName (trackName.isNotEmpty() ? trackName : ("Track " + juce::String (track + 1)));
                        const auto targetWav = folder.getNonexistentChildFile (juce::String (track + 1).paddedLeft ('0', 2) + "-" + trackLegal + "-frozen", ".wav", false);
                        if (! editor.freezeTrack (track, targetWav, err))
                            return false;
                    }
                    else
                    {
                        if (! editor.unfreezeTrack (track, err))
                            return false;
                    }
                }
                // each of these is an undo step of its own: a structure change inside the Gesture below would drop that gesture's step
                if (a.hasProperty ("colour") && ! editor.setTrackColour (track, colour, err)) return false;
                if (a.hasProperty ("polarity") && ! editor.setTrackPolarity (track, (bool) a["polarity"], err)) return false;
                if (group != -2 && ! editor.setTrackGroup (track, group, err)) return false;
                if (monitorGiven && ! editor.setTrackMonitor (track, monitor, err)) return false;
                if (inputGiven && ! session.setTrackInput (track, inputLeft, inputRight, err)) return false;
                if (armGiven && ! session.setTrackArm (track, (bool) a["armed"], err)) return false;
                if (a.hasProperty ("gain_db") || a.hasProperty ("pan") || a.hasProperty ("width") || a.hasProperty ("mute") || a.hasProperty ("solo")
                    || a.hasProperty ("mute_pre_sends") || a.hasProperty ("solo_isolate") || a.hasProperty ("solo_safe") || renaming)
                {
                    // one gesture: the settings given are one undo step
                    Gesture g (editor, "Track settings");
                    if (a.hasProperty ("gain_db") && ! editor.setTrackGain (track, (float) gainDb, err)) return false;
                    if (a.hasProperty ("pan") && ! editor.setTrackPan (track, (float) pan, err)) return false;
                    if (a.hasProperty ("width") && ! editor.setTrackWidth (track, (float) width, err)) return false;
                    // the safe flag is cleared before the solo and set after it, so one call can do both
                    if (clearingSafe && ! editor.setTrackSoloSafe (track, false, err)) return false;
                    if (a.hasProperty ("solo_isolate") && ! editor.setTrackSoloIsolate (track, (bool) a["solo_isolate"], err)) return false;
                    if (a.hasProperty ("mute_pre_sends") && ! editor.setTrackMutePreSends (track, (bool) a["mute_pre_sends"], err)) return false;
                    if (a.hasProperty ("mute") && ! editor.setTrackMute (track, (bool) a["mute"], err)) return false;
                    if (a.hasProperty ("solo") && ! editor.setTrackSolo (track, (bool) a["solo"], err)) return false;
                    if (a.hasProperty ("solo_safe") && ! clearingSafe && ! editor.setTrackSoloSafe (track, true, err)) return false;
                    if (renaming && ! editor.renameTrack (track, a["name"].toString(), err)) return false;
                }

                return true;
            };
            const int kinds = (nextOutputTrack ? 1 : 0) + (nextSends ? 1 : 0) + (a.hasProperty ("frozen") ? 1 : 0) + (a.hasProperty ("colour") ? 1 : 0)
                              + (a.hasProperty ("polarity") ? 1 : 0) + (group != -2 ? 1 : 0) + (monitorGiven ? 1 : 0) + (inputGiven ? 1 : 0) + (armGiven ? 1 : 0)
                              + ((a.hasProperty ("gain_db") || a.hasProperty ("pan") || a.hasProperty ("width") || a.hasProperty ("mute") || a.hasProperty ("solo")
                                  || a.hasProperty ("mute_pre_sends") || a.hasProperty ("solo_isolate") || a.hasProperty ("solo_safe") || renaming) ? 1 : 0);
            if (kinds >= 2)
            {
                bool changed = false;
                if (! editor.runBatch ("Track settings", applyChanges, false, changed, error)) return {};
            }
            else if (! applyChanges (error))
                return {};
            return session.describe();
        }

        // clips: numbered from 0 on the track; positions as seconds or beats (see position)
        if (name == "add_clip")
        {
            if (! a.hasProperty ("file") || ! a["file"].isString() || a["file"].toString().trim().isEmpty())
            { error = "Give 'file': the absolute path of an audio file."; return {}; }
            const auto file = resolvePath (a["file"].toString());

            const bool inSeconds = a.hasProperty ("start_seconds");
            const bool inBeats = a.hasProperty ("start_beats");
            if (inSeconds && inBeats) { error = "Give 'start_seconds' or 'start_beats' (exactly one)."; return {}; }
            juce::int64 startSample = 0;
            if (inSeconds || inBeats)
            {
                const std::string key = inSeconds ? "start_seconds" : "start_beats";
                double val = 0.0;
                if (! finiteNumber (a[key.c_str()], val) || val < 0.0)
                { error = juce::String (key.c_str()) + " must be a number 0 or more."; return {}; }
                if (val > 0.0)
                {
                    const auto s = samplesOf (a, key, inBeats, error);
                    if (! s) return {};
                    startSample = *s;
                }
            }

            juce::int64 offset = 0, length = 0;
            if (a.hasProperty ("offset_seconds"))
            {
                double val = 0.0;
                if (! finiteNumber (a["offset_seconds"], val) || val < 0.0)
                { error = "offset_seconds must be a number 0 or more."; return {}; }
                if (val > 0.0)
                {
                    const auto v = samplesOf (a, "offset_seconds", false, error);
                    if (! v) return {};
                    offset = *v;
                }
            }
            if (a.hasProperty ("length_seconds"))
            {
                const auto v = samplesOf (a, "length_seconds", false, error);
                if (! v) return {};
                if (*v == 0) { error = "'length_seconds' must be more than 0 (leave it out to play to the end of the file)."; return {}; }
                length = *v;
            }
            if (! editor.addClip (track, file, startSample, offset, length, error).valid()) return {};
            return session.describe();
        }
        if (name == "move_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const auto start = position (a, "start", error);
            if (! start) return {};
            int to = track;
            if (a.hasProperty ("to_track"))
            {
                to = session.findTrack (a["to_track"], error);
                if (to < 0) return {};
            }
            bool ripple = false, dryRun = false;
            std::vector<int> rippleTracks;
            bool midi = false;
            if (! clipIsMidi (track, a, false, midi, error)) return {};
            if (midi)
            {
                if (a.hasProperty ("ripple") || a.hasProperty ("ripple_tracks")) { error = midiRippleError(); return {}; }
                if (! dryRunArg (a, dryRun, error)) return {};
                if (dryRun) return genericDryRun (name, a, error);
                return editor.moveMidiClipToTrack (track, clip, to, *start, error).valid() ? session.describe() : juce::var();
            }
            if (! rippleArgs (a, ripple, rippleTracks, dryRun, error)) return {};
            if (ripple)
            {
                if (to != track) { error = "A ripple move stays on the clip's track (" + juce::String (track) + "): leave to_track out, or move the clip without ripple to put it on track " + juce::String (to) + "."; return {}; }
                std::vector<Editor::RippleMove> moves;
                if (! editor.rippleMoveClip (track, clip, *start, rippleTracks, dryRun, moves, error)) return {};
                return rippleResult (moves, dryRun);
            }
            if (! editor.moveClipToTrack (track, clip, to, *start, error).valid()) return {};
            return session.describe();
        }
        if (name == "comp_take")
        {
            // every argument is checked before the take is touched: Editor::compTake refuses with the reason and changes nothing
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const auto start = position (a, "start", error);
            if (! start) return {};
            const auto end = position (a, "end", error);
            if (! end) return {};
            if (*end <= *start) { error = "The comp's end must be after its start."; return {}; }
            if (! editor.compTake (track, clip, *start, *end, error).valid()) return {};
            return session.describe();
        }
        if (name == "list_playlists")
        {
            const juce::ScopedLock sl (session.lock);
            const auto& t = *session.tracks[(size_t) track];
            const auto names = t.playlistNames();
            const int playing = t.playlists.empty() ? 0 : t.activePlaylist;
            juce::Array<juce::var> list;
            for (int i = 0; i < names.size(); ++i)
            {
                const bool isPlaying = i == playing;
                const auto& clips = (t.playlists.empty() || isPlaying) ? t.clips : t.playlists[(size_t) i].clips;
                const auto& midi = (t.playlists.empty() || isPlaying) ? t.midiClips : t.playlists[(size_t) i].midiClips;
                juce::int64 end = 0;
                for (const auto& c : clips) end = juce::jmax (end, c.end());
                for (const auto& mc : midi) end = juce::jmax (end, mc.end());
                list.add (object ({ { "name", names[i] }, { "playing", isPlaying }, { "clip_count", (int) clips.size() },
                                    { "midi_clip_count", (int) midi.size() },
                                    { "end_seconds", session.sampleRate > 0.0 ? (double) end / session.sampleRate : 0.0 } }));
            }
            return object ({ { "track", track }, { "playlists", juce::var (list) } });
        }
        if (name == "new_playlist")
        {
            const auto fromArg = a["from"].toString().trim().toLowerCase();
            const bool fromCurrent = fromArg.isEmpty() || fromArg == "current";
            if (! fromCurrent && fromArg != "empty") { error = "'from' must be \"current\" (a copy of the playing clips, the default) or \"empty\"."; return {}; }
            if (! editor.newPlaylist (track, a["name"].toString(), fromCurrent, error)) return {};
            return session.describe();
        }
        if (name == "switch_playlist")
        {
            if (! editor.switchPlaylist (track, a["name"].toString(), error)) return {};
            return session.describe();
        }
        if (name == "rename_playlist")
        {
            if (! editor.renamePlaylist (track, a["name"].toString(), a["new_name"].toString(), error)) return {};
            return session.describe();
        }
        if (name == "delete_playlist")
        {
            if (! editor.deletePlaylist (track, a["name"].toString(), error)) return {};
            return session.describe();
        }
        if (name == "promote_take")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            if (! editor.promoteTake (track, clip, error)) return {};
            return session.describe();
        }
        if (name == "set_clip_effects")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const auto* arr = a["plugins"].getArray();
            if (arr == nullptr) { error = "Give 'plugins': an array of plugin names or {plugin, state} objects ([] restores the original)."; return {}; }
            if (arr->size() > kMaxEffectsPerClip)
            { error = "A clip's chain takes at most " + juce::String (kMaxEffectsPerClip) + " plugins in one call ('plugins' has " + juce::String (arr->size()) + ")."; return {}; }
            std::vector<Editor::ClipEffectSpec> specs;
            for (const auto& p : *arr)
            {
                Editor::ClipEffectSpec spec;
                if (p.isString())
                    spec.plugin = p.toString().trim();
                else if (p.isObject())
                {
                    if (! p["plugin"].isString()) { error = "Each object in 'plugins' needs a 'plugin' name (string)."; return {}; }
                    spec.plugin = p["plugin"].toString().trim();
                    if (p.hasProperty ("state"))
                    {
                        if (! p["state"].isString() || ! spec.state.fromBase64Encoding (p["state"].toString().trim()) || spec.state.getSize() == 0)
                        { error = "The 'state' of '" + spec.plugin + "' must be the base64 text from get_plugin_state."; return {}; }
                    }
                }
                else { error = "Each entry in 'plugins' must be a plugin name or an object with 'plugin' and 'state'."; return {}; }
                if (spec.plugin.isEmpty()) { error = "A plugin in 'plugins' has no name."; return {}; }
                specs.push_back (std::move (spec));
            }
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return {};
            const auto folder = editor.clipEffectsFolder();
            Editor::ClipEffectsResult res;
            if (! editor.setClipEffects (track, clip, specs, folder, dryRun, res, error)) return {};
            if (dryRun)
            {
                juce::Array<juce::var> names;
                for (const auto& n : res.names) names.add (n);
                const juce::ScopedLock sl (session.lock);
                return object ({ { "track", track }, { "clip", clip }, { "dry_run", true }, { "plugins", juce::var (names) },
                                 { "output_samples", (juce::int64) res.samples }, { "output_seconds", session.sampleRate > 0.0 ? (double) res.samples / session.sampleRate : 0.0 } });
            }
            return session.describe();
        }
        if (name == "stretch_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const bool hasRatio = a.hasProperty ("ratio"), hasLength = a.hasProperty ("length_seconds");
            const bool hasFrom = a.hasProperty ("from_bpm"), hasTo = a.hasProperty ("to_bpm");
            const bool hasPitch = a.hasProperty ("pitch_semitones"), hasQuality = a.hasProperty ("quality");
            if (hasFrom != hasTo) { error = "'from_bpm' and 'to_bpm' go together: give both (the ratio is from_bpm / to_bpm)."; return {}; }
            const int forms = (int) hasRatio + (int) hasLength + (int) hasFrom;
            if (forms > 1) { error = "Give one length: 'ratio', 'length_seconds' or 'from_bpm' with 'to_bpm'; they cannot be combined."; return {}; }
            if (forms == 0 && ! hasPitch && ! hasQuality)
            { error = "Nothing to change: give a length ('ratio', 'length_seconds', or 'from_bpm' with 'to_bpm'), 'pitch_semitones' or 'quality'."; return {}; }
            Editor::StretchRequest req;
            double v = 0.0;
            if (hasRatio)
            {
                if (! finiteNumber (a["ratio"], v) || v <= 0.0) { error = "'ratio' must be a positive number (0.25 to 4; a clip twice as long is 2)."; return {}; }
                req.ratio = v;
            }
            if (hasLength)
            {
                if (! finiteNumber (a["length_seconds"], v) || v <= 0.0) { error = "'length_seconds' must be a positive number of seconds."; return {}; }
                req.lengthSeconds = v;
            }
            if (hasFrom)
            {
                double from = 0.0, to = 0.0;
                if (! finiteNumber (a["from_bpm"], from) || ! finiteNumber (a["to_bpm"], to) || from <= 0.0 || to <= 0.0)
                { error = "'from_bpm' and 'to_bpm' must be positive numbers."; return {}; }
                req.fromBpm = from;
                req.toBpm = to;
            }
            if (hasPitch)
            {
                if (! finiteNumber (a["pitch_semitones"], v) || v < -24.0 || v > 24.0) { error = "'pitch_semitones' must be a number from -24 to +24."; return {}; }
                req.pitch = v;
            }
            if (hasQuality)
            {
                if (! a["quality"].isString() || (a["quality"].toString() != "high" && a["quality"].toString() != "fast"))
                { error = "'quality' must be \"high\" or \"fast\"."; return {}; }
                req.fast = a["quality"].toString() == "fast";
            }
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return {};
            Editor::StretchOutcome out;
            if (! editor.stretchClipBy (track, clip, req, dryRun, out, error)) return {};
            const juce::ScopedLock sl (session.lock);
            const double rate = session.sampleRate;
            return object ({ { "track", track }, { "clip", clip }, { "dry_run", dryRun },
                             { "length_before_samples", (juce::int64) out.result.lengthBefore }, { "length_before_seconds", (double) out.result.lengthBefore / rate },
                             { "length_after_samples", (juce::int64) out.result.lengthAfter }, { "length_after_seconds", (double) out.result.lengthAfter / rate },
                             { "ratio", out.result.ratio }, { "pitch_semitones", out.pitch }, { "quality", out.fast ? "fast" : "high" } });
        }
        if (name == "detect_transients")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            double sensitivity = 0.5;
            if (! numberArg (a, "sensitivity", sensitivity, error)) return {};
            if (sensitivity < 0.0 || sensitivity > 1.0) { error = "'sensitivity' must be a number from 0 to 1 (0.5 by default)."; return {}; }
            std::vector<juce::int64> at;
            if (! editor.transientsOf (track, clip, sensitivity, at, error)) return {};
            const juce::ScopedLock sl (session.lock);
            juce::Array<juce::var> list;
            for (const auto s : at)
                list.add (placeAt (session.tempo, s));
            return object ({ { "track", track }, { "clip", clip }, { "sensitivity", sensitivity }, { "count", (int) at.size() }, { "transients", list } });
        }
        if (name == "strip_silence")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            Editor::SilenceParams p;
            if (! numberArg (a, "threshold_db", p.thresholdDb, error) || ! numberArg (a, "min_silence_ms", p.minSilenceMs, error)
                || ! numberArg (a, "pad_ms", p.padMs, error) || ! numberArg (a, "fade_ms", p.fadeMs, error))
                return {};
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return {};
            Editor::SilenceResult res;
            if (! editor.stripSilence (track, clip, p, dryRun, res, error)) return {};
            const juce::ScopedLock sl (session.lock);
            juce::Array<juce::var> regions;
            for (const auto& r : res.regions)
                regions.add (object ({ { "from", placeAt (session.tempo, res.start + r.start) }, { "to", placeAt (session.tempo, res.start + r.end) } }));
            return object ({ { "track", track }, { "clip", clip }, { "dry_run", dryRun }, { "nothing_to_cut", res.nothingToCut },
                             { "regions", regions }, { "clips", (int) session.tracks[(size_t) track]->clips.size() } });
        }
        if (name == "conform_to_tempo")
        {
            Grid grid = Grid::Quarter;
            {
                const juce::ScopedLock sl (session.lock);
                grid = session.grid;
            }
            if (a.hasProperty ("grid"))
            {
                bool found = false;
                for (const Grid g : kGrids)
                    if (a["grid"].isString() && a["grid"].toString() == gridName (g)) { grid = g; found = true; }
                if (! found) { error = "'grid' must be one of: \"1 bar\", \"1/2\", \"1/4\", \"1/8\", \"1/16\", \"1/32\"."; return {}; }
            }
            double sensitivity = 0.5;
            if (! numberArg (a, "sensitivity", sensitivity, error)) return {};
            if (sensitivity < 0.0 || sensitivity > 1.0) { error = "'sensitivity' must be a number from 0 to 1 (0.5 by default)."; return {}; }
            bool dryRun = false;
            if (! dryRunArg (a, dryRun, error)) return {};
            std::vector<Editor::ConformClip> plans;
            if (! editor.conformToTempo (track, grid, sensitivity, dryRun, plans, error)) return {};
            const juce::ScopedLock sl (session.lock);
            juce::Array<juce::var> clips;
            for (const auto& p : plans)
            {
                juce::Array<juce::var> moves, skipped;
                for (const auto& m : p.moves)
                    moves.add (object ({ { "from", placeAt (session.tempo, m.from) }, { "to", placeAt (session.tempo, m.to) } }));
                for (const auto& s : p.skipped)
                    skipped.add (object ({ { "at", placeAt (session.tempo, s.at) }, { "reason", s.why } }));
                const juce::var moved = p.clipMoved ? object ({ { "from", placeAt (session.tempo, p.clipFrom) }, { "to", placeAt (session.tempo, p.clipTo) } }) : juce::var();
                clips.add (object ({ { "clip", p.clip }, { "moved", moved }, { "moves", moves }, { "skipped", skipped }, { "ratio", p.params.ratio } }));
            }
            return object ({ { "track", track }, { "grid", gridName (grid) }, { "sensitivity", sensitivity }, { "dry_run", dryRun }, { "clips", clips } });
        }
        if (name == "split_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const auto at = position (a, "at", error);
            if (! at) return {};
            if (! editor.splitClip (track, clip, *at, error).valid()) return {};
            return session.describe();
        }
        if (name == "trim_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            const bool hasStart = a.hasProperty ("start_seconds") || a.hasProperty ("start_beats");
            const bool hasEnd = a.hasProperty ("end_seconds") || a.hasProperty ("end_beats");
            if (! hasStart && ! hasEnd) { error = "Give the new 'start_seconds' or 'start_beats', or 'end_seconds' or 'end_beats' (or both)."; return {}; }
            std::optional<juce::int64> start, end;
            if (hasStart)
            {
                start = position (a, "start", error);
                if (! start) return {};
            }
            if (hasEnd)
            {
                end = position (a, "end", error);
                if (! end) return {};
            }
            bool midi = false;
            if (! clipIsMidi (track, a, false, midi, error)) return {};
            if (midi) return trimMidiClip (track, clip, start, end, error) ? session.describe() : juce::var();
            Gesture g (editor, "Trim clip");
            juce::int64 oldEnd = 0;
            {
                // the two edges are checked together before either moves: each trim alone clamps to the other edge as it is now
                const juce::ScopedLock sl (session.lock);
                const auto& clips = session.tracks[(size_t) track]->clips;
                if (! juce::isPositiveAndBelow (clip, (int) clips.size())) { error = "No clip " + juce::String (clip) + " on track " + juce::String (track); return {}; }
                const auto& c = clips[(size_t) clip];
                oldEnd = c.end();
                const juce::int64 first = juce::jmax ((juce::int64) 0, c.start - c.offset);
                const juce::int64 last = c.audio != nullptr ? c.start - c.offset + c.audio->getNumSamples() : std::numeric_limits<juce::int64>::max();
                const juce::int64 newStart = start ? juce::jmax (first, *start) : c.start;
                const juce::int64 newEnd = end ? juce::jmin (last, *end) : oldEnd;
                if (newStart >= newEnd)
                {
                    const auto at = [this] (juce::int64 sample) { return juce::String ((double) sample / (session.sampleRate > 0.0 ? session.sampleRate : 48000.0), 3) + " s"; };
                    error = "The start (" + at (newStart) + ") must be before the clip's end (" + at (newEnd) + ")"
                            + (end && *end > last ? juce::String (": the clip's audio ends there.") : end ? juce::String (".") : juce::String (": give a later end too."));
                    return {};
                }
            }
            // a start past the present end needs the new end first; the other way round the start goes first, as an end before it would clamp
            const bool endFirst = start && end && *start >= oldEnd;
            if (endFirst && ! editor.trimEnd (track, clip, *end, error)) return {};
            if (start && ! editor.trimStart (track, clip, *start, error))
            {
                juce::String ignored;
                if (endFirst) editor.trimEnd (track, clip, oldEnd, ignored); // the end only grew, so this is the clip as it was
                return {};
            }
            if (end && ! endFirst && ! editor.trimEnd (track, clip, *end, error)) return {};
            return session.describe();
        }
        if (name == "delete_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            bool ripple = false, dryRun = false;
            std::vector<int> rippleTracks;
            bool midi = false;
            if (! clipIsMidi (track, a, false, midi, error)) return {};
            if (midi)
            {
                if (a.hasProperty ("ripple") || a.hasProperty ("ripple_tracks")) { error = midiRippleError(); return {}; }
                if (! dryRunArg (a, dryRun, error)) return {};
                if (dryRun) return genericDryRun (name, a, error);
                return editor.deleteMidiClip (track, clip, error) ? session.describe() : juce::var();
            }
            if (! rippleArgs (a, ripple, rippleTracks, dryRun, error)) return {};
            if (ripple)
            {
                std::vector<Editor::RippleMove> moves;
                if (! editor.rippleDeleteClip (track, clip, rippleTracks, dryRun, moves, error)) return {};
                return rippleResult (moves, dryRun);
            }
            return editor.deleteClip (track, clip, error) ? session.describe() : juce::var();
        }
        if (name == "set_clip")
        {
            const int clip = indexArg (a, "clip", error);
            if (clip < 0) return {};
            // a MIDI track's clips are MIDI clips: they take 'lock', 'mute' and 'name' (add_notes, transform_notes and delete_notes edit the notes)
            bool midi = false;
            if (! clipIsMidi (track, a, true, midi, error)) return {};
            if (midi)
            {
                if (! (a.hasProperty ("lock") || a.hasProperty ("mute") || a.hasProperty ("name")) || a.hasProperty ("gain_db") || a.hasProperty ("fade_in_seconds")
                    || a.hasProperty ("fade_out_seconds") || a.hasProperty ("gain_envelope") || a.hasProperty ("layer"))
                { error = "A MIDI clip takes only 'lock', 'mute' and 'name' here: gain, fades and layer belong to audio clips, and transform_notes changes the velocity of its notes."; return {}; }
                if (a.hasProperty ("lock") && ! lockArg (a["lock"], error)) return {};
                if (a.hasProperty ("mute") && ! a["mute"].isBool()) { error = "'mute' must be true or false."; return {}; }
                if (a.hasProperty ("name") && a["name"].toString().trim().isEmpty()) { error = "The name is empty."; return {}; }
                Gesture g (editor, "MIDI clip settings");
                if (a.hasProperty ("lock") && ! editor.setMidiClipLock (track, clip, a["lock"].toString() == "beats", error)) return {};
                if (a.hasProperty ("mute") && ! editor.setMidiClipMute (track, clip, (bool) a["mute"], error)) return {};
                if (a.hasProperty ("name") && ! editor.renameMidiClip (track, clip, a["name"].toString(), error)) return {};
                return session.describe();
            }
            const bool given = a.hasProperty ("gain_db") || a.hasProperty ("fade_in_seconds") || a.hasProperty ("fade_out_seconds")
                               || a.hasProperty ("mute") || a.hasProperty ("name") || a.hasProperty ("gain_envelope") || a.hasProperty ("layer")
                               || a.hasProperty ("lock");
            if (! given) { error = "Give at least one of 'gain_db', 'fade_in_seconds', 'fade_out_seconds', 'mute', 'name', 'gain_envelope', 'layer' or 'lock'."; return {}; }
            if (a.hasProperty ("lock") && (! a["lock"].isString() || (a["lock"].toString() != "beats" && a["lock"].toString() != "samples")))
            { error = "'lock' must be 'beats' or 'samples'."; return {}; }
            if (a.hasProperty ("layer") && (! a["layer"].isString() || (a["layer"].toString() != "top" && a["layer"].toString() != "bottom")))
            { error = "'layer' must be 'top' or 'bottom'."; return {}; }
            double gainDb = 0.0;
            if (a.hasProperty ("gain_db") && (! finiteNumber (a["gain_db"], gainDb) || ! std::isfinite ((float) gainDb)))
            { error = "'gain_db' must be a finite number."; return {}; }
            if (a.hasProperty ("mute") && ! a["mute"].isBool())
            { error = "'mute' must be true or false."; return {}; }
            if (a.hasProperty ("name") && a["name"].toString().trim().isEmpty()) { error = "The name is empty."; return {}; }

            // every value is read and checked before anything changes
            std::optional<juce::int64> fadeIn, fadeOut;
            if (a.hasProperty ("fade_in_seconds"))
            {
                fadeIn = samplesOf (a, "fade_in_seconds", false, error);
                if (! fadeIn) return {};
            }
            if (a.hasProperty ("fade_out_seconds"))
            {
                fadeOut = samplesOf (a, "fade_out_seconds", false, error);
                if (! fadeOut) return {};
            }
            // the gain line: [seconds from the clip's start, dB] pairs, turned into source samples (the frame `offset` counts in) below
            std::vector<std::pair<double, double>> envelope;
            if (a.hasProperty ("gain_envelope"))
            {
                const auto& points = a["gain_envelope"];
                if (! points.isArray()) { error = "'gain_envelope' must be an array of [seconds, db] pairs ([] clears it)."; return {}; }
                const int count = points.getArray()->size();
                for (int i = 0; i < count; ++i)
                {
                    const auto& p = points[i];
                    double sec = 0.0, db = 0.0;
                    if (! p.isArray() || p.getArray()->size() != 2 || ! finiteNumber (p[0], sec) || ! finiteNumber (p[1], db))
                    { error = "gain_envelope point " + juce::String (i) + " must be [seconds, db], two numbers."; return {}; }
                    if (sec < 0.0) { error = "gain_envelope point " + juce::String (i) + " is before the clip's start (seconds must be 0 or more)."; return {}; }
                    if (db < -60.0 || db > 12.0) { error = "gain_envelope point " + juce::String (i) + ": db must be -60 to +12 (got " + juce::String (db) + ")."; return {}; }
                    envelope.push_back ({ sec, db });
                }
            }

            juce::int64 currentIn = 0, currentOut = 0;
            std::vector<std::pair<juce::int64, float>> envelopeSamples;
            {
                const juce::ScopedLock sl (session.lock);
                const auto& clips = session.tracks[(size_t) track]->clips;
                if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
                {
                    error = "No clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")";
                    return {};
                }
                const auto& c = clips[(size_t) clip];
                currentIn = c.fadeIn;
                currentOut = c.fadeOut;
                if (a.hasProperty ("gain_envelope"))
                {
                    if (session.sampleRate <= 0.0) { error = "The session has no sample rate yet, so no gain point can be placed: add a track first."; return {}; }
                    const double clipSeconds = (double) c.length / session.sampleRate;
                    for (size_t i = 0; i < envelope.size(); ++i)
                    {
                        if (envelope[i].first > clipSeconds + 1e-9)
                        {
                            error = "gain_envelope point " + juce::String ((int) i) + " is at " + juce::String (envelope[i].first)
                                    + " s, after the clip's end (" + juce::String (clipSeconds) + " s).";
                            return {};
                        }
                        const auto at = c.offset + (juce::int64) std::llround (envelope[i].first * session.sampleRate);
                        envelopeSamples.push_back ({ at, (float) envelope[i].second });
                    }
                }
            }

            Gesture g (editor, "Clip settings");
            if (a.hasProperty ("lock") && ! editor.setClipLock (track, clip, a["lock"].toString() == "beats", error)) return {};
            if (a.hasProperty ("gain_db") && ! editor.setClipGain (track, clip, (float) gainDb, error)) return {};
            if ((fadeIn || fadeOut) && ! editor.setClipFades (track, clip, fadeIn ? *fadeIn : currentIn, fadeOut ? *fadeOut : currentOut, error)) return {};
            if (a.hasProperty ("mute") && ! editor.setClipMute (track, clip, (bool) a["mute"], error)) return {};
            if (a.hasProperty ("name") && ! editor.renameClip (track, clip, a["name"].toString(), error)) return {};
            if (a.hasProperty ("gain_envelope"))
            {
                if (! editor.clearClipGain (track, clip, error)) return {};
                for (const auto& p : envelopeSamples)
                    if (editor.addClipGainPoint (track, clip, p.first, p.second, error) < 0) return {};
            }
            if (a.hasProperty ("layer"))
            {
                const bool top = a["layer"].toString() == "top";
                if (! (top ? editor.raiseClipToTop (track, clip, error) : editor.lowerClipToBottom (track, clip, error))) return {};
            }
            return session.describe();
        }
        if (name == "add_plugin")
        {
            if (! a["plugin"].isString() || a["plugin"].toString().trim().isEmpty())
            { error = "Give 'plugin' (plugin name)."; return {}; }
            int pos = -1;
            if (a.hasProperty ("position"))
            {
                pos = indexArg (a, "position", error);
                if (pos < 0) return {};
            }
            bool post = false;
            if (a.hasProperty ("point") && ! parsePoint (a["point"], post, error)) return {};
            if (post && isMaster) { error = masterPointError(); return {}; }
            std::optional<int> scTrack;
            if (a.hasProperty ("sidechainTrack") && ! a["sidechainTrack"].isVoid())
            {
                int sc = -1;
                if (wholeNumber (a["sidechainTrack"], sc))
                {
                    if (sc < -1) { error = "'sidechainTrack' must be -1 or a valid track index."; return {}; }
                    scTrack = sc;
                }
                else if (a["sidechainTrack"].isString() && (a["sidechainTrack"].toString().trim() == "-1" || a["sidechainTrack"].toString().trim().equalsIgnoreCase ("none")))
                {
                    scTrack = -1;
                }
                else
                {
                    sc = session.findTrack (a["sidechainTrack"], error);
                    if (sc < 0) return {};
                    scTrack = sc;
                }
                if (isMaster && *scTrack >= 0)
                { error = "Master bus plugins cannot have a sidechain track."; return {}; }
                if (! isMaster && ! session.canSidechainTrack (track, *scTrack, error))
                    return {};
            }
            // the sidechain is set by the same insert, so a plugin without a sidechain input is refused with nothing added
            const bool ok = isMaster ? editor.addMasterPlugin (a["plugin"].toString(), pos, error)
                                     : editor.addPlugin (track, a["plugin"].toString(), pos, error, post, scTrack ? *scTrack : -1);
            if (! ok) return {};
            return session.describe();
        }
        if (name == "set_chain")
        {
            const auto* arr = a["plugins"].getArray();
            if (arr == nullptr) { error = "Give 'plugins' (an array of plugin names, or [] to clear the chain)."; return {}; }
            if (arr->size() > kMaxPluginsPerChain)
            { error = "A chain takes at most " + juce::String (kMaxPluginsPerChain) + " plugins in one call ('plugins' has " + juce::String (arr->size()) + ")."; return {}; }
            juce::StringArray plugins;
            for (const auto& p : *arr)
            {
                if (! p.isString()) { error = "Each entry in 'plugins' must be a plugin name (string)."; return {}; }
                plugins.add (p.toString());
            }
            const bool ok = isMaster ? editor.setMasterChain (plugins, error)
                                     : editor.setChain (track, plugins, error);
            if (! ok) return {};
            return session.describe();
        }
        if (name == "move_plugin")
        {
            const int from = indexArg (a, "from", error);
            if (from < 0) return {};
            const int to = indexArg (a, "to", error);
            if (to < 0) return {};
            const bool ok = isMaster ? editor.moveMasterPlugin (from, to, error)
                                     : editor.movePlugin (track, from, to, error);
            return ok ? session.describe() : juce::var();
        }

        auto isInstrumentSlotArg = [] (const juce::var& v) -> bool
        {
            int n = 0;
            if (wholeNumber (v, n))
                return n == -1;
            if (v.isString())
            {
                const auto s = v.toString().trim();
                return s == "-1" || s.equalsIgnoreCase ("instrument") || s.equalsIgnoreCase ("inst");
            }
            return false;
        };
        const bool isInstrumentSlot = isInstrumentSlotArg (a["slot"]);
        if (name == "set_plugin_point" && isMaster)
        {
            error = masterPointError();
            return {};
        }
        if (isInstrumentSlot && isMaster)
        {
            error = "Master bus has no track instrument.";
            return {};
        }
        const int slot = isInstrumentSlot ? -1
                       : isMaster         ? findSlotInChain (session.masterChain, a["slot"], "on the master bus", error)
                                          : findSlot (track, a["slot"], error);
        if (! isInstrumentSlot && slot < 0) return {};
        if (name == "remove_plugin")
        {
            int lanesRemoved = 0;
            const bool ok = isInstrumentSlot ? editor.removeTrackInstrument (track, error, &lanesRemoved)
                          : isMaster         ? editor.removeMasterPlugin (slot, error)
                                             : editor.removePlugin (track, slot, error);
            if (! ok) return {};
            auto d = session.describe();
            if (isInstrumentSlot) d.getDynamicObject()->setProperty ("automation_lanes_removed", lanesRemoved);
            return d;
        }
        if (name == "bypass_plugin")
        {
            if (! a.hasProperty ("bypass") || ! a["bypass"].isBool()) { error = "Give 'bypass' (true or false)."; return {}; }
            const bool ok = isInstrumentSlot ? editor.bypassTrackInstrument (track, (bool) a["bypass"], error)
                          : isMaster         ? editor.bypassMasterPlugin (slot, (bool) a["bypass"], error)
                                             : editor.bypassPlugin (track, slot, (bool) a["bypass"], error);
            return ok ? session.describe() : juce::var();
        }
        if (name == "set_plugin_point")
        {
            if (isInstrumentSlot) { error = "A track instrument always runs before the fader."; return {}; }
            bool post = false;
            if (! parsePoint (a["point"], post, error)) return {};
            return editor.setPluginPoint (track, slot, post, error) ? session.describe() : juce::var();
        }
        if (name == "set_plugin_wet")
        {
            if (isInstrumentSlot)
            {
                error = "Track instrument does not support wet/dry or sidechain.";
                return {};
            }
            const bool hasWet = a.hasProperty ("wet");
            const bool hasSc = a.hasProperty ("sidechainTrack") && ! a["sidechainTrack"].isVoid();
            if (! hasWet && ! hasSc)
            {
                error = "Give 'wet' (a finite number 0.0 .. 1.0) or 'sidechainTrack'.";
                return {};
            }
            double wet = 1.0;
            if (hasWet && (! finiteNumber (a["wet"], wet) || ! std::isfinite ((float) wet) || wet < 0.0 || wet > 1.0))
            {
                error = "Give 'wet' (a finite number 0.0 .. 1.0).";
                return {};
            }
            std::optional<int> scTrack;
            if (hasSc)
            {
                int sc = -1;
                if (wholeNumber (a["sidechainTrack"], sc))
                {
                    if (sc < -1) { error = "'sidechainTrack' must be -1 or a valid track index."; return {}; }
                    scTrack = sc;
                }
                else if (a["sidechainTrack"].isString() && (a["sidechainTrack"].toString().trim() == "-1" || a["sidechainTrack"].toString().trim().equalsIgnoreCase ("none")))
                {
                    scTrack = -1;
                }
                else
                {
                    sc = session.findTrack (a["sidechainTrack"], error);
                    if (sc < 0) return {};
                    scTrack = sc;
                }
                if (isMaster && *scTrack >= 0)
                { error = "Master bus plugins cannot have a sidechain track."; return {}; }
                if (! isMaster && ! session.canSidechainTrack (track, *scTrack, error))
                    return {};
            }
            // a refused sidechain is checked before the wet is set, so the call changes nothing
            if (scTrack && ! isMaster && ! session.checkSidechainRoute (track, slot, *scTrack, error))
                return {};
            if (hasWet && ! editor.setPluginWet (isMaster ? -2 : track, slot, (float) wet, error))
                return {};
            if (scTrack && ! isMaster && ! editor.setSlotSidechain (track, slot, *scTrack, error))
                return {};
            return session.describe();
        }
        if (name == "route_sidechain")
        {
            if (isMaster) { error = "Master bus plugins cannot have a sidechain track."; return {}; }
            if (isInstrumentSlot) { error = "Track instrument does not support wet/dry or sidechain."; return {}; }
            if (! a.hasProperty ("source")) { error = "Give 'source' (a track number or name, or \"none\")."; return {}; }
            int sc = -1;
            if (wholeNumber (a["source"], sc))
            {
                if (sc < -1) { error = "'source' must be -1 (none) or a valid track index."; return {}; }
            }
            else if (a["source"].isString() && (a["source"].toString().trim() == "-1" || a["source"].toString().trim().equalsIgnoreCase ("none")))
            {
                sc = -1;
            }
            else
            {
                sc = session.findTrack (a["source"], error);
                if (sc < 0) return {};
            }
            if (! session.canSidechainTrack (track, sc, error)) return {};
            if (! editor.setSlotSidechain (track, slot, sc, error)) return {};
            return session.describe();
        }

        // What these tools do to the arguments is decoded first, outside the lock below (base64 text and a preset name are the
        // caller's, not the session's), with the reasons unchanged.
        juce::MemoryBlock stateFromArg;
        if (name == "set_plugin_state")
        {
            const auto text = a["state"].toString().trim();
            if (text.isEmpty() || ! stateFromArg.fromBase64Encoding (text) || stateFromArg.getSize() == 0)
            {
                error = "Give 'state' as the base64 text from get_plugin_state.";
                return {};
            }
        }
        juce::String wantedPreset;
        if (name == "load_preset" && ! nameOrIndexArg (a["preset"], wantedPreset, error, "Give 'preset' (name or number from list_presets)."))
            return {};
        if (name == "load_preset" && a.hasProperty ("user") && ! a["user"].isBool()) { error = "'user' must be true or false."; return {}; }

        // The instance belongs to the session: anything that reads or changes one, and the dirty flag, holds its lock, as every
        // other chain change does (one Session, three users). This is the message-thread path JUCE expects a plugin to be touched
        // from; the audio callback only tries the lock and goes silent for a block, so the hold here is a momentary one.
        // set_plugin_state and load_preset are undo steps: the project is read before the lock and the step is recorded after the lock is let go
        // (this object is made before `sl`, so it ends after it)
        struct PluginEditStep
        {
            Editor& ed;
            std::shared_ptr<juce::XmlElement> before;
            juce::String label;
            bool changed = false;
            ~PluginEditStep() { if (changed && before != nullptr) ed.recordPluginEdit (std::move (before), label); }
        } pluginStep { editor, (name == "set_plugin_state" || name == "load_preset") ? editor.capturePluginEdit() : nullptr, name == "load_preset" ? "Load preset" : "Set plugin state" };
        const juce::ScopedLock sl (session.lock);
        juce::AudioPluginInstance* instance = nullptr;
        if (isInstrumentSlot)
        {
            if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()) || session.tracks[(size_t) track]->instrument == nullptr)
            {
                error = "No instrument on track " + juce::String (track) + ".";
                return {};
            }
            instance = session.tracks[(size_t) track]->instrument->instance.get();
        }
        else
        {
            const auto& chain = isMaster ? session.masterChain : session.tracks[(size_t) track]->chain;
            if (! juce::isPositiveAndBelow (slot, (int) chain.size())) { error = "No plugin " + juce::String (slot) + (isMaster ? " on the master bus." : " on that track."); return {}; }
            instance = chain[(size_t) slot]->instance.get();
        }
        if (instance == nullptr) { error = "That plugin is not installed on this machine, so it has no settings to read or change."; return {}; }
        if (name == "list_parameters")
        {
            const auto query = a["query"].toString();
            const bool changedOnly = a.hasProperty ("changed_only") && a["changed_only"].isBool() && (bool) a["changed_only"];
            return parameters (*instance, query, changedOnly);
        }
        if (name == "set_parameter")
            return setParameter (*instance, a, error);
        if (name == "get_plugin_state")
        {
            juce::MemoryBlock state;
            instance->getStateInformation (state);
            return object ({ { "plugin", instance->getName() }, { "bytes", (int) state.getSize() }, { "state", state.toBase64Encoding() } });
        }
        if (name == "set_plugin_state")
        {
            session.dirty = true;
            instance->setStateInformation (stateFromArg.getData(), (int) stateFromArg.getSize());
            pluginStep.changed = true;
            return parameters (*instance);
        }
        if (name == "list_presets")
        {
            juce::Array<juce::var> list;
            for (int i = 0; i < instance->getNumPrograms(); ++i)
                list.add (object ({ { "index", i }, { "name", instance->getProgramName (i) } }));
            const auto profile = profiles::profileFor (instance->getName());
            juce::Array<juce::var> buses;
            for (int i = 0; i < instance->getBusCount (false); ++i)
                buses.add (object ({ { "output", i }, { "channels", instance->getChannelCountOfBus (false, i) } }));
            juce::Array<juce::var> own;
            if (const auto files = userPresetsOf (*instance))
                for (const auto& presetName : files->names()) own.add (presetName);
            return object ({ { "current", instance->getCurrentProgram() }, { "presets", list }, { "user_presets", own }, { "kind", profiles::kindName (profile.kind) },
                             { "output_buses", buses }, { "state_bytes_hint", "get_plugin_state gives the full state" },
                             { "how_to_choose_a_sound", list.isEmpty() ? juce::String (profile.note).isEmpty() ? juce::String ("This plugin lists no presets to the host: choose in its own window, then get_plugin_state keeps the result.") : juce::String (profile.note) : juce::String() } });
        }
        if (name == "load_preset")
        {
            const bool anyKind = ! a.hasProperty ("user"), factory = anyKind || ! (bool) a["user"], own = anyKind || (bool) a["user"];
            int found = -1;
            for (int i = 0; factory && i < instance->getNumPrograms() && found < 0; ++i)
                if (instance->getProgramName (i).equalsIgnoreCase (wantedPreset)) found = i;
            if (found < 0 && own)
                if (const auto files = userPresetsOf (*instance))
                    for (const auto& presetName : files->names())
                        if (presetName.equalsIgnoreCase (wantedPreset))
                        {
                            const auto values = files->valuesOf (presetName);
                            if (! values) { error = "The preset '" + presetName + "' cannot be read: its file is gone or damaged."; return {}; }
                            auto answer = loadUserPreset (*instance, *values, presetName, error);
                            if (error.isNotEmpty()) return {};
                            session.dirty = true;
                            pluginStep.changed = true;
                            return answer;
                        }
            if (found < 0 && factory)
                if (const auto idx = parseNonNegativeInt (wantedPreset))
                    found = *idx;
            if (! juce::isPositiveAndBelow (found, instance->getNumPrograms())) { error = "No preset '" + wantedPreset + "' (see list_presets)."; return {}; }
            session.dirty = true;
            instance->setCurrentProgram (found);
            pluginStep.changed = true;
            return parameters (*instance);
        }
        error = "Unknown tool '" + name + "'.";
        return {};
    }

    juce::var trackOrder() const
    {
        const juce::ScopedLock sl (session.lock);
        juce::Array<juce::var> order;
        for (int i = 0; i < (int) session.tracks.size(); ++i)
            order.add (object ({ { "index", i }, { "name", session.tracks[(size_t) i]->name } }));
        return juce::var (order);
    }

    // Read from its file, without making the plugins. A chain that was never saved is an empty one.
    juce::var monitorChain (juce::String& error) const
    {
        const auto file = settingsFile != juce::File() ? Settings::monitorFile (settingsFile) : juce::File();
        std::vector<Session::SavedMonitorPlugin> plugins;
        bool bypassed = false;
        if (! Session::readMonitorFile (file, plugins, bypassed, error)) return {};
        juce::Array<juce::var> list;
        for (const auto& p : plugins)
            list.add (object ({ { "index", list.size() }, { "plugin", p.plugin }, { "bypass", p.bypass }, { "wet", (double) p.wet } }));
        return object ({ { "file", file.getFullPathName() }, { "saved", file.existsAsFile() }, { "bypass", bypassed }, { "plugins", juce::var (list) } });
    }

    // The files of the presets the user saved in this plugin: none for one that is not of the suite, which keeps its own elsewhere (its name could also be no folder's name).
    static std::optional<ui::PresetFiles> userPresetsOf (const juce::AudioPluginInstance& instance)
    {
        const auto product = instance.getName();
        if (product.isEmpty() || juce::File::createLegalFileName (product) != product) return {};
        ui::PresetFiles files (product);
        if (! files.folder().isDirectory()) return {};
        return files;
    }

    // Sets what the preset's file holds, each parameter once. A file names a parameter by the id the plugin gave it; a host sees that id, or the number the VST3 and AU
    // wrappers make of it. What the file does not hold stays: the plugin leaves some controls out on purpose, and the file does not say which.
    juce::var loadUserPreset (juce::AudioPluginInstance& instance, const std::map<juce::String, float>& values, const juce::String& presetName, juce::String& error)
    {
        std::vector<std::pair<juce::AudioProcessorParameter*, float>> writes;
        juce::Array<juce::var> left;
        for (auto* p : instance.getParameters())
        {
            const auto id = idOf (*p);
            const auto found = std::find_if (values.begin(), values.end(), [&id] (const auto& v)
                                             { return v.first == id || juce::String (juce::VST3ClientExtensions::convertJuceParameterId (v.first)) == id; });
            if (found != values.end()) writes.emplace_back (p, found->second);
            else left.add (p->getName (64));
        }
        if (writes.empty()) { error = "The preset '" + presetName + "' holds no setting this plugin has. Nothing was changed."; return {}; }
        for (auto& [p, value] : writes)
        {
            if (std::abs (p->getValue() - value) <= 1.0e-7f) continue;
            p->beginChangeGesture();
            p->setValueNotifyingHost (value);
            p->endChangeGesture();
        }
        auto answer = parameters (instance);
        answer.getDynamicObject()->setProperty ("user_preset", presetName);
        answer.getDynamicObject()->setProperty ("not_in_preset", left);
        return answer;
    }

    static bool parsePoint (const juce::var& v, bool& post, juce::String& error)
    {
        if (v.isString() && (v.toString() == "pre" || v.toString() == "post"))
        {
            post = v.toString() == "post";
            return true;
        }
        error = "'point' must be \"pre\" or \"post\".";
        return false;
    }

    static juce::String masterPointError()
    {
        return "The master chain has no insert point: it runs on the sum of the tracks, always before the master fader.";
    }

    // The tools a batch refuses: they write files (an export, a render, a freeze, the rendered audio of clip effects), open or save a project, or move the undo history, none of which a rollback could undo.
    static bool batchable (const juce::String& toolName, const juce::var& args)
    {
        static const char* const refused[] = { "import_session", "new_project", "open_project", "new_from_template", "save_project", "render_stems", "export_mix", "export_midi",
                                               "analyze_audio", "get_engine_stats", "set_clip_effects", "save_snapshot", "restore_snapshot", "delete_snapshot", "set_template_folder", "set_export_profile", "set_journal_file", "replay_journal", "undo", "redo", "batch" };
        for (const char* r : refused)
            if (toolName == r) return false;
        if (listen::Tools::handles (toolName)) return false;   // each renders the song or a plugin: a batch is for edits
        if (toolName == "set_track" && args.isObject() && args.hasProperty ("frozen")) return false; // freezing writes a file
        return true;
    }

    static bool finiteNumber (const juce::var& v, double& out) noexcept
    {
        if (! (v.isInt() || v.isInt64() || v.isDouble()))
            return false;
        out = (double) v;
        return std::isfinite (out);
    }

    static bool wholeNumber (const juce::var& v, int& out) noexcept
    {
        if (v.isInt()) { out = (int) v; return true; }
        if (v.isInt64())
        {
            const auto n = (juce::int64) v;
            if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) return false;
            out = (int) n;
            return true;
        }
        if (v.isDouble())
        {
            const double d = (double) v;
            if (! std::isfinite (d) || std::trunc (d) != d
                || d < (double) std::numeric_limits<int>::min() || d > (double) std::numeric_limits<int>::max())
                return false;
            out = (int) d;
            return true;
        }
        return false;
    }

    static bool nameOrIndexArg (const juce::var& v, juce::String& out, juce::String& error, const char* prompt)
    {
        if (v.isString())
        {
            out = v.toString().trim();
            if (out.isNotEmpty())
                return true;
            error = prompt;
            return false;
        }
        if (v.isInt() || v.isInt64())
        {
            const juce::int64 n = (juce::int64) v;
            if (n < 0 || n > (juce::int64) std::numeric_limits<int>::max())
            {
                error = prompt;
                return false;
            }
            out = juce::String ((int) n);
            return true;
        }
        if (v.isDouble())
        {
            const double d = (double) v;
            if (! std::isfinite (d) || std::trunc (d) != d || d < 0.0 || d > (double) std::numeric_limits<int>::max())
            {
                error = prompt;
                return false;
            }
            out = juce::String ((int) d);
            return true;
        }
        error = prompt;
        return false;
    }

    static std::optional<int> parseNonNegativeInt (const juce::String& s)
    {
        if (s.isEmpty() || ! s.containsOnly ("0123456789")) return {};
        juce::int64 parsed = 0;
        for (int k = 0; k < s.length(); ++k)
        {
            const int d = (int) (s[k] - '0');
            if (parsed > (std::numeric_limits<int>::max() - d) / 10) return {};
            parsed = parsed * 10 + d;
        }
        return (int) parsed;
    }

    // A number from 0 given as `key`, or -1 with the reason (missing, not a number, or negative).
    // The ripple arguments of move_clip and delete_clip. `ripple_tracks` and `dry_run` are refused without `ripple`, so a call that asks for
    // them without it changes nothing and says why.
    bool rippleArgs (const juce::var& a, bool& ripple, std::vector<int>& tracks, bool& dryRun, juce::String& error) const
    {
        ripple = false;
        if (a.hasProperty ("ripple"))
        {
            if (! a["ripple"].isBool()) { error = "'ripple' must be true or false."; return false; }
            ripple = (bool) a["ripple"];
        }
        if (! dryRunArg (a, dryRun, error)) return false;
        if (! ripple && a.hasProperty ("ripple_tracks")) { error = "'ripple_tracks' needs 'ripple': true."; return false; }
        if (! ripple && a.hasProperty ("dry_run")) { error = "'dry_run' needs 'ripple': true (without ripple this tool has no dry run)."; return false; }
        if (! a.hasProperty ("ripple_tracks")) return true;
        const auto* arr = a["ripple_tracks"].getArray();
        if (arr == nullptr) { error = "Give 'ripple_tracks' as an array of track numbers or names (an empty array means the clip's own track)."; return false; }
        for (const auto& t : *arr)
        {
            const int i = session.findTrack (t, error);
            if (i < 0) return false;
            tracks.push_back (i);
        }
        return true;
    }

    static juce::String midiRippleError() { return "A MIDI clip takes no ripple: leave 'ripple' and 'ripple_tracks' out, and move the later clips with calls of their own (a batch makes them one undo step)."; }

    static bool lockArg (const juce::var& v, juce::String& error)
    {
        if (v.isString() && (v.toString() == "beats" || v.toString() == "samples")) return true;
        error = "'lock' must be 'beats' or 'samples'.";
        return false;
    }

    // Whether 'clip' counts the track's MIDI clips: as 'kind' says, else when the track holds no audio clip (a call for an audio clip on a
    // MIDI track means what it always did). `byTrack`: a MIDI track's clips are its MIDI clips whatever else it holds (set_clip).
    bool clipIsMidi (int track, const juce::var& a, bool byTrack, bool& midi, juce::String& error) const
    {
        if (a.hasProperty ("kind") && ! a["kind"].isVoid())
        {
            const auto kind = a["kind"].isString() ? a["kind"].toString() : juce::String();
            if (kind != "audio" && kind != "midi") { error = "'kind' must be \"audio\" or \"midi\"."; return false; }
            midi = kind == "midi";
            return true;
        }
        const juce::ScopedLock sl (session.lock);
        const auto& t = *session.tracks[(size_t) track];
        midi = (byTrack && t.isMidi) || (t.clips.empty() && (t.isMidi || ! t.midiClips.empty()));
        return true;
    }

    juce::var midiClipJson (int track, int clip) const
    {
        const juce::ScopedLock sl (session.lock);
        const auto& mc = session.tracks[(size_t) track]->midiClips[(size_t) clip];
        return object ({ { "track", track }, { "clip", clip }, { "kind", "midi" }, { "name", mc.name }, { "start", placeAt (session.tempo, mc.start) }, { "end", placeAt (session.tempo, mc.end()) },
                         { "note_count", (int) mc.notes.size() } });
    }

    juce::var addMidiClip (int track, const juce::var& a, juce::String& error)
    {
        juce::int64 start = 0, length = 0;
        if (a.hasProperty ("start_seconds") || a.hasProperty ("start_beats"))
        {
            const auto at = position (a, "start", error);
            if (! at) return {};
            start = *at;
        }
        if (a.hasProperty ("name") && ! a["name"].isString()) { error = "'name' must be text."; return {}; }
        const bool inBeats = a.hasProperty ("length_beats"), inSeconds = a.hasProperty ("length_seconds");
        if (inBeats && inSeconds) { error = "Give 'length_beats' or 'length_seconds', not both."; return {}; }
        if (inSeconds)
        {
            const auto n = samplesOf (a, "length_seconds", false, error);
            if (! n) return {};
            length = *n;
        }
        double beats = 0.0;
        if (inBeats && (! finiteNumber (a["length_beats"], beats) || beats <= 0.0 || beats > 1e7)) { error = "'length_beats' must be a number above 0 and at most 1e7."; return {}; }
        {
            const juce::ScopedLock sl (session.lock);
            const auto& t = *session.tracks[(size_t) track];
            if (! t.isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track: add one with add_track, kind 'midi'."; return {}; }
            if (t.frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a clip added to it would never be heard. Unfreeze it first."; return {}; }
            if (! inSeconds)
            {
                const double startBeats = session.tempo.samplesToBeats ((double) start);
                const double end = session.tempo.beatsToSamples (startBeats + (inBeats ? beats : session.tempo.beatsPerBarAt (startBeats)));
                if (! std::isfinite (end) || end > (double) kMaxSafeSample) { error = "The clip would end too far out."; return {}; }
                length = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (end) - start);
            }
        }
        if (length < 1) { error = "'length_seconds' must be more than 0."; return {}; }
        const auto made = editor.addMidiClip (track, start, length, a["name"].toString(), error);
        return made.valid() ? midiClipJson (track, made.clip) : juce::var();
    }

    // The two edges are checked together before either moves, as trim_clip does for an audio clip.
    bool trimMidiClip (int track, int clip, std::optional<juce::int64> start, std::optional<juce::int64> end, juce::String& error)
    {
        juce::int64 oldStart = 0;
        {
            const juce::ScopedLock sl (session.lock);
            const auto& clips = session.tracks[(size_t) track]->midiClips;
            if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
            { error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")"; return false; }
            const auto& mc = clips[(size_t) clip];
            oldStart = mc.start;
            juce::int64 newStart = mc.start, ticks = mc.beatTicks;
            if (start) session.placeStart (newStart, ticks, mc.beatLocked, *start);
            if (newStart >= (end ? *end : mc.end())) { error = end ? "The start must be before the end." : "The start must be before the clip's end: give a later end too."; return false; }
        }
        Gesture g (editor, "Trim MIDI clip");
        const auto setEnd = [&]
        {
            juce::int64 from = 0;
            {
                const juce::ScopedLock sl (session.lock);
                from = session.tracks[(size_t) track]->midiClips[(size_t) clip].start;
            }
            return editor.resizeMidiClip (track, clip, *end - from, error);
        };
        const bool endFirst = end && *end > oldStart; // an end at or before the present start needs the new start first
        if (endFirst && ! setEnd()) return false;
        if (start && ! editor.resizeMidiClipStart (track, clip, *start, error)) return false;
        return ! end || endFirst || setEnd();
    }

    static const char* curveName (AutoCurveType c) { return c == AutoCurveType::Step ? "step" : c == AutoCurveType::Smooth ? "smooth" : "linear"; }

    juce::var automationJson (int track, const juce::var& a, juce::String& error) const
    {
        const bool one = a.hasProperty ("target") && ! a["target"].isVoid();
        if (one && ! a["target"].isString()) { error = "'target' must be \"volume\", \"pan\" or \"plugin:<slot>:<param>\"."; return {}; }
        int offset = 0, limit = 500, laneOffset = 0;
        if (a.hasProperty ("offset") && (! wholeNumber (a["offset"], offset) || offset < 0)) { error = "'offset' must be a whole number from 0."; return {}; }
        if (offset > 0 && ! one) { error = "'offset' needs 'target': it counts the points of one lane."; return {}; }
        if (a.hasProperty ("limit") && (! wholeNumber (a["limit"], limit) || limit < 1 || limit > limits::kAutomationPointsListed))
        { error = "'limit' must be a whole number from 1 to " + juce::String (limits::kAutomationPointsListed) + "."; return {}; }
        if (a.hasProperty ("lane_offset") && (! wholeNumber (a["lane_offset"], laneOffset) || laneOffset < 0)) { error = "'lane_offset' must be a whole number from 0."; return {}; }

        const juce::ScopedLock sl (session.lock);
        const auto& t = *session.tracks[(size_t) track];
        const auto& map = session.tempo;
        const double rate = session.sampleRate > 0.0 ? session.sampleRate : 1.0;
        juce::Array<juce::var> lanes;
        int left = limit, seen = 0;
        bool found = false, more = false;
        for (const auto& lane : t.automation)
        {
            if (one ? lane.targetId != a["target"].toString() : seen++ < laneOffset) continue;
            found = true;
            if (lanes.size() >= limits::kAutomationLanesListed) { more = true; break; }
            juce::String label = lane.targetId == "volume" ? "Volume" : lane.targetId == "pan" ? "Pan" : "";
            if (lane.paramIndex >= 0)
            {
                const auto* slot = lane.slotIndex < 0 ? t.instrument.get() : lane.slotIndex < (int) t.chain.size() ? t.chain[(size_t) lane.slotIndex].get() : nullptr;
                if (slot != nullptr)
                {
                    label = slot->plugin;
                    for (const auto& p : slot->paramNames)
                        if (p.index == lane.paramIndex) label << ": " << p.name;
                }
            }
            juce::Array<juce::var> rows;
            const int total = (int) lane.points.size(), from = juce::jmin (offset, total), to = from + juce::jmin (left, total - from);
            for (int i = from; i < to; ++i)
            {
                const auto& p = lane.points[(size_t) i];
                juce::Array<juce::var> row { i, (double) p.sample / rate, map.samplesToBeats ((double) p.sample), (double) p.value, curveName (p.curve) };
                if (lane.targetId == "volume") row.add ((double) autoNormToDb (p.value));
                else if (lane.targetId == "pan") row.add ((double) p.value * 2.0 - 1.0);
                else row.add (juce::var());
                rows.add (juce::var (row));
            }
            left -= to - from;
            lanes.add (object ({ { "target", lane.targetId }, { "name", label }, { "enabled", lane.enabled }, { "mode", autoModeName (lane.mode) },
                                 { "point_count", total }, { "points", juce::var (rows) }, { "truncated", to < total } }));
        }
        if (one && ! found) { error = "No automation lane '" + a["target"].toString() + "' on track " + juce::String (track) + " (get_automation without 'target' lists the lanes)."; return {}; }
        juce::Array<juce::var> columns;
        for (const char* c : { "index", "seconds", "beats", "value", "curve", "stands_for" }) columns.add (juce::String (c));
        return object ({ { "track", track }, { "lane_count", (int) t.automation.size() }, { "columns", juce::var (columns) }, { "lanes", juce::var (lanes) }, { "lanes_truncated", more } });
    }

    juce::var setAutomation (int track, const juce::var& a, juce::String& error)
    {
        if (! a["target"].isString()) { error = "Give 'target': \"volume\", \"pan\" or \"plugin:<slot>:<param>\"."; return {}; }
        const auto target = a["target"].toString();
        const bool hasPoints = a.hasProperty ("points"), hasEnabled = a.hasProperty ("enabled");
        if (hasEnabled && ! a["enabled"].isBool()) { error = "'enabled' must be true or false."; return {}; }
        if (a.hasProperty ("delete") && ! a["delete"].isBool()) { error = "'delete' must be true or false."; return {}; }
        if (a["delete"].isBool() && (bool) a["delete"])
        {
            if (hasPoints || hasEnabled) { error = "'delete' goes alone: leave 'points' and 'enabled' out."; return {}; }
            if (! editor.deleteAutomationLane (track, target, error)) return {};
            const juce::ScopedLock sl (session.lock);
            return object ({ { "track", track }, { "target", target }, { "deleted", true }, { "lane_count", (int) session.tracks[(size_t) track]->automation.size() } });
        }
        if (! hasPoints && ! hasEnabled) { error = "Give 'points', 'enabled' or 'delete'."; return {}; }

        std::vector<AutoPoint> points;
        if (hasPoints)
        {
            const auto listVar = a["points"];
            const auto* list = listVar.getArray();
            if (list == nullptr) { error = "'points' must be a list of {at_seconds or at_beats, value, curve?} ([] empties the lane)."; return {}; }
            if (list->size() > limits::kAutomationPointsSet)
            { error = "At most " + juce::String (limits::kAutomationPointsSet) + " points can be set in one call (got " + juce::String (list->size()) + ")."; return {}; }
            for (int i = 0; i < list->size(); ++i)
            {
                const auto& p = list->getReference (i);
                const auto refusal = [&] (const juce::String& why) { error = "Point " + juce::String (i) + ": " + why; return juce::var(); };
                if (p.getDynamicObject() == nullptr) return refusal ("is not an object ({at_seconds or at_beats, value, curve?}).");
                const auto at = position (p, "at", error);
                if (! at) return refusal (error);
                const bool db = p.hasProperty ("db"), pan = p.hasProperty ("pan");
                if ((int) p.hasProperty ("value") + (int) db + (int) pan != 1 || (db && target != "volume") || (pan && target != "pan"))
                    return refusal ("give 'value' (0 to 1), or 'db' on the volume lane, or 'pan' on the pan lane; one of them.");
                double v = 0.0;
                if (db)       { if (! finiteNumber (p["db"], v) || v < -100.0 || v > 12.0) return refusal ("'db' must be a number from -100 to 12."); v = (v + 100.0) / 112.0; }
                else if (pan) { if (! finiteNumber (p["pan"], v) || v < -1.0 || v > 1.0) return refusal ("'pan' must be a number from -1 to 1."); v = (v + 1.0) * 0.5; }
                else if (! finiteNumber (p["value"], v) || v < 0.0 || v > 1.0) return refusal ("'value' must be a number from 0 to 1.");
                AutoPoint point { *at, (float) v, AutoCurveType::Linear };
                if (p.hasProperty ("curve"))
                {
                    const auto curve = p["curve"].toString();
                    if (curve == "step") point.curve = AutoCurveType::Step;
                    else if (curve == "smooth") point.curve = AutoCurveType::Smooth;
                    else if (curve != "linear") return refusal ("'curve' must be linear, step or smooth.");
                }
                points.push_back (point);
            }
        }
        else
        {
            // a switch makes no lane: there is nothing to switch
            const juce::ScopedLock sl (session.lock);
            const auto& lanes = session.tracks[(size_t) track]->automation;
            if (std::none_of (lanes.begin(), lanes.end(), [&target] (const AutomationLane& l) { return l.targetId == target; }))
            { error = "No automation lane '" + target + "' on track " + juce::String (track) + ": give 'points' to make it."; return {}; }
        }
        {
            Gesture g (editor, "Set automation");
            if (hasPoints && ! editor.replaceAutomationPoints (track, target, std::move (points), error)) return {};
            if (hasEnabled && ! editor.setAutomationLaneEnabled (track, target, (bool) a["enabled"], error)) return {};
        }
        const juce::ScopedLock sl (session.lock);
        for (const auto& lane : session.tracks[(size_t) track]->automation)
            if (lane.targetId == target)
                return object ({ { "track", track }, { "target", target }, { "enabled", lane.enabled }, { "mode", autoModeName (lane.mode) }, { "point_count", (int) lane.points.size() } });
        return {};
    }

    // The result of a ripple edit: the moves (track, kind, index, from and to in samples). A dry run gives only the moves and "dry_run": true;
    // otherwise the session's description with the moves added.
    juce::var rippleResult (const std::vector<Editor::RippleMove>& moves, bool dryRun) const
    {
        juce::Array<juce::var> list;
        for (const auto& mv : moves)
            list.add (object ({ { "track", mv.track }, { "kind", mv.kind }, { "index", mv.index },
                                { "from_samples", juce::String (mv.from) }, { "to_samples", juce::String (mv.to) } }));
        if (dryRun)
            return object ({ { "moves", juce::var (list) }, { "dry_run", true } });
        auto out = session.describe();
        if (auto* o = out.getDynamicObject()) o->setProperty ("moves", juce::var (list));
        return out;
    }

    static int indexArg (const juce::var& a, const char* key, juce::String& error)
    {
        if (! a.hasProperty (key)) { error = juce::String ("Give '") + key + "' (a number, from 0)."; return -1; }
        const auto& v = a[key];
        if (v.isInt())
        {
            const int i = (int) v;
            if (i < 0) { error = juce::String ("'") + key + "' must be 0 or more (numbered from 0)."; return -1; }
            return i;
        }
        if (v.isInt64())
        {
            const juce::int64 n = (juce::int64) v;
            if (n < 0) { error = juce::String ("'") + key + "' must be 0 or more (numbered from 0)."; return -1; }
            if (n > (juce::int64) std::numeric_limits<int>::max()) { error = juce::String ("'") + key + "' is too large."; return -1; }
            return (int) n;
        }
        if (v.isDouble())
        {
            const double d = (double) v;
            if (! std::isfinite (d) || std::trunc (d) != d) { error = juce::String ("'") + key + "' must be a whole number, from 0."; return -1; }
            if (d < 0.0) { error = juce::String ("'") + key + "' must be 0 or more (numbered from 0)."; return -1; }
            if (d > (double) std::numeric_limits<int>::max()) { error = juce::String ("'") + key + "' is too large."; return -1; }
            return (int) d;
        }
        error = juce::String ("'") + key + "' must be a number, from 0.";
        return -1;
    }

    // A time given as the number `name` ("start_seconds" or "start_beats"), as samples at the session's rate. Nothing when it is not a
    // number, is negative, or the session has no sample rate yet (no track has been added).
    std::optional<juce::int64> samplesOf (const juce::var& a, const std::string& name, bool beats, juce::String& error) const
    {
        const auto& v = a[name.c_str()];
        if (! (v.isInt() || v.isInt64() || v.isDouble())) { error = juce::String (name.c_str()) + " must be a number."; return {}; }
        const double value = (double) v;
        if (! std::isfinite (value) || value < 0.0) { error = juce::String (name.c_str()) + " must be 0 or more."; return {}; }
        const juce::ScopedLock sl (session.lock);
        if (session.sampleRate <= 0.0) { error = "The session has no sample rate yet, so no time can be placed: add a track first."; return {}; }
        constexpr double kMaxSamples = (double) (std::numeric_limits<juce::int64>::max() / 4);
        if (! std::isfinite (value * session.sampleRate) || std::abs (value * session.sampleRate) > kMaxSamples)
        {
            error = juce::String (name.c_str()) + " is too large.";
            return {};
        }
        double samples = 0.0;
        if (! beats)
        {
            samples = value * session.sampleRate;
        }
        else
        {
            TempoMap map = session.tempo;
            map.sampleRate = session.sampleRate;
            samples = map.beatsToSamples (value);
        }
        if (! std::isfinite (samples) || std::abs (samples) > kMaxSamples)
        {
            error = juce::String (name.c_str()) + " is too large.";
            return {};
        }
        return (juce::int64) std::llround (samples);
    }

    // A position on the timeline: `key`_seconds or `key`_beats, exactly one of them.
    std::optional<juce::int64> position (const juce::var& a, const std::string& key, juce::String& error) const
    {
        const bool inSeconds = a.hasProperty ((key + "_seconds").c_str());
        const bool inBeats = a.hasProperty ((key + "_beats").c_str());
        if (inSeconds == inBeats) { error = juce::String (("Give '" + key + "_seconds' or '" + key + "_beats' (exactly one).").c_str()); return {}; }
        return inSeconds ? samplesOf (a, key + "_seconds", false, error) : samplesOf (a, key + "_beats", true, error);
    }

    int findSlot (int track, const juce::var& which, juce::String& error) const
    {
        return findSlotInChain (session.tracks[(size_t) track]->chain, which, "on that track", error);
    }

    int findSlotInChain (const std::vector<std::unique_ptr<Slot>>& chain, const juce::var& which, const juce::String& whereLabel, juce::String& error) const
    {
        int i = -1;
        if (which.isString())
        {
            const auto s = which.toString().trim();
            if (s.isEmpty())
            {
                error = "Give 'slot' (a plugin number from 0, or a plugin name).";
                return -1;
            }
            if (! s.containsOnly ("0123456789"))
            {
                for (int slot = 0; slot < (int) chain.size(); ++slot)
                    if (chain[(size_t) slot]->plugin.equalsIgnoreCase (s)) return slot;
                int prefixMatch = -1;
                int prefixCount = 0;
                for (int slot = 0; slot < (int) chain.size(); ++slot)
                {
                    if (chain[(size_t) slot]->plugin.startsWithIgnoreCase (s))
                    {
                        if (prefixMatch < 0) prefixMatch = slot;
                        ++prefixCount;
                    }
                }
                if (prefixCount == 1) return prefixMatch;
                if (prefixCount > 1)
                {
                    error = "Plugin name '" + which.toString() + "' is ambiguous " + whereLabel + " (matches " + juce::String (prefixCount) + " slots); use a slot number.";
                    return -1;
                }
                error = "No plugin '" + which.toString() + "' " + whereLabel;
                return -1;
            }
            if (const auto parsed = parseNonNegativeInt (s))
                i = *parsed;
            else
            {
                error = "No plugin " + s + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
                return -1;
            }
        }
        else if (which.isInt())
        {
            i = (int) which;
        }
        else if (which.isInt64())
        {
            const juce::int64 n = (juce::int64) which;
            if (n < 0 || n > (juce::int64) std::numeric_limits<int>::max())
            {
                error = "No plugin " + which.toString() + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
                return -1;
            }
            i = (int) n;
        }
        else if (which.isDouble())
        {
            const double d = (double) which;
            if (! std::isfinite (d) || std::trunc (d) != d)
            {
                error = "'slot' must be a whole number (from 0) or a plugin name.";
                return -1;
            }
            if (d < 0.0 || d > (double) std::numeric_limits<int>::max())
            {
                error = "No plugin " + which.toString() + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
                return -1;
            }
            i = (int) d;
        }
        else
        {
            error = "Give 'slot' (a plugin number from 0, or a plugin name).";
            return -1;
        }
        if (juce::isPositiveAndBelow (i, (int) chain.size())) return i;
        error = "No plugin " + juce::String (i) + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
        return -1;
    }

    static juce::String idOf (const juce::AudioProcessorParameter& p)
    {
        if (auto* withId = dynamic_cast<const juce::HostedAudioProcessorParameter*> (&p)) return withId->getParameterID();
        return juce::String (p.getParameterIndex());
    }

    static juce::var parameters (juce::AudioPluginInstance& instance, const juce::String& query = {}, bool changedOnly = false)
    {
        const auto needle = query.trim().toLowerCase();
        juce::Array<juce::var> list;
        int i = 0;
        for (auto* p : instance.getParameters())
        {
            const int idx = i++;
            const auto id = idOf (*p);
            const auto pName = p->getName (64);
            const float value = p->getValue();
            const float def = p->getDefaultValue();
            if (needle.isNotEmpty() && ! id.toLowerCase().contains (needle) && ! pName.toLowerCase().contains (needle))
                continue;
            if (changedOnly && std::abs (value - def) <= 1.0e-4f)
                continue;
            list.add (object ({ { "index", idx }, { "id", id }, { "name", pName }, { "value", (double) value },
                                { "default", (double) def }, { "text", p->getCurrentValueAsText() },
                                { "label", p->getLabel() }, { "steps", p->getNumSteps() } }));
        }
        return object ({ { "plugin", instance.getName() }, { "total", i }, { "returned", list.size() }, { "parameters", list } });
    }

    // Does the text the plugin shows say what the caller wrote? JUCE's default text-to-value converter reads what it cannot parse as
    // 0 (and clamps what is out of range), so a value is only taken when the plugin's own read-out matches the text back: exactly,
    // ignoring the space a unit leaves ("100 %" for "100%"), or as the same number written with fewer decimals ("-6" for "-6.00").
    // A plugin whose converter means something else entirely is refused, which is the honest answer to text we cannot confirm.
    static bool textAsShown (const juce::String& shownIn, const juce::String& wantedIn)
    {
        const auto shown = shownIn.trim(), wanted = wantedIn.trim();
        if (shown.equalsIgnoreCase (wanted)) return true;
        const auto shownTight = shown.removeCharacters (" \t"), wantedTight = wanted.removeCharacters (" \t");
        if (shownTight.equalsIgnoreCase (wantedTight)) return true;
        if (! wantedTight.containsAnyOf ("0123456789") || ! shownTight.containsAnyOf ("0123456789")) return false;
        // the number is only the leading part: getFloatValue reads a prefix and ignores the rest, so "12abc" would pass as 12.
        // Split both at the end of their number and require the leftovers to agree too ("dB" for "dB", nothing for nothing).
        const auto splitNumber = [] (const juce::String& t)
        {
            int i = 0;
            if (i < t.length() && (t[i] == '+' || t[i] == '-')) ++i;
            while (i < t.length() && juce::CharacterFunctions::isDigit (t[i])) ++i;
            if (i < t.length() && t[i] == '.') { ++i; while (i < t.length() && juce::CharacterFunctions::isDigit (t[i])) ++i; }
            if (i < t.length() && (t[i] == 'e' || t[i] == 'E'))
            {
                int j = i + 1;
                if (j < t.length() && (t[j] == '+' || t[j] == '-')) ++j;
                if (j < t.length() && juce::CharacterFunctions::isDigit (t[j])) { while (j < t.length() && juce::CharacterFunctions::isDigit (t[j])) ++j; i = j; }
            }
            return std::make_pair (t.substring (0, i), t.substring (i));
        };
        const auto askedParts = splitNumber (wantedTight), saysParts = splitNumber (shownTight);
        if (askedParts.first.isEmpty() || saysParts.first.isEmpty()) return false;
        const double asked = askedParts.first.getDoubleValue(), says = saysParts.first.getDoubleValue();
        return std::isfinite (asked) && std::isfinite (says)
            && std::abs (asked - says) <= 0.001 * std::max (1.0, std::abs (says))
            && askedParts.second.equalsIgnoreCase (saysParts.second);
    }

    juce::var setParameter (juce::AudioPluginInstance& instance, const juce::var& a, juce::String& error)
    {
        juce::String which;
        if (! nameOrIndexArg (a["parameter"], which, error, "Give 'parameter' (id, name or number from list_parameters)."))
            return {};
        juce::AudioProcessorParameter* found = nullptr;
        for (auto* p : instance.getParameters())
            if (idOf (*p).equalsIgnoreCase (which) || p->getName (64).equalsIgnoreCase (which)) { found = p; break; }
        if (found == nullptr)
            if (const auto idx = parseNonNegativeInt (which))
                found = juce::isPositiveAndBelow (*idx, instance.getParameters().size()) ? instance.getParameters()[*idx] : nullptr;
        if (found == nullptr) { error = "No setting '" + which + "' (see list_parameters)."; return {}; }
        const float previous = found->getValue();
        juce::String wantedText; // stays empty when the value came as a number: the check below is only for the text path
        float value = 0.0f;
        if (a.hasProperty ("value"))
        {
            double d = 0.0;
            if (! finiteNumber (a["value"], d) || d < 0.0 || d > 1.0)
            { error = "'value' must be a number in 0..1."; return {}; }
            value = (float) d;
        }
        else if (a["text"].isString() && a["text"].toString().isNotEmpty())
        {
            wantedText = a["text"].toString().trim();
            value = found->getValueForText (a["text"].toString());
            if (! std::isfinite (value))
            { error = "Could not parse parameter text '" + a["text"].toString() + "'."; return {}; }
            value = juce::jlimit (0.0f, 1.0f, value);
        }
        else { error = "Give 'value' (0..1) or 'text'."; return {}; }
        found->beginChangeGesture();
        found->setValueNotifyingHost (value);
        found->endChangeGesture();
        // Text is the plugin's to interpret, so the plugin's own read-out decides whether it took: JUCE's default converter reads
        // what it cannot parse (and what is out of range) as an end of the range, which would set a value nobody asked for and
        // report it as a success. Nothing is left changed when it does not match.
        if (wantedText.isNotEmpty() && ! textAsShown (found->getCurrentValueAsText(), wantedText))
        {
            const auto shownNow = found->getCurrentValueAsText(); // what the plugin read the text as, before the restore puts the old value back
            found->beginChangeGesture();
            found->setValueNotifyingHost (previous);
            found->endChangeGesture();
            error = "The plugin does not read '" + wantedText + "' as a value of '" + idOf (*found) + "' (it shows '"
                        + shownNow + "'), so nothing changed. Give 'value' as a number 0..1 (see list_parameters).";
            return {};
        }
        session.dirty = true;
        return object ({ { "id", idOf (*found) }, { "name", found->getName (64) }, { "value", (double) found->getValue() }, { "text", found->getCurrentValueAsText() } });
    }
};
}
