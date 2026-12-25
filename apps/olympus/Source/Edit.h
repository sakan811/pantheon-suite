// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "MidiFiles.h"
#include "Session.h"
#include "Snapshots.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <set>
#include <vector>

// The one place where the timeline is edited and undone: tracks, plugins, clips, track mix, master, tempo, time signature, loop and markers.
// The window and the MCP server call these; none of them touches the session's tracks any other way.
//
// Every editing function takes the session's lock, checks its arguments (a refusal changes nothing and says why in `error`), and when it
// does change something it marks the session dirty and pushes ONE undo step: the state from before the change (or an XML snapshot for
// structural track/plugin changes) and a label. A Gesture groups many changes (a fader drag) into one step; a gesture that changes nothing
// leaves no step. Snap and the grid are view settings: they are saved with the project and dirty it, but are not undone on their own.
// Positions are samples at the session's rate; indices are from 0.
namespace olympus
{
struct ClipRef
{
    int track = -1;
    int clip = -1;
    bool isMidi = false;
    bool valid() const { return track >= 0 && clip >= 0; }
    bool operator== (const ClipRef& o) const { return track == o.track && clip == o.clip && isMidi == o.isMidi; }
    bool operator!= (const ClipRef& o) const { return ! (*this == o); }
};

struct MidiClipRef
{
    int track = -1;
    int clip = -1;
    bool valid() const { return track >= 0 && clip >= 0; }
};

class Editor
{
public:
    explicit Editor (Session& s) : session (s)
    {
        session.addFileKeeper ({ this, "in an edit that undo or redo brings back, or on the clipboard", [this] (std::set<juce::String>& paths) { collectHistoryFiles (paths); } });
    }
    ~Editor() { session.removeFileKeeper (this); }
    Editor (const Editor&) = delete;
    Editor& operator= (const Editor&) = delete;
    std::function<void()> onBeforeStructureChange;
    // How a slow render of a clip (its stretch, its effects) is run. The window sets one that runs the job on a worker and keeps answering
    // while it waits; with none the job runs here. The job touches no session data and is over when the runner returns; the edit that uses it
    // is made after, on the calling thread, and refuses a clip that changed meanwhile.
    std::function<void (const std::function<void()>&)> runSlow;
    void slowly (const std::function<void()>& job) const { if (runSlow) runSlow (job); else job(); }

    // ---- tracks and chains (structural undo) ---------------------------------------------------------------------------------
    int addEmptyTrack (juce::String trackName);

    int addMidiTrack (juce::String trackName);

    int addBusTrack (const juce::String& busName, juce::String& error);

    bool setTrackOutput (int track, int targetBus, juce::String& error);

    bool setTrackSend (int track, int targetBus, float levelDb, bool preFader, bool mute, juce::String& error);

    bool removeTrackSend (int track, int sendIndex, juce::String& error);

    bool setTrackSends (int track, const std::vector<AuxSend>& newSends, juce::String& error);

    bool setSlotSidechain (int track, int slot, int sourceTrack, juce::String& error);

    bool addTrack (const juce::File& file, juce::String trackName, juce::String& error);

    bool removeTrack (int index, juce::String& error);

    // Moves a track to another place in the list, one undo step (none when it is already there). The clipboard remembers its clips' track by
    // number, so it is cleared, here and when the step is undone or redone (applyStep).
    bool moveTrack (int from, int to, juce::String& error);

    // Puts a copy of a track right after it (Session::duplicateTrack), one undo step; returns the copy's index, or -1. The tracks after it have
    // moved down, so the clipboard is cleared as for a move.
    int duplicateTrack (int index, const juce::String& trackName, juce::String& error, juce::StringArray* problems = nullptr);

    bool freezeTrack (int track, const juce::File& targetWav, juce::String& error);

    bool unfreezeTrack (int track, juce::String& error);

    bool addPlugin (int track, const juce::String& query, int position, juce::String& error, bool postFader = false, int sidechainTrack = -1);

    bool removePlugin (int track, int slot, juce::String& error);

    bool movePlugin (int track, int from, int to, juce::String& error);

    bool bypassPlugin (int track, int slot, bool bypass, juce::String& error);

    bool setPluginPoint (int track, int slot, bool postFader, juce::String& error);

    // A plugin's wet/dry (a track's or the master's slot) as one undo step; the monitor chain (-1) is not part of the project and has none.
    bool setPluginWet (int track, int slot, float wet, juce::String& error);

    // For a tool that changes a hosted plugin's own state (set_plugin_state, load_preset): the project as it is before, and the step once it changed.
    // The state is read before the session lock is taken, and the step is recorded after it is let go (as every structural edit does).
    std::shared_ptr<juce::XmlElement> capturePluginEdit() const { return captureStructuralXml(); }
    void recordPluginEdit (std::shared_ptr<juce::XmlElement> before, const juce::String& label) { recordStructural (std::move (before), label); }

    // `lanesRemoved`: the automation lanes of the instrument before, which go with it in the same step.
    bool setTrackInstrument (int track, const juce::String& pluginName, juce::String& error, int* lanesRemoved = nullptr);

    bool removeTrackInstrument (int track, juce::String& error, int* lanesRemoved = nullptr);

    bool bypassTrackInstrument (int track, bool bypass, juce::String& error);

    bool setChain (int track, const juce::StringArray& plugins, juce::String& error);

    bool copyChain (int from, const std::vector<int>& to, juce::String& error, juce::StringArray* dropped = nullptr);

    bool addMasterPlugin (const juce::String& query, int position, juce::String& error);

    bool removeMasterPlugin (int index, juce::String& error);

    bool moveMasterPlugin (int from, int to, juce::String& error);

    bool bypassMasterPlugin (int index, bool bypass, juce::String& error);

    bool setMasterChain (const juce::StringArray& plugins, juce::String& error);

    // ---- clips ----------------------------------------------------------------------------------------------------------------
    // Adds a clip of a file to a track, at `start`: from `offset` in the file, for `length` samples (0 = to the end of the file). The file
    // is read into the pool first, so the first file sets the session's rate. A clip that does not fit in the file is refused.
    ClipRef addClip (int track, const juce::File& file, juce::int64 start, juce::int64 offset, juce::int64 length, juce::String& error);

    // Cuts a clip in two at `at` (strictly inside it). The left piece keeps the index, the right one is inserted after it and returned.
    // The left piece loses its fade out, the right one its fade in.
    ClipRef splitClip (int track, int clip, juce::int64 at, juce::String& error);

    // The same for a MIDI clip: the left piece stays the clip it is (its identity), the right one is another clip. A note that sounds over the cut
    // ends there and goes on in the right piece from its start, and what a controller says at the cut (a pedal held, a bend) is said again at that
    // start, so the right piece plays the same wherever it is played from or moved to. The note in the right piece is a note of its own: its attack
    // is heard at the cut. A frozen track refuses it: its audio would not follow.
    MidiClipRef splitMidiClip (int track, int clip, juce::int64 at, juce::String& error);

    // Moves a clip along its track. The start is not before 0.
    bool moveClip (int track, int clip, juce::int64 newStart, juce::String& error);

