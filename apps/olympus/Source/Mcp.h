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
#include "SoundDetect.h"
#include "Tempo.h"
#include "UI/Diagnostics.h"

#include <pantheon/mcp/Harness.h>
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
    bool loadProject (const juce::File& file, juce::String& error);

    // One tool, as the server runs it for a call (the window's import calls its tools through this).
    juce::var callTool (const juce::String& name, const juce::var& a, juce::String& error) { return call (name, a, error); }

    // The window's engine report (engine.json, Diagnostics.h) that get_engine_stats reads as "window". Empty: none is read. The server and the
    // window are separate processes, so the report is the only way the window's own load reaches an agent.
    void setWindowReport (const juce::File& file) { windowReport = file; }

    // The settings file the recent list and the template folder are kept in (Settings.h). Empty (the default): they live for this run only, and
    // nothing is written; the server's own main sets the real one, a test sets its own.
    void setSettingsFile (const juce::File& file);
    // How detect_library looks (the tests give their own ways).
    void setDetectWays (std::vector<detect::Way> ways) { detectWays = std::move (ways); }

    // One incoming message; the reply, or a void var for a notification (which has none).
    juce::var handle (const juce::var& request);

    // Reads lines from `in` until it ends, answering each on `out`.
    void run (std::istream& in, std::ostream& out);