    // Locks a clip to the beat its start is on (`beats` true) or back to samples. A lock keeps the start on the tick's sample under the
    // map, so the start moves to that sample at once. One undo step; nothing when the clip already has the lock.
    bool setClipLock (int track, int clip, bool beats, juce::String& error);

    // The same for a MIDI clip (its notes are beats already, so only its start moves).
    bool setMidiClipLock (int track, int clip, bool beats, juce::String& error);

    // Moves a clip to another track; it is appended at the end of that track. On the same track it only moves (and keeps its index).
    ClipRef moveClipToTrack (int track, int clip, int newTrack, juce::int64 newStart, juce::String& error);

    // Moves the left edge of a clip. The audio stays where it is on the timeline: the start, the offset and the length change together.
    // Clamped so the offset stays >= 0, the length >= 1 and the start >= 0; a fade in longer than the new length is shortened.
    bool trimStart (int track, int clip, juce::int64 newStart, juce::String& error);

    // Moves the right edge of a clip. Clamped so the length is >= 1 and the clip does not play past the end of its source (when the audio
    // is there); a fade longer than the new length is shortened.
    bool trimEnd (int track, int clip, juce::int64 newEnd, juce::String& error);

    // A copy of the clip placed right after the original ends, on the same track (appended to its clips). Returns the copy.
    ClipRef duplicateClip (int track, int clip, juce::String& error);

    // The same for a MIDI clip.
    MidiClipRef duplicateMidiClip (int track, int clip, juce::String& error);

    // ---- takes and comping (F8) ----------------------------------------------------------------------------------------------------
    // The take group a new recording takes: one above every take group in the session. Recording (Record.h) calls it for each take.
    int newTakeGroup();

    // Puts a clip that a recording just made into its take group, at its place in the group. Inside the recording's gesture, one step with it.
    bool setTakeOf (ClipRef ref, int group, int index, juce::String& error);

    // Comps a range out of a take (F8): a new clip on the take's own audio, on the layer above every other clip of the track, so it plays where
    // it lies and the layering's crossfade makes its edges. The range is in samples on the timeline, inside the take and at least 1 ms. It has
    // no fades of its own. One undo step.
    ClipRef compTake (int track, int clip, juce::int64 start, juce::int64 end, juce::String& error);

    // Raises a take to the top of its track, so it plays where it lies (F8). A comp is not a take: it is refused, with the reason.
    bool promoteTake (int track, int clip, juce::String& error);

    bool deleteClip (int track, int clip, juce::String& error);

    // A clip that a ripple edit shifts: its track, its kind ("clip" or "midi_clip"), its index before the edit and its start in samples.
    struct RippleMove
    {
        int track = -1;
        juce::String kind;
        int index = -1;
        juce::int64 from = 0;
        juce::int64 to = 0;
    };

    // Ripple delete (P4): removes a clip, and the audio and MIDI clips of the named tracks that start at or after its end move earlier by
    // its length. The clip's own track takes part only when it is named or the list is empty. Clips that start before the end stay where they
    // are. `dryRun` fills `moves` and changes nothing: no undo step, not dirty.
    bool rippleDeleteClip (int track, int clip, const std::vector<int>& rippleTracks, bool dryRun, std::vector<RippleMove>& moves, juce::String& error);

    // Ripple move (P4): moves a clip along its own track (not to another track). The clips of the named tracks that start at or after the
    // clip's OLD end move by the same amount (the start is clamped to 0 first). Markers, the loop, the punch and automation do not move.
    bool rippleMoveClip (int track, int clip, juce::int64 newStart, const std::vector<int>& rippleTracks, bool dryRun, std::vector<RippleMove>& moves, juce::String& error);

    // The tracks a ripple edit reaches: the named ones, or the clip's own track when none is named. A duplicate or unknown track is refused,
    // and so is a bus or a frozen track among them (a bus has no clips; a frozen track's audio is baked in). The clip's own track is edited
    // whether or not it is named, so it is refused too when it is frozen.
    bool rippleTracksArg (int track, const std::vector<int>& named, std::vector<int>& affected, juce::String& error) const;

    // The clips of the affected tracks (the ones that play) that start at or after `from`, each with where it goes by `delta`. The clip the
    // edit itself moves or removes (`skipTrack`, `skipClip`) is left out. The target is worked out with a copy, so a dry run gives the same.
    void collectRipple (const std::vector<int>& affected, juce::int64 from, juce::int64 delta, int skipTrack, int skipClip, std::vector<RippleMove>& out) const;

    // Moves the clips of a plan by `delta` through Session::placeStart, so a beat-locked one keeps its beat (the same target as collectRipple).
    void applyRipple (const std::vector<RippleMove>& moves, juce::int64 delta);

    // Stretches a clip to `params` (absolute values: the ratio is of the SOURCE's length, not the current stretch). A ratio of 1, pitch 0 and no
    // anchors put the source back. The positions go through both time maps (the same sample of the file stays under the same sample of the
    // clip), so the clip keeps its place in the file. The render is made without the lock; dryRun gives the result and changes nothing.
    bool stretchClip (int track, int clip, const StretchParams& params, bool dryRun, StretchResult& result, juce::String& error);

    // ---- region effects (P4) -------------------------------------------------------------------------------------------------
    // One plugin of a clip's chain as asked for: its name, and its state (the bytes get_plugin_state gives) or none for its defaults.
    struct ClipEffectSpec
    {
        juce::String plugin;
        juce::MemoryBlock state;
    };

    struct ClipEffectsResult
    {
        juce::StringArray names;          // the plugins of the chain, in order (empty when the original is restored)
        juce::int64 samples = 0;          // the length of the output, which is the original's: the tails are cut
        juce::File file;                  // the rendered WAV written by this call (empty for a dry run and for a restore)
        juce::File original;              // the file the chain is rendered from
    };

    // Where a clip's renders go: beside the project file, or the Music folder while the project is unsaved (tests never use that one).
    juce::File clipEffectsFolder() const;

    // The track's plugins with their settings as a chain for a clip. A bypassed one is left out: it is not heard on the track either. A wet
    // amount under 100% is refused, since a clip's chain has none.
    bool chainAsClipEffects (int track, std::vector<ClipEffectSpec>& specs, juce::String& error) const;

    // Renders a chain onto a clip. The clip's ORIGINAL file (never its last render) goes through fresh private instances in order, in
    // blocks of kBlockSize, with the chain's latency taken off the front, so the output is exactly as long as the original; the render
    // runs outside the lock, and a clip that changed meanwhile is refused. The result is a new WAV beside the project (`folder`, which the
    // caller picks), which the clip then plays; an empty `specs` restores the original. A dry run resolves and checks the plugins and
    // changes nothing. A clip that is stretched keeps its stretch, rendered again from the new audio.
    bool setClipEffects (int track, int clip, const std::vector<ClipEffectSpec>& specs, const juce::File& folder, bool dryRun,
                         ClipEffectsResult& result, juce::String& error);

    // The stretch a request asks for. At most one length form is set (the tool checks that): `ratio` relative to the source, `lengthSeconds`
    // the wanted length of the clip as it plays, or `fromBpm` and `toBpm` (the ratio is from / to). With none, the ratio stays and so does the
    // warp; the warp is dropped by any length form, since its anchors were for the old length. Pitch and quality keep the clip's when unset.
    struct StretchRequest
    {
        std::optional<double> ratio, lengthSeconds, fromBpm, toBpm, pitch;
        std::optional<bool> fast;
    };

    struct StretchOutcome
    {
        StretchResult result;
        double pitch = 0.0;
        bool fast = false;
    };

    bool stretchClipBy (int track, int clip, const StretchRequest& req, bool dryRun, StretchOutcome& out, juce::String& error);

    // The transients of a clip's played part (the audio from `from`, `count` samples), as indices from `from`. The audio of a clip is
    // immutable once it is shared, so the analysis needs no lock.
    static std::vector<juce::int64> playedTransients (const juce::AudioBuffer<float>& audio, juce::int64 from, juce::int64 count, double rate, double sensitivity);

    // The transients of a clip's played part, as timeline samples (the clip plays audio sample `offset` at `start`). Read only.
    bool transientsOf (int track, int clip, double sensitivity, std::vector<juce::int64>& timeline, juce::String& error);

    // Strip silence: the sounding regions of a clip's played part (pdsp::soundingRegions) replace the clip, one clip per region, each at its
    // own place on the timeline. Each cut edge gets a fade of fadeMs; an outer edge keeps the clip's own fade. dryRun reports and changes nothing.
    struct SilenceParams
    {
        double thresholdDb = -50.0, minSilenceMs = 200.0, padMs = 10.0, fadeMs = 5.0;
    };

    struct SilenceResult
    {
        juce::int64 start = 0;              // the clip's start; a region's timeline start is start + region.start
        std::vector<pdsp::Region> regions;  // in samples of the played part
        bool nothingToCut = false;          // one region that covers the whole played part: the clip is left as it is
    };

    bool stripSilence (int track, int clip, const SilenceParams& p, bool dryRun, SilenceResult& out, juce::String& error);

    // Conform to tempo: every unmuted audio clip of a track is warped so that its transients land on the nearest line of `grid`. Each clip's
    // warp anchors are in source samples; a transient within 10 ms of the clip's start moves the clip instead, so it sits on its line.
    struct ConformMove
    {
        juce::int64 from = 0, to = 0; // timeline samples
    };

    struct ConformSkip
    {
        juce::int64 at = 0;           // timeline sample of the transient
        juce::String why;
    };

    struct ConformClip
    {
        int clip = 0;
        bool clipMoved = false;
        juce::int64 clipFrom = 0, clipTo = 0;
        std::vector<ConformMove> moves;
        std::vector<ConformSkip> skipped;
        StretchParams params;
    };

    // Plans first and changes nothing when a plan is refused; then (not on dryRun) moves and stretches the clips in one undo step.
    bool conformToTempo (int track, Grid grid, double sensitivity, bool dryRun, std::vector<ConformClip>& out, juce::String& error);

    // The clip's gain, clamped to -100..+24 dB.
    bool setClipGain (int track, int clip, float db, juce::String& error);

    // Both fades, in samples. Each is clamped to 0..length, and the fade out to what the fade in leaves (fadeIn + fadeOut <= length).
    bool setClipFades (int track, int clip, juce::int64 fadeIn, juce::int64 fadeOut, juce::String& error);

    bool setClipMute (int track, int clip, bool mute, juce::String& error);

    bool renameClip (int track, int clip, const juce::String& name, juce::String& error);

    // ---- layers, crossfades and the clip gain line (F3) -----------------------------------------------------------------------------
    // Raises a clip above every other clip of its track, or lowers it below them: one undo step each. Already there: nothing changes.
    bool raiseClipToTop (int track, int clip, juce::String& error);

    bool lowerClipToBottom (int track, int clip, juce::String& error);

    // Switches layered mode for the whole session (structural undo: the project XML carries the flag). Returns false only when the
    // setting is already that, which changes nothing.
    bool setLayered (bool on);

    // The crossfade length at each layer's edge, 0..2000 ms (structural undo, as setLayered).
    bool setCrossfadeMs (int ms, juce::String& error);

    // The clip gain line. A point is a SOURCE sample (`at`, the one `offset` counts in) and a gain in dB, clamped to -60..+12. The line
    // is kept sorted by `at`. A point at a sample that already has one replaces its dB. Returns the point's index on the line, or -1.
    int addClipGainPoint (int track, int clip, juce::int64 at, float db, juce::String& error);

    // Moves point `point` of the line to another source sample and dB (clamped as addClipGainPoint). Returns its new index, or -1. A sample
    // that has another point is not taken: the moved one stops beside it, on the side it came from, so a drag across a point never eats it.
    int moveClipGainPoint (int track, int clip, int point, juce::int64 at, float db, juce::String& error);

    bool removeClipGainPoint (int track, int clip, int point, juce::String& error);

    // Takes the whole gain line off the clip (one undo step; nothing if it had none).
    bool clearClipGain (int track, int clip, juce::String& error);

    bool relinkMissingAudio (const juce::File& oldFile, const juce::File& newFile, int& relinkedCount, juce::String& error)
    {
        return relinkClipOrMatching (-1, -1, oldFile, newFile, relinkedCount, error);
    }

    // `relinked`: how many clips were (every missing clip of the same file is).
    bool relinkClipAudio (int track, int clip, const juce::File& newFile, juce::String& error, int* relinked = nullptr);

    int rescanMissingAudio (const juce::File& searchRoot, juce::String& error);

    // ---- Standard MIDI Files (F1) ---------------------------------------------------------------------------------------------
    // Reads a .mid file into the timeline as one undo step. intoTrack < 0: one new MIDI track per track of the file, its clip at
    // atSample. intoTrack >= 0: all the notes go into one clip on that MIDI track. useFileTempo sets the tempo at beat 0 and the
    // time signature from the file, inside the same step. Nothing changes when it returns false.
    bool importMidiFile (const juce::File& file, juce::int64 atSample, int intoTrack, bool useFileTempo, juce::String& error,
                         std::vector<int>* newTracks = nullptr);

    // Writes the MIDI clips to a .mid file. Not an edit: no undo step. track < 0: every MIDI track's unmuted clips, at their
    // absolute beats. track >= 0, clip < 0: that track's unmuted clips. Both >= 0: that clip alone, from beat 0, cut at its end.
    bool exportMidi (const juce::File& file, int track, int clip, juce::String& error);

    // ---- MIDI clips and notes -------------------------------------------------------------------------------------------------
    MidiClipRef addMidiClip (int track, juce::int64 start, juce::int64 length, const juce::String& name, juce::String& error);

    bool deleteMidiClip (int track, int clip, juce::String& error);

    bool renameMidiClip (int track, int clip, const juce::String& name, juce::String& error);

    // A muted MIDI clip plays no note and no controller, in any path (Session::collectMidiEvents); one that sounds now stops at once.
    bool setMidiClipMute (int track, int clip, bool mute, juce::String& error);

    // Moves a MIDI clip to another MIDI track, at the end of its clips. On the same track it only moves (and keeps its index).
    MidiClipRef moveMidiClipToTrack (int track, int clip, int newTrack, juce::int64 newStart, juce::String& error);

    bool moveMidiClip (int track, int clip, juce::int64 newStart, juce::String& error);