private:
    Session& session;
    std::unique_ptr<Editor> ownEditor;  // the server's own editor, when it was not given one
    Editor& editor; // every timeline edit goes through it (the lock, the undo steps); the server never edits the timeline any other way
    juce::File windowReport;
    juce::File settingsFile;
    std::vector<detect::Way> detectWays = detect::knownWays();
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
    static const std::vector<Resource>& resourceList();

    // What prompts/get serves: a way of working, in the tools of this server. `{arg}` is the one argument.
    struct Prompt { const char* name; const char* description; const char* argument; const char* argumentAbout; const char* argumentDefault; const char* text; };
    static const std::vector<Prompt>& promptList();

    using Pair = std::pair<const char*, juce::var>;
    static juce::var object (std::initializer_list<Pair> items);
    static juce::var reply (const juce::var& id, const juce::var& result) { return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } }); }
    static juce::var failure (const juce::var& id, int code, const juce::String& message)
    {
        return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", object ({ { "code", code }, { "message", message } }) } });
    }
    static juce::File resolvePath (const juce::String& p);

    static juce::String instructions();

    // ---- the tools ------------------------------------------------------------------------------------------------------
    // The descriptions are UTF-8 (they hold "Ø"); a const char* juce::String would read them as ASCII.
    static juce::var prop (const char* type, const char* description) { return object ({ { "type", type }, { "description", juce::String::fromUTF8 (description) } }); }
    static juce::var tool (const char* name, const char* description, std::initializer_list<Pair> properties, std::initializer_list<const char*> required = {});

    // A refusal: its reason and fix are the isError text and the structured fields "why" and "fix".
    static juce::var refuse (const TempoMap::Refusal& r, juce::String& error);

    // The tempo map as the tools report it: points with their ticks, samples and seconds, meters with their bar's beat and sample.
    static juce::var tempoMapJson (const TempoMap& m);

    // A colour argument: "auto" (0, the palette by index) or "#RRGGBB" (opaque ARGB). Anything else is refused with the reason.
    static bool parseColour (const juce::var& v, juce::uint32& out, juce::String& error);

    // A link switch of an object (`gain`, `mute`, `solo`, `arm`): absent keeps `out`; anything but true or false is refused.
    static bool linkFlag (const juce::var& obj, const char* key, bool& out, juce::String& error);

    // One node of get_engine_stats: the kind, its track index (absent for the master), name, frozen, plugins and the load in percent.
    static juce::var engineNodeJson (const Session::EngineNodeReport& node);

    // The advice of get_engine_stats. A peak of 70 % or more, or any block over budget, names the slowest node and the remedy that works for its
    // kind; otherwise the measure says it went fine, and that this offline measure is not the audio device.
    static juce::StringArray engineAdvice (const std::vector<Session::EngineNodeReport>& nodes, double peakPercent, juce::int64 overBudget,
                                           juce::int64 blocks, int blockFrames);

    // A position as the timeline tools report it: samples, seconds, and the bar and beat (1-based, the beat fractional) the tempo map gives it.
    static juce::var placeAt (const TempoMap& map, juce::int64 samples);

    // An optional number argument: left alone when absent, refused (false, with the reason) when it is not a finite number.
    static bool numberArg (const juce::var& a, const char* key, double& value, juce::String& error);

    // An optional dry_run argument: false when absent, refused (false, with the reason) when it is not true or false.
    static bool dryRunArg (const juce::var& a, bool& dryRun, juce::String& error);

    // The differences of recall_scene and diff_scenes: `track`, `slot` and `target` are left out where they do not apply, and a side that
    // does not have the thing is null.
    static juce::var sceneChangesJson (const std::vector<Editor::SceneChange>& changes);

    // Every refusal carries "why" (what the error says) and "fix": a refusal that gave none of its own gets the tool's arguments to check
    // against, from its schema, and where the numbers come from.
    static juce::var structuredRefusal (const juce::String& toolName, const juce::String& why);

    // Standard MCP tool annotations (readOnlyHint, destructiveHint, idempotentHint, openWorldHint) so clients can apply
    // permission and retry policies without guessing from the tool name.
    static juce::var toolAnnotations (const juce::String& n);

    // The tools as listed: each one gets MCP annotations, and each one that changes the session and has no dry_run of its own gets the generic one (see genericDryRun).
    static juce::var tools();

    // Puts a project file first in the recent list and, when a settings file is set, keeps it there.
    void recordRecent (const juce::File& file);

    // Changes the recent list or the template folder. With a settings file set, on what the file holds now: the window writes them there too.
    void changeShared (const std::function<void (Settings&)>& change);

    juce::var savedProfilesVar() const;

    // The settings of an export that a call names: the profile (one of Olympus' or a saved one), then what overrides it.
    bool exportSettings (const juce::var& a, exportmix::Options& o, juce::String& error);

    // Reads the shared ones again before a tool answers from them: the window may have changed them since.
    void refreshShared();
    void takeShared (const Settings& st);

    // Where a journal's replay starts: the entry after the last 'event' (a save, an open or a new project), or 0.
    static int afterLastMarker (const std::vector<juce::var>& entries);

    // Writes one entry to the journal (and its file). Only what changed the session is kept: reads are not, and a call that is not
    // accepted is kept as such so the journal says what was tried.
    void journalRecord (const juce::String& toolName, const juce::var& args, bool failed, const juce::String& errorText);

    // Tools that only read: they get no generic dry_run, and are not journalled.
    static bool readOnlyTool (const juce::String& n);

    // Whether the tool's own schema has a dry_run (it answers a dry run itself).
    static bool hasOwnDryRun (const juce::String& n);

    // A dry run for a tool that has none of its own: the call runs, then the session, the history and the dirty flag are put back
    // (Editor::runBatch). The answer is what the call would answer, and what the session would hold after it.
    juce::var genericDryRun (const juce::String& toolName, const juce::var& a, juce::String& error);

    static juce::var baseTools();

    // One tool. The calls are split by what they work on; a part that does not know the name says so in `handled`.
    using CallPart = juce::var (McpServer::*) (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    juce::var call (const juce::String& name, const juce::var& a, juce::String& error);

    // The project, its files and the list of plugins.
    juce::var callProject (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // What the user has of each plugin's sounds (Library.cpp).
    juce::var callLibrary (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);
    juce::var listLibrary (const juce::var& a, juce::String& error) const;
    juce::var setLibrary (const juce::var& a, juce::String& error);
    juce::var detectLibrary (const juce::var& a, juce::String& error);
    juce::var libraryJson (const juce::String& plugin) const;
    static void addLibraryTools (juce::Array<juce::var>& list);

    // MIDI files, notes and controllers.
    juce::var callMidi (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // Tempo, meters, markers, the loop, the master and undo.
    juce::var callTimeline (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // The engine's figures, listening, analysis and stems.
    juce::var callEngine (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // Snapshots, the journal, batches and what this build can do.
    juce::var callHistory (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // The checks for anomalies in stems and notes, and the claims an agent wants to make (Checks.cpp).
    juce::var callChecks (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);
    juce::var checkMidi (const juce::var& a, juce::String& error);
    juce::var checkStems (const juce::var& a, juce::String& error);
    static void addCheckTools (juce::Array<juce::var>& list);

    // Keeps an answer as evidence and gives its number; empty for the tools that ask about evidence. A call that may have changed the song makes the
    // answers before it stale.
    juce::String evidenceFor (const juce::String& name, const juce::var& a, const juce::var& answer);
    juce::String stateText() const { return "change " + juce::String (changes) + "\nkept " + juce::String (kept); }
    pmcp::Harness harness;
    int changes = 0, kept = 0; // the song; and what is kept beside it (project file, journal, saved settings): evidenceFor

    // The mix down, groups and scenes.
    juce::var callMix (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // Every tool that names a track: the track is found once, here, and the rest is handed on.
    juce::var callOnTrack (const juce::String& name, const juce::var& a, juce::String& error, bool& handled);

    // A track itself: its automation, instrument, takes' place and settings.
    juce::var callTrack (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track);

    // Clips, takes, playlists and stretching.
    juce::var callClip (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track);

    // Adding, setting and moving the plugins of a chain (a track's or the master's).
    juce::var callChain (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track, bool isMaster);

    // One plugin of a chain: its place, bypass, settings and presets.
    juce::var callSlot (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track, bool isMaster);

    juce::var trackOrder() const;

    // Read from its file, without making the plugins. A chain that was never saved is an empty one.
    juce::var monitorChain (juce::String& error) const;

    // The files of the presets the user saved in this plugin: none for one that is not of the suite, which keeps its own elsewhere (its name could also be no folder's name).
    static std::optional<ui::PresetFiles> userPresetsOf (const juce::AudioPluginInstance& instance);

    // Sets what the preset's file holds, each parameter once. A file names a parameter by the id the plugin gave it; a host sees that id, or the number the VST3 and AU
    // wrappers make of it. What the file does not hold stays: the plugin leaves some controls out on purpose, and the file does not say which.
    juce::var loadUserPreset (juce::AudioPluginInstance& instance, const std::map<juce::String, float>& values, const juce::String& presetName, juce::String& error);

    static bool parsePoint (const juce::var& v, bool& post, juce::String& error);

    static juce::String masterPointError()
    {
        return "The master chain has no insert point: it runs on the sum of the tracks, always before the master fader.";
    }

    // The tools a batch refuses: they write files (an export, a render, a freeze, the rendered audio of clip effects), open or save a project, or move the undo history, none of which a rollback could undo.
    static bool batchable (const juce::String& toolName, const juce::var& args);

    static bool finiteNumber (const juce::var& v, double& out) noexcept;

    static bool wholeNumber (const juce::var& v, int& out) noexcept;

    static bool nameOrIndexArg (const juce::var& v, juce::String& out, juce::String& error, const char* prompt);

    static std::optional<int> parseNonNegativeInt (const juce::String& s);

    // A number from 0 given as `key`, or -1 with the reason (missing, not a number, or negative).
    // The ripple arguments of move_clip and delete_clip. `ripple_tracks` and `dry_run` are refused without `ripple`, so a call that asks for
    // them without it changes nothing and says why.
    bool rippleArgs (const juce::var& a, bool& ripple, std::vector<int>& tracks, bool& dryRun, juce::String& error) const;

    static juce::String midiRippleError() { return "A MIDI clip takes no ripple: leave 'ripple' and 'ripple_tracks' out, and move the later clips with calls of their own (a batch makes them one undo step)."; }

    static bool lockArg (const juce::var& v, juce::String& error);

    // Whether 'clip' counts the track's MIDI clips: as 'kind' says, else when the track holds no audio clip (a call for an audio clip on a
    // MIDI track means what it always did). `byTrack`: a MIDI track's clips are its MIDI clips whatever else it holds (set_clip).
    bool clipIsMidi (int track, const juce::var& a, bool byTrack, bool& midi, juce::String& error) const;

    juce::var midiClipJson (int track, int clip) const;

    juce::var addMidiClip (int track, const juce::var& a, juce::String& error);

    // The two edges are checked together before either moves, as trim_clip does for an audio clip.
    bool trimMidiClip (int track, int clip, std::optional<juce::int64> start, std::optional<juce::int64> end, juce::String& error);

    static const char* curveName (AutoCurveType c) { return c == AutoCurveType::Step ? "step" : c == AutoCurveType::Smooth ? "smooth" : "linear"; }

    juce::var automationJson (int track, const juce::var& a, juce::String& error) const;

    juce::var setAutomation (int track, const juce::var& a, juce::String& error);

    // The result of a ripple edit: the moves (track, kind, index, from and to in samples). A dry run gives only the moves and "dry_run": true;
    // otherwise the session's description with the moves added.
    juce::var rippleResult (const std::vector<Editor::RippleMove>& moves, bool dryRun) const;

    static int indexArg (const juce::var& a, const char* key, juce::String& error);

    // A time given as the number `name` ("start_seconds" or "start_beats"), as samples at the session's rate. Nothing when it is not a
    // number, is negative, or the session has no sample rate yet (no track has been added).
    std::optional<juce::int64> samplesOf (const juce::var& a, const std::string& name, bool beats, juce::String& error) const;

    // A position on the timeline: `key`_seconds or `key`_beats, exactly one of them.
    std::optional<juce::int64> position (const juce::var& a, const std::string& key, juce::String& error) const;

    int findSlot (int track, const juce::var& which, juce::String& error) const
    {
        return findSlotInChain (session.tracks[(size_t) track]->chain, which, "on that track", error);
    }

    int findSlotInChain (const std::vector<std::unique_ptr<Slot>>& chain, const juce::var& which, const juce::String& whereLabel, juce::String& error) const;

    static juce::String idOf (const juce::AudioProcessorParameter& p);

    static juce::var parameters (juce::AudioPluginInstance& instance, const juce::String& query = {}, bool changedOnly = false);

    // Does the text the plugin shows say what the caller wrote? JUCE's default text-to-value converter reads what it cannot parse as
    // 0 (and clamps what is out of range), so a value is only taken when the plugin's own read-out matches the text back: exactly,
    // ignoring the space a unit leaves ("100 %" for "100%"), or as the same number written with fewer decimals ("-6" for "-6.00").
    // A plugin whose converter means something else entirely is refused, which is the honest answer to text we cannot confirm.
    static bool textAsShown (const juce::String& shownIn, const juce::String& wantedIn);

    juce::var setParameter (juce::AudioPluginInstance& instance, const juce::String& pluginName, const juce::var& a, juce::String& error);
};
}