    bool resizeMidiClip (int track, int clip, juce::int64 newLength, juce::String& error);

    static bool sameControl (const MidiController& a, const MidiController& b) { return a.kind == b.kind && a.number == b.number && a.channel == b.channel; }

    // Moves the controllers `deltaBeats` earlier with the clip's left edge. Those that fall before the edge go, but the last value of each
    // one (its kind, number and channel) is still in force there, so it is set on the edge: a pedal held over the cut stays held.
    static void trimControllersStart (std::vector<MidiController>& list, double deltaBeats);

    bool resizeMidiClipStart (int track, int clip, juce::int64 newStart, juce::String& error, const MidiClip* baseClip = nullptr);

    int addMidiNote (int track, int clip, double startBeat, double durationBeats, int pitch, int velocity, int channel, juce::String& error);

    int addMidiNote (int track, int clip, double startBeat, double durationBeats, int pitch, int velocity, juce::String& error)
    {
        return addMidiNote (track, clip, startBeat, durationBeats, pitch, velocity, 1, error);
    }

    bool deleteMidiNote (int track, int clip, int note, juce::String& error);

    // Deletes the notes of these indices as one undo step; one that is not there refuses them all. A repeated index counts once.
    bool deleteMidiNotes (int track, int clip, const std::vector<int>& notes, int& deleted, juce::String& error);

    bool moveMidiNote (int track, int clip, int note, double newStartBeat, int newPitch, juce::String& error);

    bool resizeMidiNote (int track, int clip, int note, double newDurationBeats, juce::String& error);

    bool setMidiNoteVelocity (int track, int clip, int note, int velocity, juce::String& error);

    // The notes' key pressure goes with their pitch, unless `keyPressure` is false: a drag moves in steps and calls carryKeyPressure at its end.
    bool moveMidiNotes (int track, int clip, const std::vector<int>& notes, double deltaBeats, int deltaPitch, juce::String& error, bool keyPressure = true);

    bool resizeMidiNotes (int track, int clip, const std::vector<int>& notes, double deltaDurationBeats, juce::String& error);

    // Runs `op` (one of the note operators here) and puts everything back as it was: the session, the undo and redo history and the dirty flag.
    // `after` gets the clip's notes as the operator left them. This is the server's dry run for the MIDI tools; the MCP server has no live
    // playback, so the moment the changed notes sit in the session is not heard.
    bool previewMidi (int track, int clip, const std::function<bool (juce::String&)>& op, std::vector<MidiNote>& after, juce::String& error);

    // The project as save_project would write it (a snapshot's content); see Snapshots.h.
    std::shared_ptr<juce::XmlElement> captureSnapshot() const { return captureStructuralXml (false); }

    // Puts the project back to `xml` (a snapshot) as ONE undo step named `label`; the state it replaces is what undo brings back.
    bool restoreSnapshot (const juce::XmlElement& xml, const juce::String& label, juce::String& error);

    // Runs `calls` (a batch of tool calls) as ONE edit that is all or nothing. When `calls` returns false (it has set `error`), when `dryRun`
    // is set, or when the session cannot be put back by the end, the session, the undo and redo history and the dirty flag are exactly what they
    // were. When it returns true and something changed, the calls' own steps are replaced by one structural step named `label`; `changed` says
    // whether anything did. The calls run under the session lock, so no other edit comes between them.
    bool runBatch (const juce::String& label, const std::function<bool (juce::String&)>& calls, bool dryRun, bool& changed, juce::String& error);

    bool quantizeMidiNotes (int track, int clip, const std::vector<int>& notes, Grid grid, double strength, double swing, juce::String& error);

    bool quantizeMidiNotes (int track, int clip, const std::vector<int>& notes, Grid grid, double strength, juce::String& error)
    {
        return quantizeMidiNotes (track, clip, notes, grid, strength, 0.0, error);
    }

    bool quantizeMidiClip (int track, int clip, Grid grid, juce::String& error)
    {
        return quantizeMidiNotes (track, clip, {}, grid, 1.0, error);
    }

    std::vector<int> duplicateMidiNotes (int track, int clip, const std::vector<int>& notes, double offsetBeats, juce::String& error);

    // The key pressure under a note goes to the note's new key, once each; `was` are the notes before the change, and newPitch (k, pitch) is where
    // the k-th goes. Its place in time stays, as every controller's does. True when one moved.
    template <class Fn>
    static bool rekeyPressure (std::vector<MidiController>& list, const std::vector<MidiNote>& was, Fn&& newPitch)
    {
        if (std::none_of (list.begin(), list.end(), [] (const MidiController& c) { return c.kind == MidiController::Kind::KeyPressure; })) return false;
        std::vector<std::vector<size_t>> onKey (17 * 128);   // a take may hold a hundred thousand of them: each asks only the notes of its key
        for (size_t k = 0; k < was.size(); ++k)
            if (was[k].channel >= 1 && was[k].channel <= 16 && was[k].pitch >= 0 && was[k].pitch < 128) onKey[(size_t) (was[k].channel * 128 + was[k].pitch)].push_back (k);
        bool moved = false;
        for (auto& c : list)
        {
            if (c.kind != MidiController::Kind::KeyPressure || c.channel < 1 || c.channel > 16 || c.number < 0 || c.number > 127) continue;
            for (const auto k : onKey[(size_t) (c.channel * 128 + c.number)])
            {
                if (c.beat < was[k].startBeat || c.beat >= was[k].startBeat + was[k].durationBeats) continue;
                const int to = newPitch (k, was[k].pitch);
                moved = moved || to != c.number;
                c.number = to;
                break;
            }
        }
        return moved;
    }
    static std::vector<MidiNote> notesAt (const MidiClip& mc, const std::vector<int>& targets);

    // For an edit made in many small moves (a drag, a step in the scale): the pressure goes with the notes once, from where they were to where
    // they are, so a note that is dragged past another does not take that one's. `pitches` are the new ones of `was`.
    bool carryKeyPressure (int track, int clip, const std::vector<MidiNote>& was, const std::vector<int>& pitches, juce::String& error);

    bool transposeMidiNotes (int track, int clip, const std::vector<int>& notes, int semitones, juce::String& error);

    bool legatoMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error);

    bool removeOverlapsMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error);

    bool invertMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error);

    bool reverseMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error);

    // Strum: the notes of each chord (notes that start together, within a 32nd of a beat) start one after the other, `spacingBeats` apart, low
    // note first when `down` (a down-stroke) else high first. Each note ends where it did, so the chord rings together.
    bool strumMidiNotes (int track, int clip, const std::vector<int>& notes, double spacingBeats, bool down, juce::String& error);

    // Adds `notes` to a MIDI clip as ONE undo step; false (and nothing added) when one is out of range. `first` is the index of the first one added.
    bool addMidiNotes (int track, int clip, const std::vector<MidiNote>& notes, int& first, juce::String& error);

    // The checks every controller event meets before a clip keeps it (addMidiControllers and setMidiControllers).
    static bool controllersValid (const std::vector<MidiController>& events, juce::String& error);

    // Controller events (MidiController's kinds) into a MIDI clip, one undo step; `clear` removes the clip's own first.
    bool addMidiControllers (int track, int clip, const std::vector<MidiController>& events, bool clear, int& added, juce::String& error);

    // Replaces a MIDI clip's controller events with `list` (kept sorted by beat), as ONE undo step under `label`. A list the same as the
    // clip's changes nothing. The piano roll's lane makes each edit this way, and a Gesture of several calls is one step.
    bool setMidiControllers (int track, int clip, const std::vector<MidiController>& list, const juce::String& label, juce::String& error);

    bool humanizeMidiNotes (int track, int clip, const std::vector<int>& notes, double maxTimingBeats, int maxVelocityDelta, juce::String& error);

    // ---- clipboard ------------------------------------------------------------------------------------------------------------
    // The clipboard holds one or more clips (audio or MIDI) with offsets relative to the earliest clip's start and lowest track
    // index. Audio clips share their buffer (not copied). It lives in the Editor only: it is not the system clipboard, it is not
    // saved in the project and it is not an undo step, so it survives undo and redo. It is cleared by NEW and OPEN (clearClipboard),
    // and a paste is refused when the session's rate has changed since the copy.
    struct ClipboardClip
    {
        bool isMidi = false;
        Clip audio;
        MidiClip midi;
        double midiBeats = 0.0;          // the MIDI clip's length in beats, for a paste after the tempo changed
        int trackOffset = 0;
    };

    bool hasClipboard() const { return ! clipboardClips.empty(); }
    int clipboardTrack() const { return clipboardFrom; }   // the lowest track the copied clip(s) came from; -1 when empty
    int clipboardCount() const { return (int) clipboardClips.size(); }

    // Copies one clip, replacing what the clipboard held. Changes nothing in the session.
    bool copyClip (ClipRef ref, juce::String& error)
    {
        return copyClips (std::vector<ClipRef> { ref }, error);
    }

    // Copies multiple clips, preserving their relative sample and track offsets. Changes nothing in the session.
    bool copyClips (const std::vector<ClipRef>& refs, juce::String& error);

    bool copyClips (const std::vector<std::pair<int, int>>& audioClips, const std::vector<std::pair<int, int>>& midiClips, juce::String& error)
    {
        return copyClips (toClipRefs (audioClips, midiClips), error);
    }

    bool copyClips (const std::vector<std::pair<int, int>>& audioClips, juce::String& error)
    {
        return copyClips (toClipRefs (audioClips), error);
    }

    // Copies the clip and deletes it: ONE undo step ("Cut clip").
    bool cutClip (ClipRef ref, juce::String& error)
    {
        return cutClips (std::vector<ClipRef> { ref }, error);
    }

    // Copies multiple clips and deletes all of them in ONE undo step.
    bool cutClips (const std::vector<ClipRef>& refs, juce::String& error);

    bool cutClips (const std::vector<std::pair<int, int>>& audioClips, const std::vector<std::pair<int, int>>& midiClips, juce::String& error)
    {
        return cutClips (toClipRefs (audioClips, midiClips), error);
    }

    bool cutClips (const std::vector<std::pair<int, int>>& audioClips, juce::String& error)
    {
        return cutClips (toClipRefs (audioClips), error);
    }

    // Deletes multiple clips in ONE undo step.
    bool deleteClips (const std::vector<ClipRef>& refs, juce::String& error);

    bool deleteClips (const std::vector<std::pair<int, int>>& audioClips, const std::vector<std::pair<int, int>>& midiClips, juce::String& error)
    {
        return deleteClips (toClipRefs (audioClips, midiClips), error);
    }

    bool deleteClips (const std::vector<std::pair<int, int>>& audioClips, juce::String& error)
    {
        return deleteClips (toClipRefs (audioClips), error);
    }

    // Adds a copy of the clipboard's clip(s) starting at `track` and sample `at`: ONE undo step ("Paste clip" / "Paste clips").
    // Returns the first pasted clip. Refused, with the reason, when the clipboard is empty, the track is not there, `at` is
    // before 0, or the session's rate is not the one the clip was copied at.
    ClipRef pasteClip (int track, juce::int64 at, juce::String& error);

    std::vector<ClipRef> pasteClips (int baseTrack, juce::int64 at, juce::String& error);

    void clearClipboard();

    // ---- track mix and master -------------------------------------------------------------------------------------------------
    // The fader, clamped to -100..+12 dB. In an active group whose gain link is on, every member moves by the same dB step, so the group
    // keeps its balance; the step is limited so that no member leaves -100..+12. `alone` moves this track only.
    bool setTrackGain (int track, float db, juce::String& error, bool alone = false);

    // The balance, clamped to -1..1.
    bool setTrackPan (int track, float pan, juce::String& error);

    // The stereo width, -1..1 (1 as is, 0 mono, -1 channels swapped). Of the one track: no group link carries it, as with the pan.
    bool setTrackWidth (int track, float width, juce::String& error);

    // Mute, solo: in an active group whose link is on, every member gets the same state, unless `alone`.
    bool setTrackMute (int track, bool on, juce::String& error, bool alone = false);

    // A solo-safe track refuses a change of its own solo; a group link passes over it and the other members follow.
    static juce::String soloSafeError (int track)
    {
        return "Track " + juce::String (track) + " is solo_safe, so its solo cannot be changed: set solo_safe to false first.";
    }

    bool setTrackSolo (int track, bool on, juce::String& error, bool alone = false);

    // Solo-isolate and solo-safe belong to the one track: no group link carries them.
    bool setTrackSoloIsolate (int track, bool on, juce::String& error);

    // Off, the track's own mute leaves its pre-fader sends sounding. Of the one track: no group link and no scene carries it.
    bool setTrackMutePreSends (int track, bool on, juce::String& error);

    bool setTrackSoloSafe (int track, bool on, juce::String& error);

    // Software input monitoring (F6): what an armed audio track plays while the transport is stopped or a take records (Auto), or always (In).
    // One undo step (EditState). Refused for a bus or a MIDI track, which has no input to hear.
    bool setTrackMonitor (int track, MonitorMode mode, juce::String& error);

    // ---- colour, polarity, groups (structural undo: the project XML carries them) ----------------------------------------------
    // The session setters publish the playback snapshot and bump the revision; these structure edits set fields directly, so they do it here.
    void publishDirect();

    // A track's colour (ARGB, opaque); 0 = automatic, the palette by index.
    bool setTrackColour (int track, juce::uint32 argb, juce::String& error);

    // Ø: both channels inverted at the track's source, before its chain.
    bool setTrackPolarity (int track, bool on, juce::String& error);

    // Puts a track in a group (-1 = none). A group index that does not exist is refused.
    bool setTrackGroup (int track, int group, juce::String& error);

    // Adds a group at the end, with the given links (all on by default), and returns its index, or -1 with the reason (an empty name).
    // One undo step, so a new group with its links, and with the track `member` in it (-1: none), is one step.
    int addGroup (juce::String name, juce::String& error, TrackGroup links = {}, int member = -1);

    // Replaces a group's name, colour, links and VCA offset (-100..+12). Refused: a group that is not there, an empty name, a
    // non-finite offset. The VCA fader's drag uses setGroupVca instead, which is a plain fader step.
    bool setGroup (int group, TrackGroup value, juce::String& error);

    // Scenes know a group by its name (the nth of that name), so a renamed group takes its saved VCA offsets with it. An offset saved for a group
    // that had the new name and is gone would come first and be taken for this one: it goes.
    void renameInScenesLocked (int group, const juce::String& to);

    // Removes a group: its members are in no group, and the groups above it move down one index.
    bool removeGroup (int group, juce::String& error);

    // The VCA fader of a group, -100..+12 dB. A plain step (no structure change), so a Gesture around a drag makes it one undo step.
    bool setGroupVca (int group, float db, juce::String& error);

    bool renameTrack (int track, const juce::String& name, juce::String& error);

    // ---- mixer scenes (P5): named snapshots of the mix (Session.h, Scene) -----------------------------------------------------
    // One thing that differs between two mixes. `track` is -1 for the master and a group; `where` is the track's name, "Master" or the
    // group's name. `slot` is the chain place of a plugin or bypass entry and `target` the bus of a send, -1 otherwise. A void value is a
    // thing that side does not have.
    struct SceneChange
    {
        int track = -1;
        juce::String where, field;
        int slot = -1, target = -1;
        juce::var from, to;
        juce::String text;
    };
    // Something a recall left as it is, and why.
    struct SceneSkip
    {
        int track = -1;
        juce::String where, item, reason;
    };
    struct SceneRecall
    {
        std::vector<SceneChange> changes;   // from the mix as it was to the mix the recall makes
        std::vector<SceneSkip> skipped;
        juce::StringArray automation;       // the lanes that will play over, or beside, what was recalled
    };

    // Saves the mix as it is now under `name` (trimmed, unique in any case). One undo step.
    bool saveScene (const juce::String& name, bool overwrite, juce::String& error, bool* replaced = nullptr);

    bool deleteScene (const juce::String& name, juce::String& error);

    // Gives a scene another name; one that another scene has, in any case, is refused.
    bool renameScene (const juce::String& name, const juce::String& newName, juce::String& error);

    // Puts a scene's values on the mix, one undo step (none when nothing differs, or on a dry run). What no longer fits is left and listed.
    bool recallScene (const juce::String& name, bool dryRun, SceneRecall& out, juce::String& error);

    // What differs from scene `a` to scene `b`, or to the mix as it is now when there is no `b`. Reads only.
    bool diffScenes (const juce::String& a, const std::optional<juce::String>& b, std::vector<SceneChange>& out, juce::String& error) const;

private:
    bool sceneBusy (juce::String& error) const;

    static juce::String noSceneError (const juce::String& name)
    {
        return "No scene named '" + name.trim() + "' (list_scenes names the saved ones).";
    }

    juce::String sceneTrackName (int track) const
    {
        return isTrack (track) ? session.tracks[(size_t) track]->name : "Track " + juce::String (track);
    }

    static void planInserts (const std::vector<SceneInsert>& wanted, std::vector<SceneInsert>& mix, int track, const juce::String& where,
                             SceneRecall& out);

    // The mix a recall of `scene` would leave (the current one with what can be restored written over it), with what differs, what is left
    // and what automation plays over it in `out`. Under the lock; the live sends are taken out for the cycle checks and put back.
    Scene planSceneLocked (const Scene& scene, SceneRecall& out);

    // Writes a planned mix (planSceneLocked: it has exactly the session's tracks, slots and groups) onto the session.
    void applyMixLocked (const Scene& mix);

    static juce::String sceneValueText (const juce::var& v, const char* unit);

    static void addSceneChange (std::vector<SceneChange>& out, int track, const juce::String& where, const juce::String& field,
                                const juce::String& what, const juce::var& from, const juce::var& to, const char* unit = "",
                                int slot = -1, int target = -1);

    static void compareInserts (std::vector<SceneChange>& out, int track, const juce::String& where, const std::vector<SceneInsert>& a,
                                const std::vector<SceneInsert>& b);

    static void compareInstrument (std::vector<SceneChange>& out, int track, const juce::String& where,
                                   const std::optional<SceneInsert>& a, const std::optional<SceneInsert>& b);

    std::vector<SceneChange> compareMixesLocked (const Scene& a, const Scene& b) const;

public:
    // ---- playlists (P4): alternatives of a track's clips, one of which plays --------------------------------------------------
    // A track with no playlist of its own has one implicit playlist, "Playlist 1", which plays. The playing clips stay in the track's clips;
    // the other playlists hold theirs (Session.h, Track::playlists). Each operation is one undo step (a non-structural one: the EditState
    // carries the playlists). A refusal names the reason and changes nothing.
    bool playlistTrackOk (int track, bool refuseFrozen, juce::String& error) const;

    // The entry that plays (0 for a track with none of its own).
    static int playingPlaylistIndex (const Track& t) { return t.playingPlaylist(); }

    // The playing clips go into the playing entry and the target's clips come out into the track. The entries keep their order.
    static void swapPlaylistLocked (Track& t, int target);

    // A new playlist, which then plays: a copy of the playing clips, or none. An empty name is the smallest free "Playlist N".
    bool newPlaylist (int track, const juce::String& name, bool copyCurrent, juce::String& error);

    // Plays the named playlist (case-insensitively). The one that plays already changes nothing.
    bool switchPlaylist (int track, const juce::String& name, juce::String& error);

    // Renames a playlist, the playing one too. The new name is trimmed, non-empty and unique on the track (case-insensitively).
    bool renamePlaylist (int track, const juce::String& name, const juce::String& newName, juce::String& error);

    // Deletes a playlist that does not play: its clips go with it (one undo step gets them back). The playing one cannot be deleted.
    bool deletePlaylist (int track, const juce::String& name, juce::String& error);

    // The master gain, clamped to -100..+12 dB.
    void setMasterDb (float db);

    // ---- tempo, signature, loop -----------------------------------------------------------------------------------------------
    // A frozen track plays its baked audio, so a beat-locked clip or MIDI clip on it must not move (it would move on the timeline
    // while its sound does not). `moves` is what relockBeats lists for the new map; true, with the reason, when one would move.
    bool frozenMoveRefused (const std::vector<Session::BeatMove>& moves, TempoMap::Refusal& refusal) const;

    // Adds or changes the tempo at a beat (TempoMap::setTempo: the bpm is clamped to 20..300, a beat before 0 is 0).
    bool setTempo (double beat, double bpm, juce::String& error);

    // Removes a tempo point. The first one is the project's start and stays.
    bool removeTempo (int index, juce::String& error);

    // Whether the tempo point at `index` glides to the next one (TempoMap::setRamp). The last point cannot.
    bool setTempoRamp (int index, bool ramp, juce::String& error);

    // The project's time signature, the first meter. An invalid denominator is ignored (see TempoMap::setSignature).
    void setSignature (int num, int den);

    // Replaces the whole tempo map (points and meters) in one undo step. The lists are validated as a whole (TempoMap::validate):
    // a refusal names the reason and the fix, and nothing changes. An identical map is not a step. `changed` says whether the
    // map differs from the current one; dryRun checks and says that, and changes nothing.
    // `moves` (optional) gets the beat-locked items that the map moves and the MIDI clips whose length in samples it changes, listed before anything changes (dry run or not).
    bool setTempoMap (const std::vector<TempoPoint>& points, const std::vector<MeterPoint>& meters, TempoMap::Refusal& refusal,
                      bool dryRun, bool& changed, std::vector<Session::BeatMove>* moves = nullptr);

    // A meter from bar `bar` on (a bar line, 1-based; bar 1 is the first meter). Refused with a reason for a bar below 1 or a
    // denominator that is not 1, 2, 4, 8, 16 or 32.
    bool setMeter (int bar, int num, int den, juce::String& error);

    // Removes a meter. The first one is the project's start and stays.
    bool removeMeter (int index, juce::String& error);

    // The loop, from `start` to `end` (both >= 0). An end that is not after the start leaves the loop off.
    void setLoop (juce::int64 start, juce::int64 end, bool on);

    // Punch (F5): the range a take is trimmed to at the stop, one undo step like the loop. Refuses, with the reason and nothing changed, a start
    // before 0, an end not after the start, and turning on while the session is not layered (a punched take replaces what lies under it).
    bool setPunch (bool on, juce::int64 start, juce::int64 end, juce::String& error);

    // The metronome (a click, not in the stems): an undo step like the loop.
    void setMetronome (bool on);

    // ---- markers --------------------------------------------------------------------------------------------------------------
    // Adds a marker. Returns its index in the sorted list.
    // `beatLocked`: the marker keeps the beat its position is on, as a tempo change moves it with its beat (see Session::placeStart).
    int addMarker (const juce::String& name, juce::int64 at, bool beatLocked = false);

    // Moves a marker; the list stays sorted and the marker keeps its name.
    // `movedTo` is its place in the list afterwards (a drag follows it by that: two markers can share a name and a position).
    bool moveMarker (int index, juce::int64 at, juce::String& error, int* movedTo = nullptr);

    bool renameMarker (int index, const juce::String& name, juce::String& error);

    // Locks a marker to the beat it is on, or back to samples (as setClipLock). `movedTo` is its place in the list afterwards.
    bool setMarkerLock (int index, bool beats, juce::String& error, int* movedTo = nullptr);

    bool removeMarker (int index, juce::String& error);

    // ---- automation -----------------------------------------------------------------------------------------------------------
    int addAutomationPoint (int track, const juce::String& targetId, juce::int64 sample, float value, AutoCurveType curve, juce::String& error);

    bool moveAutomationPoint (int track, const juce::String& targetId, int pointIndex, juce::int64 newSample, float newValue, juce::String& error, int* outNewIndex = nullptr);

    bool setAutomationPointCurve (int track, const juce::String& targetId, int pointIndex, AutoCurveType curve, juce::String& error);

    bool deleteAutomationPoint (int track, const juce::String& targetId, int pointIndex, juce::String& error);

    bool setAutomationLaneEnabled (int track, const juce::String& targetId, bool enabled, juce::String& error);

    // Replaces the points of a lane (created when it is missing) with `points`, sorted by time. The same points change nothing.
    bool replaceAutomationPoints (int track, const juce::String& targetId, std::vector<AutoPoint> points, juce::String& error);

    bool deleteAutomationLane (int track, const juce::String& targetId, juce::String& error);

    bool setTrackShowAutomation (int track, bool show, juce::String& error);

    // The take sub-lanes of a track are shown or not (a view setting, saved with the project, not undone: as the automation lanes are).
    bool setTrackShowTakes (int track, bool show, juce::String& error);

    bool setTrackActiveAutoTarget (int track, const juce::String& targetId, juce::String& error);

    // The mode of a lane (F4): one undo step, or part of the gesture around it (the automation pass ends a Write lane as Touch inside its own
    // gesture). A lane that is missing is created, as a first point creates it, unless the mode is Read (then nothing changes).
    bool setAutomationMode (int track, const juce::String& targetId, AutoMode mode, juce::String& error);

    // The automation writer's segment (F4): erases the points in (from, to] and puts one at `to` with `value`. With from == to it only sets
    // the point at `to` (a guard point beside the curve, erasing nothing). Creates the lane when it is missing. False for a bad track or target.
    bool writeAutomationSegment (int track, const juce::String& targetId, juce::int64 from, juce::int64 to, float value);

    // The writer's thinning (F4): removes the Linear points strictly inside [from, to] that lie within `tolerance` (normalised) of the line
    // through their neighbours; the ends stay. Returns how many it removed (0 for a missing lane, and nothing is recorded then).
    int thinAutomationRange (int track, const juce::String& targetId, juce::int64 from, juce::int64 to, float tolerance);

    // The writer's mark on a lane while a pass writes it (F4): a lane marked overriding is not played (findActiveLane, runChain). It is not an
    // edit: no undo step and not saved. The playback snapshot is republished so the audio thread sees the change.
    bool setAutomationOverriding (int track, const juce::String& targetId, bool overriding);

    // ---- view settings (not undone; saved with the project) -------------------------------------------------------------------
    void setSnap (bool on);

    void setGrid (Grid g);

    // The sample a position snaps to: the nearest grid line of the session's grid when snap is on (halfway goes up), else the sample
    // itself. Never before 0.
    juce::int64 snap (juce::int64 sample) const;

    // ---- undo -----------------------------------------------------------------------------------------------------------------
    // The checks' view of the history's memory bound: a step of two given snapshots, and how many steps are kept.
    void pushStructuralForTest (std::shared_ptr<juce::XmlElement> before, std::shared_ptr<juce::XmlElement> after, const juce::String& label);
    int undoDepthForTest() const { return (int) undoSteps.size(); }

    bool canUndo() const { return gestureDepth == 0 && ! undoSteps.empty(); }
    bool canRedo() const { return gestureDepth == 0 && ! redoSteps.empty(); }

    // Puts back the state before the last edit (the current one goes to the redo stack). False when there is nothing to undo, or when
    // a non-structural step was taken at another track count: then both stacks are cleared.
    bool undo() { return applyStep (undoSteps, redoSteps, true); }

    // The mirror of undo: puts back the edit that was undone.
    bool redo() { return applyStep (redoSteps, undoSteps, false); }

    void clearUndo();

    // The label of the edit that undo would revert ("Split clip"), or "" when there is none.
    juce::String undoLabel() const { return undoSteps.empty() ? juce::String() : undoSteps.back().label; }
    // The label of the edit that redo would make again, or "" when there is none.
    juce::String redoLabel() const { return redoSteps.empty() ? juce::String() : redoSteps.back().label; }

    // Whether undo (redo) puts the tracks in another order: whoever holds a track's number then has to let go of it.
    bool undoReorders() const { return ! undoSteps.empty() && undoSteps.back().reorders; }
    bool redoReorders() const { return ! redoSteps.empty() && redoSteps.back().reorders; }

    // Groups every edit made while it lives into ONE undo step, labelled `label`. Gestures nest: only the outermost one counts. The step
    // is pushed when the outermost one ends, and only if something in it changed.
    struct Gesture
    {
        Gesture (Editor& e, const juce::String& label) : editor (e)
        {
            const juce::ScopedLock sl (editor.session.lock);
            if (editor.gestureDepth++ == 0)
            {
                editor.gestureBefore = editor.session.captureEdit();
                editor.gestureTracks = (int) editor.session.tracks.size();
                editor.gestureLabel = label;
                editor.gestureChanged = false;
                editor.gestureInvalid = false;
            }
        }

        ~Gesture()
        {
            const juce::ScopedLock sl (editor.session.lock);
            if (--editor.gestureDepth == 0)
            {
                if (editor.gestureChanged && ! editor.gestureInvalid)
                    editor.push ({ std::move (editor.gestureBefore), editor.gestureTracks, editor.gestureLabel, false, {}, {} });
                editor.gestureInvalid = false;
                editor.gestureChanged = false;
                editor.gestureBefore = {};
            }
        }

        Gesture (const Gesture&) = delete;
        Gesture& operator= (const Gesture&) = delete;

    private:
        Editor& editor;
    };

private:
    static constexpr size_t kMaxSteps = 100;
    static constexpr size_t kMaxUndoBytes = 256u * 1024u * 1024u; // per list (undo, redo)
public:
    static constexpr int maxUndoSteps() { return (int) kMaxSteps; }
private:

    struct Step
    {
        EditState state;
        int tracks = 0;
        juce::String label;
        bool structural = false;
        std::shared_ptr<juce::XmlElement> beforeXml, afterXml;
        size_t bytes = 0; // what the step's two XML snapshots hold (see trimSteps)
        bool reorders = false; // a structural step after which a track number may be another track's (moveTrack, a batch with one, a restored snapshot)
    };

    // The audio files of the clips and the frozen tracks in the undo and redo steps, and of the clipboard (Session::canWriteOver). Called with the lock held.
    void collectHistoryFiles (std::set<juce::String>& paths) const;

    // The text a snapshot holds, counted by its attributes (the plugins' states are base64 attributes, nearly all of it).
    static size_t xmlBytes (const juce::XmlElement* e);

    Session& session;
    std::vector<Step> undoSteps, redoSteps;
    std::vector<ClipboardClip> clipboardClips; // what copy/cut put there (see the clipboard section)
    int clipboardFrom = -1;
    int trackMoves = 0;                   // the tracks moved so far: runBatch reads whether its calls moved one
    double clipboardRate = 0.0;           // the session's rate when it was copied: a paste at another rate is refused
    int gestureDepth = 0;
    bool gestureChanged = false;
    bool gestureInvalid = false;
    EditState gestureBefore;
    std::vector<Session::Sounding> soundingBefore; // from captureIfNeeded to record
    int soundingScope = Session::kAllTracks;
    int gestureTracks = 0;
    juce::String gestureLabel;

    bool relinkClipOrMatching (int track, int clip, const juce::File& oldFile, const juce::File& newFile, int& relinkedCount, juce::String& error);

    // Called under the lock before a change. What the clips sound is taken inside a gesture too: every step of a drag can stop a note. `midi` says whose MIDI
    // clips the change can reach: a track, all of them, or none (a fader, a marker, an audio clip), so that a drag does not read every note of the project.
    static constexpr int kAllMidi = Session::kAllTracks, kNoMidi = -2;
    std::optional<EditState> captureIfNeeded (int midi = kAllMidi);

    // Called after a change, with the state from before it. Inside a gesture the step waits for the gesture's end.
    void record (std::optional<EditState>& before, const juce::String& label);

    // Whether two captures hold the same project: which clip a clip is (its identity) is not part of it, so a clip deleted and made again as it
    // was changes nothing.
    static bool sameProject (const juce::XmlElement& a, const juce::XmlElement& b);

    std::shared_ptr<juce::XmlElement> captureStructuralXml (bool forUndo = true) const;

    void recordStructural (std::shared_ptr<juce::XmlElement> before, const juce::String& label, bool reorders = false);

    bool applyStep (std::vector<Step>& from, std::vector<Step>& to, bool undoing);

    void push (Step step);

    // The history is bounded by count and by memory. A structural step keeps two whole project XMLs, plugin states included; a sampler's state
    // is megabytes, so 100 steps could hold gigabytes and stall the window. The oldest steps go first; the newest always stays.
    static void trimSteps (std::vector<Step>& steps);

    static std::vector<ClipRef> toClipRefs (const std::vector<std::pair<int, int>>& audioClips,
                                            const std::vector<std::pair<int, int>>& midiClips = {});

    bool resolveUniqueClipsLocked (const std::vector<ClipRef>& refs, std::vector<ClipRef>& uniqueOut, juce::String& error);

    void storeClipboardClipsLocked (const std::vector<ClipRef>& uniqueRefs);

    void eraseClipsLocked (std::vector<ClipRef> uniqueRefs);

    // Appends a clip's notes in absolute beats (`absolute`: the clip's start is added, the clip's own beats are from its start),
    // cut at the clip's end. Called under the lock.
    static void appendClipNotes (const TempoMap& map, const MidiClip& mc, bool absolute, std::vector<MidiNote>& out, std::vector<MidiController>* controllersOut = nullptr);

    // No other clip of the track is above clip `clip` (it is on top), or below it (it is at the bottom), by Session::isUpperOf. Under the lock.
    bool isOnTopLocked (int track, int clip) const;

    bool isAtBottomLocked (int track, int clip) const;

    // Where a point at source sample `at` goes on a gain line sorted by sample: the point that has that sample, or the first one after it.
    static std::vector<ClipGainPoint>::iterator gainPointPosition (std::vector<ClipGainPoint>& pts, juce::int64 at)
    {
        return std::lower_bound (pts.begin(), pts.end(), at, [] (const ClipGainPoint& p, juce::int64 a) { return p.at < a; });
    }

    bool isTrack (int track) const { return juce::isPositiveAndBelow (track, (int) session.tracks.size()); }
    bool isMarker (int index) const { return juce::isPositiveAndBelow (index, (int) session.markers.size()); }

    // The clip, or null with the reason. Valid until the clips of its track change.
    Clip* clipAt (int track, int clip, juce::String& error);

    MidiClip* midiClipAt (int track, int clip, juce::String& error);

    MidiNote* midiNoteAt (int track, int clip, int note, juce::String& error);

    static std::vector<int> resolveMidiNoteTargets (const MidiClip& mc, const std::vector<int>& notes, bool allIfEmpty);

    static bool parseAutoTargetId (const juce::String& targetId, int& slotIndex, int& paramIndex, juce::String& error);

    // Whether the plugin slot (or the instrument) a parsed target names is on the track.
    static bool autoTargetIsThere (const Track& t, int track, int slotIdx, int paramIdx, juce::String& error);

    AutomationLane* findAutomationLane (int track, const juce::String& targetId, juce::String& error);

    static AutomationLane& findOrCreateLane (Track& t, const juce::String& targetId, int slotIdx, int paramIdx);

    // Two dB, pan or master values that are the same to a millionth (a value set by the editor is exact anyway).
    static bool same (float a, float b) { return std::abs (a - b) < 1e-6f; }

    // The tempo points (beat, bpm, ramp) and the meters (bar, numerator, denominator), so undo and redo and the repaint see every change.
    static bool sameTempo (const TempoMap& a, const TempoMap& b);
};

using Gesture = Editor::Gesture;
}
