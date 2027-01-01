// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "SessionTypes.h"

// One session: a timeline of tracks, each with clips of audio, a chain of plugins and a fader, pan, mute and solo; the markers, the
// loop, the tempo and the metronome; and what is done with them (play, render stems, save). No interface in here: the window, the
// MCP server and the tests all talk to this.
//
//   Clip     a piece of an audio file placed on a track: where it starts on the timeline, where in the file it begins, how long, gain, fades
//   Track    clips summed, then the chain, then the stereo width, the fader and the balance pan; its meters
//   Slot     one plugin of a chain: a live instance, its settings are the instance's own state
//   Marker   a named place on the timeline
//
// Every position on the timeline is in samples at the session's rate (see Tempo.h for the tempo and the grid).
//
// Threads: everything that changes the tracks, a chain or the timeline holds `lock`; the audio callback of the window tries it and falls
// back to the lock-free playback snapshot when `lock` is held. Offline rendering holds it throughout. The audio pool is touched on the message thread only.
//
// The functions of more than a few lines are in Session/*.cpp, one file per topic.
namespace olympus
{
class Session
{
public:
    LatencyWatch latencyWatch;                 // declared before the slots: they remove their listener from it (Slot::~Slot)
    Catalog catalog;
    mutable juce::CriticalSection lock;
    // Message thread: told before each saved plugin is made (`ms` < 0) and after it (`ms` is how long it took), while a project loads, so the
    // window can show where a slow load is and keep answering. Empty for the server and the checks.
    struct LoadProgress { int done = 0, total = 0; juce::String plugin; double ms = -1.0; };
    std::function<void (const LoadProgress&)> onLoadProgress;
    int loadSlotsDone = 0, loadSlotsTotal = 0;

    std::atomic<int> missedBlocks { 0 };       // processBlock calls whose try-lock failed (PlaybackProbe reads it; nothing else does)
    // Engine stats of the real-time path (processBlock's locked blocks; not the snapshot fallback, not renderStems): the whole block's load, the
    // master chain's, and the blocks over budget (a load above 1). Written under `lock` only; the message thread reads them without it
    // (engineFigures). resetEngineStats, requestEngineStatsReset and measureEngine clear them.
    EngineStats engineStats;
    // true while renderStems runs: it holds `lock` for the whole render, so the message thread (the timer, the paint) must not wait for
    // it: it tries the lock or skips, and reads the plugins only when this is false.
    std::atomic<bool> renderBusy { false };
    bool renderRunning() const { return renderBusy.load(); }
    std::atomic<bool> recording { false };
    std::atomic<juce::uint64> revision { 1 };
    void bumpRevision() { revision.fetch_add (1, std::memory_order_release); }
    std::vector<std::unique_ptr<Track>> tracks;
    std::vector<TrackGroup> groups;    // changed through Editor; the links and the VCA offset read them
    // The VCA offset a track hears: its group's, 0 for a track in no group. Under the lock.
    float vcaDbOfLocked (int track) const;
    // The tracks a change to `track` reaches through a link (`link` is one of TrackGroup's switches): the track alone when `alone`, or when
    // it is in no active group or the group does not link that; otherwise every member of its group. Under the lock.
    std::vector<int> linkedTracksLocked (int track, bool alone, bool TrackGroup::*link) const;
    double sampleRate = 0.0; // 0 until the first clip is added
    std::atomic<double> atomicSampleRate { 44100.0 }; // lock-free mirror for audio-thread reads before acquiring lock
    juce::File projectFile;
    juce::String name { "Untitled" };
    bool dirty = false;
    juce::StringArray warnings; // what the last load could not do

    // ---- live MIDI & lock-free playback snapshot -----------------------------------------------------------------------
    MidiFifo liveMidiFifo;                 // the piano roll's preview: its producer is the message thread
    // Hardware input (F7): several MIDI input threads push, under inputMidiLock; the audio thread is the only consumer and takes no lock. The
    // recorder keeps its notes (midiRecorder) and the armed MIDI tracks play them, in both passes.
    MidiFifo inputMidiFifo;
    juce::SpinLock inputMidiLock;
    MidiRecorder midiRecorder;             // what a MIDI take keeps (Synth.h); started and stopped by beginRecording and stopRecording
    std::array<PlaybackSnapshot, 2> snapshots;
    std::atomic<int> activeSnapshot { 0 };
    std::atomic<bool> snapshotValid { false };

    void publishPlaybackSnapshotLocked();
    // Plugins, tracks and audio are never destroyed under `lock`: the audio thread would miss blocks for it. A call that takes a plugin or a track out
    // moves it into a variable made before the lock. Audio whose last user is an old snapshot waits in `retired` for dropRetired (message thread).
    std::vector<std::shared_ptr<const juce::AudioBuffer<float>>> retired;
    juce::CriticalSection retiredLock;     // never taken by the audio thread
    void retireAudioLocked (PlaybackSnapshot& old);
    void dropRetired();

    // ---- the timeline ---------------------------------------------------------------------------------------------------
    TempoMap tempo;                 // tempo.sampleRate is the session's rate whenever that is set
    float masterDb = 0.0f;          // a gain on the sum of the tracks
    std::vector<std::unique_ptr<Slot>> masterChain; // master bus FX chain (after tracks sum, before masterDb and metronome)
    std::atomic<float> masterPeakL { 0.0f }, masterPeakR { 0.0f }; // max since the display last read them
    LiveLoudness liveLoudness;      // the master's momentary, short-term and integrated loudness, fed by processBlock's rolling blocks
    bool loudnessStopped = true;    // audio thread: the last block was a stopped pass, so the next rolling block restarts the integrated value
    std::vector<Marker> markers;    // sorted by start
    // The mixer scenes, in the order they were saved. A scene is never changed in place, so an undo step shares it instead of copying it.
    std::vector<std::shared_ptr<const Scene>> scenes;
    // The index of the scene of this name (trimmed, any case), -1 when there is none. Under the lock.
    int findSceneLocked (const juce::String& sceneName) const;
    // For a scene's recall (Editor), which writes sends and bypasses directly: whether a send would close a loop, and the follow-up after.
    bool sendWouldCycleLocked (int from, int to) const { return wouldCreateCycleLocked (from, to); }
    void routingChangedLocked();
    // The mix as it is now, as a scene of this name. Under the lock.
    Scene captureSceneLocked (const juce::String& sceneName) const;
    juce::int64 loopStart = 0, loopEnd = 0;
    bool loopOn = false;
    // Punch (F5): a take recorded from the punch-in to the punch-out is trimmed to that range at the stop (Record.h). Only with layers.
    bool punchOn = false;
    juce::int64 punchStart = 0, punchEnd = 0;
    bool metronomeOn = false;       // a click on every beat, a higher one on the bar; not in the stems
    bool snapOn = true;             // view settings, saved with the project
    Grid grid = Grid::Quarter;
    // Layers (F3). A new project is layered; a loaded one without the attribute is not (its clips keep being summed). crossfadeSamples is
    // crossfadeMs at the session's rate, recomputed by updateCrossfadeLocked whenever either changes.
    bool layered = true;
    int crossfadeMs = 10;           // 0..2000
    int crossfadeSamples = 0;
    void updateCrossfadeLocked()
    {
        crossfadeSamples = sampleRate > 0.0 ? (int) std::llround ((double) crossfadeMs * sampleRate / 1000.0) : 0;
    }
    // 1 + the highest takeGroup over every clip of every track and playlist, or 0 when there is none: the group a new recording takes. Under the lock.
    int nextTakeGroupLocked() const;
    // 1 + the highest layer on the track, or 0 for an empty track (or one that is not there): a new clip goes on top. Under the lock.
    int nextLayerLocked (int track) const;

    // ---- software input monitoring (F6) -----------------------------------------------------------------------------------
    // `anyMonitoring` is true while some armed audio track has a monitor mode on. It is kept by refreshMonitoringLocked (under the lock) after
    // every change of arm, mode or the track list, and the audio callback reads it so that the device's inputs are handed over only when needed.
    // setLiveInputs gives the session the device's inputs for one block (stack pointers, valid while the transport runs); liveInputOffset is
    // where the transport's block starts in that device block, set by the transport before each processBlock.
    std::atomic<bool> anyMonitoring { false };
    int liveInputOffset = 0;
    void refreshMonitoringLocked();
    // Audio thread, from DeviceCallback::deviceBlock: `byAbsolute[a]` is the device's samples of absolute input a (nullptr when it is off),
    // `count` entries, `samples` per channel. The array lives on the caller's stack for the block; nullptr ends it.
    void setLiveInputs (const float* const* byAbsolute, int count, int samples);

    // ---- the monitor chain ----------------------------------------------------------------------------------------------
    // The plugins the headphones hear (a correction plugin, say): run on the playback block by processMonitor, after processBlock, and
    // by nothing else. Not in the project, not in a render, not an undo step: it belongs to the headphones. Saved in its own file (saveMonitor).
    std::vector<std::unique_ptr<Slot>> monitor;
    std::atomic<bool> monitorBypass { false };   // read by the audio callback without the lock: atomic

    bool isOffline() const { return offline; }

    Session();
    ~Session();

    // ---- tracks ---------------------------------------------------------------------------------------------------------
    // A track with one clip at sample 0 covering the whole file (the first file sets the session's rate).
    bool addTrack (const juce::File& file, juce::String trackName, juce::String& error);

    // A track with no clips. Returns its index.
    int addEmptyTrack (juce::String trackName);

    // A MIDI track with a built-in synth. Sets sampleRate = 44100.0 if unset. Returns its index.
    int addMidiTrack (juce::String trackName);

    // A Bus / Group track that sums routed tracks and aux sends, runs a plugin chain, and routes to Master or another Bus.
    int addBusTrack (const juce::String& busName, juce::String& error);

    bool setTrackOutput (int track, int targetBus, juce::String& error);

    bool setTrackSend (int track, int targetBus, float levelDb, bool preFader, bool mute, juce::String& error);

    bool removeTrackSend (int track, int sendIndex, juce::String& error);

    bool setTrackSends (int track, const std::vector<AuxSend>& newSends, juce::String& error);

    bool canSidechainTrack (int track, int sourceTrack, juce::String& error) const;

    // A source needs an installed plugin with a second stereo input: feedSidechain would silently drop the route otherwise, so the
    // refusal names the plugin. Clearing (-1) is always allowed; a missing plugin is refused too (it has no input to read).
    static bool sidechainInputOk (const Slot& s, int sourceTrack, juce::String& error);

    // Whether a slot may take this sidechain source, with nothing changed: setSlotSidechain's checks, so a caller that sets two things
    // at once (set_plugin_wet) can refuse before it changes either.
    bool checkSidechainRoute (int track, int slot, int sourceTrack, juce::String& error) const;

    bool setSlotSidechain (int track, int slot, int sourceTrack, juce::String& error);

    // Appends a clip of the file to a track, at `startSample` on the timeline: from `offset` in the file, for `length` samples (0 = to the
    // end of the file). The file is read into the pool BEFORE the lock is taken (the audio callback only tries it, so a decode under it
    // would silence every block); the clip is checked and inserted under the lock, so a refusal changes nothing. Returns the clip's index
    // on the track, -1 with the reason in `error`.
    int addClip (int track, const juce::File& file, juce::int64 startSample, juce::String& error, juce::int64 offset = 0, juce::int64 length = 0);

    // The audio of a file, shared with every clip that plays it: a file already in the pool is not read again. The first file sets the
    // session's rate (and tempo.sampleRate) and prepares the tracks' plugins and their latency compensation for it, for addTrack and
    // addClip alike. Null, with the reason, if the file cannot be read.
    std::shared_ptr<const juce::AudioBuffer<float>> loadPooled (const juce::File& file, juce::String& error);

    bool removeTrack (int index, juce::String& error);

    // The scenes follow a removed track as the live mix does: its strip goes, and every send target above it moves down one.
    void removeTrackFromScenesLocked (int index);

    // The index a track has after the track at `from` was moved to `to`; -1 (none, the master) stays -1.
    static int movedIndex (int index, int from, int to);

    // Moves a track to another place in the list. Every index that names a track (outputs, sends, sidechains, the scenes) is renumbered, and the
    // tracks keep the order they are processed and summed in (Track::mixOrder), so nothing that is heard changes. A frozen track moves too.
    bool moveTrack (int from, int to, juce::String& error);

    // The scenes follow a moved track: its strip goes with it. A track with no strip (added after the save) that lands before a recorded one
    // gets a strip that records nothing, so every other strip still names its own track.
    void moveTrackInScenesLocked (int from, int to);

    // Puts a copy of a track right after it and returns the copy's index (-1: refused, nothing changed). `project` is the session as
    // Editor::captureStructuralXml wrote it: the mix settings, the plugins with their states and the automation come through the project's own
    // reader, so a setting that is saved is copied too, and a plugin that is not installed stays a slot with its settings. The clips and the
    // frozen audio are copied from the track itself (the audio is shared, and a file that has gone since it was read is no loss), as is the
    // routing, which that reader could not check on one track. Nothing feeds the copy: a copied bus is silent until a track is routed to it.
    // It is not armed, or REC would record the input twice. Message thread: the plugins are made here, outside the lock.
    int duplicateTrack (int index, const juce::XmlElement& project, const juce::String& trackName, juce::String& error, juce::StringArray* problems = nullptr);

    // "Vox copy", or "Vox copy 2" and so on: a track is found by its name, so a copy never takes one that is there.
    juce::String freeCopyNameLocked (const juce::String& original) const;

    // The tracks' indices in the order they are processed and summed: by mixOrder, and by index where that is not set or repeated.
    std::vector<int> mixOrderLocked() const;

    // Clears the engine stats of every node and of the session at once, under the lock, and withdraws a pending request (the message thread).
    void resetEngineStats();

    // The same without the lock, for a run that starts while the callback plays: the next locked block clears them before it is timed, and
    // until then they read as zero.
    void requestEngineStatsReset() noexcept { engineStats.resetPending.store (true, std::memory_order_release); }

    // Message thread, without the lock: what the window's engine report says. `slowestNode` is the name engineNodesLocked() lists first. The
    // track list and the names may be read here because only the message thread changes them.
    EngineFigures engineFigures() const;

    // Message thread (get_engine_stats, the checks): plays the session as processBlock does, over [fromSeconds, fromSeconds + seconds), in blocks
    // of `blockFrames` through one buffer made here, so the engine stats (cleared first) describe this run and nothing else. It changes no
    // project state: not the XML, the dirty flag, the revision or the undo. A muted track, or one a solo leaves silent, is skipped by
    // processBlock and costs little, so it adds little to the load. The next playback starts from cleared delay lines. Returns false with the
    // reason and the fix in `refusal` when it cannot run, and then changes nothing.
    bool measureEngine (double fromSeconds, double seconds, int blockFrames, TempoMap::Refusal& refusal);

    struct EngineNodeReport : EngineLoad   // its load, and what it is
    {
        juce::String kind;                 // "track", "bus" or "master"
        int track = -1;                    // the track's index; -1 for the master
        juce::String name;
        bool frozen = false;
        bool freezable = false;            // set_track frozen would take it: a track (not a bus), not frozen, no post-fader plugin, with a plugin or a synth, and clips
        bool postFader = false;            // it has a post-fader plugin, so it cannot be frozen
        juce::StringArray plugins;         // the instrument's and the chain's plugin names, in order
    };

    // Under `lock`: every node with its stats, the slowest first (EngineLoad::slower). A removed track is not in the list.
    std::vector<EngineNodeReport> engineNodesLocked() const;

    // Renders `track` through its clips/MIDI/automation/chain with chain latency trimmed from the front into a 32-bit float WAV
    // at `targetWav`, loads it via the audio pool, and marks the track frozen so playback and renders read the baked audio directly.
    bool freezeTrack (int track, const juce::File& targetWav, juce::String& error);

    // Restores `track` to live clip/MIDI/plugin processing while keeping its clips, automation and chain intact.
    bool unfreezeTrack (int track, juce::String& error);

    // The track a name or number means (a number, or a name in any case); -1 with the reason in `error`.
    int findTrack (const juce::var& which, juce::String& error) const;

    // ---- markers --------------------------------------------------------------------------------------------------------
    // Recording set-up of a track (Record.h). Under the lock; a refusal changes nothing and says why. Saved with the project, not undone.
    // In an active group whose arm link is on, every member is armed or disarmed together, unless `alone` (the window passes it when Alt is held).
    // This is the only arm setter, so the window and the server both link through it. Not undoable.
    bool setTrackArm (int track, bool on, juce::String& error, bool alone = false);

    // `right` is -1 for a mono input (the left input is taken on both channels).
    bool setTrackInput (int track, int left, int right, juce::String& error);

    // Where a clip, a MIDI clip or a marker starts. A beat-locked one takes the beat of `newStart` (rounded to a tick) and its start is then
    // the tick's sample under the tempo map, so it is always what relockBeats gives. Every start change goes through here, so the lock
    // holds in every edit (move, trim, split, paste, duplicate, a marker's move).
    void placeStart (juce::int64& start, juce::int64& ticks, bool locked, juce::int64 newStart) const;

    // The sample a beat-locked start of `ticks` lands on under the session's tempo map.
    juce::int64 lockedSample (juce::int64 ticks) const
    {
        return lockedSampleUnder (tempo, ticks);
    }

    static juce::int64 lockedSampleUnder (const TempoMap& map, juce::int64 ticks);

    // The beat a MIDI clip starts on under `map`: a beat-locked one's own, else the beat of its sample.
    static double midiClipStartBeat (const TempoMap& map, const MidiClip& mc)
    {
        return mc.beatLocked ? ticksToBeats (mc.beatTicks) : map.samplesToBeats ((double) mc.start);
    }

    // The length in samples, from the sample `start` on beat `startBeat`, of `beats` beats under `map`.
    static juce::int64 midiLengthUnder (const TempoMap& map, juce::int64 start, double startBeat, double beats);

    // The length of a MIDI clip in beats under `map`, the one its samples were made with. The samples are rounded, so of the beats that give
    // exactly this length the remembered ones come first, then a whole tick: a tempo change there and back gives the same length again.
    static double midiClipBeats (const TempoMap& map, const MidiClip& mc);

    // One object that a tempo change moves or resizes: its kind ("clip", "midi_clip" or "marker"), its track (-1 for a marker), its index in
    // that list before the change, and its start in samples before and after. A MIDI clip has its length before and after too.
    struct BeatMove
    {
        juce::String kind;
        int track = -1;
        int index = 0;
        juce::int64 from = 0, to = 0;
        juce::String playlist {};   // the playlist the object is on, empty for the playing one (a frozen track refuses only those)
        juce::int64 fromLength = 0, toLength = 0;
    };

    // Moves every beat-locked start to where `map` puts its beat, and gives every MIDI clip, locked or not, the samples its length in beats
    // has there. Every tempo edit calls this inside its undo step, before `tempo` becomes `map`: the lengths are read under the old one. With
    // `apply` false it only lists the moves, so a dry run can report them. Markers are sorted again after they move.
    std::vector<BeatMove> relockBeats (const TempoMap& map, bool apply);

    // Whether some clip is time-stretched: such a project is written as version 6 (an older reader would play the unstretched file).
    // Every playlist's clips count too: a stretched clip on a playlist that does not play is still in the project.
    bool anyStretched() const;

    // Whether any track has a playlist of its own: such a project is written as version 7 (a version 6 reader would not see the playlists).
    bool anyPlaylists() const;

    // Whether any track is solo-isolated or solo-safe: such a project is written as version 10 (a version 9 reader would silence the isolated).
    bool anySoloFlags() const;

    // Whether a track or a mixer scene's strip has a width other than 1: such a project is written as version 13 (a version 12 reader
    // would play it as it is, and so would drop the width).
    // Whether a MIDI clip holds a controller; `newerKinds`: one that is no control change and no pitch bend (version 16: a version 15 reader
    // would take it for controller 0).
    bool anyControllers (bool newerKinds = false) const;

    bool anyWidth() const;

    // Whether any scene holds the place of a track it does not record: such a project is written as version 15.
    bool anyAbsentStrip() const;

    // Whether any track's mute leaves its pre-fader sends: such a project is written as version 12 (a version 11 reader would silence them).
    bool anyMuteKeepsPreSends() const;

    // Whether any slot is post-fader: such a project is written as version 11 (a version 10 reader would run it before the fader).
    bool anyPostFader() const;

    // Whether any clip, playing or not, has region effects: such a project is written as version 8 (a version 7 reader would play the
    // rendered file and lose the chain that made it).
    bool anyEffects() const;

    // Whether any clip, MIDI clip or marker is beat-locked: such a project is written as version 5 (a version 4 reader would place it in samples).
    bool anyBeatLocked() const;

    // Adds a marker, kept sorted. Returns its index. A beat-locked marker keeps the beat its position is on.
    int addMarker (const juce::String& markerName, juce::int64 sample, bool beatLocked = false);

    bool removeMarker (int index, juce::String& error);

    // `movedTo` is the marker's place in the sorted list afterwards.
    bool moveMarker (int index, juce::int64 sample, juce::String& error, int* movedTo = nullptr);

    static juce::String frozenTrackError (const Track& t)
    {
        return "Track '" + t.name + "' is frozen: unfreeze track to edit plugins.";
    }

    // ---- chains ---------------------------------------------------------------------------------------------------------
    // Puts a new plugin (its own defaults) in the chain at `position` (-1 = the end), before the fader or after it.
    // `sidechainTrack` (-1 = none) is checked before the slot is inserted, so a refused one leaves the chain, undo and the dirty flag as they were.
    bool addPlugin (int track, const juce::String& query, int position, juce::String& error, bool postFader = false, int sidechainTrack = -1);

    bool removePlugin (int track, int slot, juce::String& error);

    bool movePlugin (int track, int from, int to, juce::String& error);

    bool setBypass (int track, int slot, bool bypass, juce::String& error);

    // Which side of the fader a track's or bus's slot runs on. The chain keeps its order and slot numbers; the total latency is unchanged.
    bool setPluginPoint (int track, int slot, bool postFader, juce::String& error);

    // Sets per-slot wet/dry mix (0.0 = dry, 1.0 = wet).
    // track >= 0: track chain; track == -1: monitor chain (does not dirty project); track == -2: master chain.
    bool setPluginWet (int track, int slot, float wet, juce::String& error);

    // Replaces the chain with new plugins (their defaults), in this order. All names are checked first: a wrong one changes nothing.
    bool setChain (int track, const juce::StringArray& plugins, juce::String& error);

    // Gives each of `to` the same chain as `from`, with the same settings (a copy of every plugin's state) and the same sidechain sources.
    // A source that a target cannot be keyed from (the target itself, or a loop) is left off there, with a line in `dropped`.
    bool copyChain (int from, const std::vector<int>& to, juce::String& error, juce::StringArray* dropped = nullptr);

    Slot* slotAt (int track, int slot, juce::String& error) const;

    Slot* instrumentSlot (int track, juce::String& error) const;

    // The automation of the instrument it replaces goes with that instrument; `lanesRemoved` says how many lanes that was.
    bool setTrackInstrument (int track, const juce::String& query, juce::String& error,
                             const std::function<void()>& onBeforeReplace = {}, int* lanesRemoved = nullptr);

    bool removeTrackInstrument (int track, juce::String& error, int* lanesRemoved = nullptr);

    bool bypassTrackInstrument (int track, bool bypass, juce::String& error);

    // ---- master bus FX chain --------------------------------------------------------------------------------------------
    bool addMasterPlugin (const juce::String& query, int position, juce::String& error);

    bool removeMasterPlugin (int index, juce::String& error);

    bool moveMasterPlugin (int from, int to, juce::String& error);

    bool bypassMasterPlugin (int index, bool bypass, juce::String& error);

    bool setMasterChain (const juce::StringArray& plugins, juce::String& error);

    Slot* masterSlot (int index) const;

    Slot* masterSlot (int index, juce::String& error) const;

    int masterLatencyLocked() const;

    int masterLatency() const;

    // ---- time -----------------------------------------------------------------------------------------------------------
    // ---- the monitor chain ----------------------------------------------------------------------------------------------
    // Puts a plugin in the monitor chain at `position` (-1 = the end). Message thread only: the plugin is made here.
    bool addMonitorPlugin (const juce::String& query, int position, juce::String& error);

    bool removeMonitorPlugin (int index, juce::String& error);

    // The monitor plugin at `index` (message thread: the chain changes only there).
    Slot* monitorSlotAt (int index, juce::String& error) const;

    // Moves a plugin of the monitor chain to another place in it.
    bool moveMonitorPlugin (int from, int to, juce::String& error);

    // Bypasses one plugin of the monitor chain (its own flag, saved in monitor.xml).
    bool setMonitorPluginBypass (int index, bool bypass, juce::String& error);

    // Bypasses the whole monitor chain. It does not dirty the project: the chain is not part of it.
    void setMonitorBypass (bool bypass);

    // The latency the monitor path adds (a bypassed plugin or chain adds none). The takes are not moved by it: see Record.h.
    int monitorLatency() const;

    // Runs the monitor chain in place over one playback block of any length (cut into kBlockSize pieces). The audio callback calls it after
    // processBlock and nowhere else. If the lock is busy the block is left as it is; an empty chain does nothing, nor a bypassed one once it is faded out.
    // setMonitorBypass is crossed over, never cut (that clicks): off fades out, on first runs the plugins unheard, so that the sound left in
    // them from before is gone, then fades in.
    // The plugins are never handed the device's buffer: each block is copied into monitorScratch (two channels at least, so a stereo plugin
    // always has its two, and zeros where the device has none) and copied back for the channels the device has.
    void processMonitor (juce::AudioBuffer<float>& out);
    // Playing starts or goes to another place: nothing was heard to cross over from, so the chain is on or off at once. Audio thread.
    void settleMonitor() { monitorHeard = -1.0f; settleMonitorSlots = true; }

    // The monitor chain in its own file: the plugins' names, their bypass flags and each one's settings (a plugin that is not installed keeps
    // its saved settings). The chain's own bypass is saved too. Message thread.
    bool saveMonitor (const juce::File& file, juce::String& error);

    // What a monitor chain file holds, read without making a plugin. A missing file is an empty chain; false when the file is no monitor chain, or a newer one.
    struct SavedMonitorPlugin { juce::String plugin; bool bypass = false; float wet = 1.0f; juce::MemoryBlock state; };
    static bool readMonitorFile (const juce::File& file, std::vector<SavedMonitorPlugin>& plugins, bool& bypassed, juce::String& error);

    // Replaces the monitor chain with the one in `file`. A plugin that cannot be made stays as a slot with its saved settings and a line in
    // `problems`. A missing file means an empty chain. Returns false (the chain unchanged) when the file is not a monitor chain, or is newer.
    bool loadMonitor (const juce::File& file, juce::StringArray& problems);

    // The end of the last clip of any track (and of the tails the chains do not count): what the window plays to.
    juce::int64 length() const;
    juce::int64 endOfAudio() const { return length(); }
    // Message thread (the audio thread reads cachedMaxLatency, kept by updateLatenciesLocked).
    int maxLatency() const;
    // How late the mix leaves the master chain: the longest route's latency and the master chain's. Message thread.
    int mixLatency() const { const juce::ScopedLock sl (lock); return maxLatency() + masterLatencyLocked(); }

    // Whether the track is heard: not muted, and (when anything is soloed) soloed or solo-isolated.
    static bool audible (const Track& t, bool anySolo)
    {
        return ! t.mute && (! anySolo || t.solo || t.soloIsolate);
    }
    bool audible (const Track& t) const;

    // The gains of a balance pan: the far side is attenuated, the near side is untouched (so the centre is unity and a track is never
    // louder for being panned). pan -1 is hard left: nothing in the right.
    static void panGains (float pan, float& left, float& right);

    // The stereo width (mid and side: the mid is kept, the side is scaled by width) as the gains of the two inputs in each output:
    // left' = same * left + cross * right, right' = cross * left + same * right. Width 1 is the identity (1, 0), 0 is mono (0.5, 0.5),
    // -1 swaps the channels (0, 1). Applied before the fader, so the pre-fader sends, which read the chain's output, never hear it.
    static void widthGains (float width, float& same, float& cross);

    // ---- layers (F3) ----------------------------------------------------------------------------------------------------------
    // A clip that plays: not muted, with audio, and a length. Only these cover a clip, or are covered by one.
    static bool clipPlays (const Clip& c)
    {
        return ! c.mute && c.audio != nullptr && c.length > 0;
    }

    // Whether clip u (index ui) is on top of clip c (index ci): a higher layer, or the same layer and a later index in the track.
    static bool isUpperOf (const Clip& u, size_t ui, const Clip& c, size_t ci)
    {
        return u.layer > c.layer || (u.layer == c.layer && ui > ci);
    }

    // The length of an edge's fade in layered mode: the clip's own fade or the crossfade, whichever is longer, at most half the clip so the
    // two edges never meet. Zero is no fade.
    static juce::int64 edgeLength (juce::int64 fade, int crossfadeSamples, juce::int64 length)
    {
        return juce::jmin (juce::jmax ((juce::int64) crossfadeSamples, fade), length / 2);
    }

    // The share of a lower clip that the upper clip u lets through at timeline sample s: cos (pi/2 * p / r) over u's start edge, 0 under u,
    // cos (pi/2 * (len - p) / r) over its end edge, and 1 outside u. Paired with u's own sin edge (sin^2 + cos^2 = 1) the crossfade keeps
    // the power. A zero-length edge has no ramp, so there is no division by it.
    static float coverAt (const Clip& u, juce::int64 s, int crossfadeSamples);

    // The clip gain line in dB at source sample `at`: linear in dB between the points, held flat before the first and after the last. The
    // points are sorted by `at`; with none the line is 0 dB. The arrangement draws the same line this returns.
    static float gainLineDbAt (const std::vector<ClipGainPoint>& pts, juce::int64 at);

    // The same line as linear gain, as the mix multiplies it in.
    static float gainLineAt (const std::vector<ClipGainPoint>& pts, juce::int64 at)
    {
        return pts.empty() ? 1.0f : juce::Decibels::decibelsToGain (gainLineDbAt (pts, at), -100.0f);
    }

    // The edges of clip ci that sit over a lower clip: a lower clip sounds inside the edge's fade region. Such an edge fades with
    // sin (pi/2 * p / r), the complement of the lower clip's cover, in place of its linear fade. in = the start edge, out = the end edge.
    struct Edges
    {
        bool in = false, out = false;
        juce::int64 rIn = 0, rOut = 0;
    };

    static Edges edgesOf (const std::vector<Clip>& clips, size_t ci, int crossfadeSamples);

    // The uppers of one clip that a block is checked against come from a fixed list of this size; more than this are looked up per sample.
    static constexpr size_t kMaxCover = 16;

    // A clip mixed sample by sample, for a clip with a gain line, an upper clip over it in this block, or a sin edge over a lower clip. The
    // arithmetic is the fast path's (gain, then the fades) with the cover and the gain line multiplied in. No allocation, no lock, no IO.
    static void mixClipPerSample (const std::vector<Clip>& clips, size_t ci, juce::int64 start, juce::int64 from, juce::int64 to,
                                  juce::int64 sFrom, juce::int64 sTo, float gain, bool layered, int crossfadeSamples,
                                  const Edges& edges, juce::AudioBuffer<float>& dest, int channels);

    // The clips of a track on [start, start + n), summed into `dest` (cleared first; n <= dest's length). Muted clips and clips without
    // audio are silent. A clip is gain, then the linear fades at its start and end, inside the clip only. Used by the real time path and
    // the render alike, so both hear the same thing.
    // Layered (F3): an upper clip (isUpperOf) covers the clips under it, so under it a lower clip is silent, and at its edges the two cross
    // over with an equal-power cos/sin pair. With `layered` off this is the plain sum. A clip that no upper clip overlaps in the block, no
    // edge of it lies over a lower clip, and that has no gain line takes the fast path below: the sum's own code.
    static void mixClipList (const std::vector<Clip>& clips, juce::int64 start, int n, juce::AudioBuffer<float>& dest,
                             bool layered, int crossfadeSamples);

    static void mixClips (const Track& t, juce::int64 start, int n, juce::AudioBuffer<float>& dest, bool layered, int crossfadeSamples)
    {
        mixClipList (t.clips, start, n, dest, layered, crossfadeSamples);
    }

    // The sustain pedal, the pitch bend and the channel pressure of each channel as the clips that play have left them before `at`: up and centred when none has set them.
    struct HeldControllers
    {
        std::array<int, 16> pedal {}, bend {}, pressure {};
    };
    // A clip's controllers are in order of time wherever they come from (Editor, the project's reader, a take, a MIDI file), so a block finds
    // its own without walking a take's hundred thousand. The first one at `sample` or later.
    static std::vector<MidiController>::const_iterator firstControllerFrom (const MidiClip& mc, const TempoMap& map, double clipStartBeats, double sample)
    {
        return std::partition_point (mc.controllers.begin(), mc.controllers.end(), [&] (const MidiController& c) { return map.beatsToSamples (clipStartBeats + c.beat) < sample; });
    }
    static HeldControllers heldControllers (const std::vector<MidiClip>& midiClips, const TempoMap& map, juce::int64 at);

    // Sends the pedal, the bend and the pressure of these channels (a bit each) as heldControllers has them: for a clip that set them and stopped playing, so its
    // own pedal-up never comes. A pedal, a wheel or a key that is held live keeps its value.
    static void restateControllers (const std::vector<MidiClip>& midiClips, const TempoMap& map, juce::int64 at, juce::uint16 channels, const LiveHeld& live, juce::MidiBuffer& dest);

    // Each note of the clip as it plays: fn (first sample, note-off sample, channel, pitch, velocity), cut to the clip.
    template <class Fn>
    static void forEachPlayedNote (const MidiClip& mc, const TempoMap& map, Fn&& fn)
    {
        const juce::int64 clipEnd = mc.end();
        const double clipStartBeats = map.samplesToBeats ((double) mc.start);
        for (const auto& note : mc.notes)
        {
            if (! std::isfinite (note.startBeat) || ! std::isfinite (note.durationBeats)
                || note.durationBeats <= 0.0 || note.velocity <= 0)
                continue;
            const double onS = map.beatsToSamples (clipStartBeats + note.startBeat);
            const double offS = map.beatsToSamples (clipStartBeats + note.startBeat + note.durationBeats);
            if (! std::isfinite (onS) || ! std::isfinite (offS) || onS >= (double) clipEnd || offS <= (double) mc.start)
                continue;
            const juce::int64 onSample = onS <= (double) mc.start ? mc.start : (juce::int64) std::llround (onS);
            const juce::int64 offSample = offS >= (double) clipEnd ? clipEnd : (juce::int64) std::llround (offS);
            if (onSample >= clipEnd || offSample <= onSample)
                continue;
            fn (onSample, offSample, juce::jlimit (1, 16, note.channel), juce::jlimit (0, 127, note.pitch), (juce::uint8) juce::jlimit (1, 127, note.velocity));
        }
    }

    static void collectMidiEvents (const std::vector<MidiClip>& midiClips, const TempoMap& map,
                                   juce::int64 start, int n, juce::MidiBuffer& dest,
                                   bool triggerSpanning = false, const BasicSynth* activeSynth = nullptr, const ActiveNoteMask* resume = nullptr);

    static void appendLiveMidiSlice (const juce::MidiBuffer& live, int offset, int count, juce::MidiBuffer& dest);

    // Whether every buffer of these tracks can be resampled from `old` to `rate`: the reason in `error` when one would not fit the resampler.
    static bool canResampleTracks (const std::vector<std::unique_ptr<Track>>& list, double old, double rate, juce::String& error);

    // Makes `rate` the session's rate (the device's, see the window). Message thread. Without clip audio it only sets the rate. With audio, every
    // buffer of the pool is resampled once (a buffer shared by clips stays shared), and every clip, marker and the loop is scaled to the new
    // rate in samples (so it keeps its seconds; a clip keeps at least one sample). Then every plugin of every track and the monitor chain
    // is set up again for the new rate. The undo steps are not converted: the window clears them. A rate that is the same changes nothing.
    // A rate whose resampled length would overflow int is refused whole, before anything changes.
    bool adoptRate (double rate, juce::String& error);

    // ---- playing --------------------------------------------------------------------------------------------------------
    // Sets every plugin up for `sampleRate` and the block size, for real time or (nonRealtime) for rendering.
    void prepare (bool nonRealtime);

    // Clears the real-time latency compensation delay rings of every track (for example after a seek so stale audio is not heard).
    void clearDelayRings();

    // Audio thread: asks the next rolling block that gets the lock to clear the delay lines (and, with synths, to reset the synths) before it
    // renders. The audio thread does not wait for the lock itself; a block the lock misses leaves the request pending.
    void requestDelayClear (bool synths) noexcept;

    // Audio thread: true while a requested clear has not happened yet (the block that asked for it missed the lock). The transport mutes
    // such a block and starts its fade in again, so the fade counts from the block that clears the lines.
    bool delayClearPending() const noexcept
    {
        return clearLinesRequest.load();
    }

    // One send of t, from `src` (its scratch before the fader, its post-fader output after it) into the send's bus, after the send's own
    // compensation line. A muted send still feeds its line, at gain 0, so unmuting it finds the right audio in the line. Audio thread.
    void sendBlock (Track& t, size_t si, const juce::AudioBuffer<float>& src, int count);

    // Empties every compensation line of t (a track that is skipped, or the lines' reset); the delays stay.
    static void clearDelayLines (Track& t);

    // `out` is overwritten with [start, start + n) of the session (two channels, cut into kBlockSize pieces so every plugin and track
    // scratch stays within kBlockSize; n <= 0 does nothing). No loop here: the caller splits blocks at the loop's end. Audio thread.
    void processBlock (juce::AudioBuffer<float>& out, juce::int64 start);

    // One chunk (at most kBlockSize frames) of a locked processBlock: where it starts on the timeline and in the output.
    struct BlockChunk
    {
        juce::int64 blockStart;
        int done;
        int count;
        int channels;
        bool resumeSpanning;   // the first chunk after a block the lock missed (see runChain)
        bool rolling;          // the rolling pass (false: the stopped pass, see processMonitoringOnly)
        juce::AudioBuffer<float>* out;
    };

    // A counting semaphore that the audio thread posts and a worker waits on. No mutex or condition variable is involved on either side
    // (dispatch_semaphore on macOS, sem_t elsewhere; sem_init is not available on macOS).
    class WakeSignal
    {
    public:
        WakeSignal()
        {
#if defined(__APPLE__)
            sem = dispatch_semaphore_create (0);
#else
            sem_init (&sem, 0, 0);
#endif
        }
        ~WakeSignal()
        {
#if defined(__APPLE__)
            dispatch_release (sem);
#else
            sem_destroy (&sem);
#endif
        }
        WakeSignal (const WakeSignal&) = delete;
        WakeSignal& operator= (const WakeSignal&) = delete;

        void post() noexcept
        {
#if defined(__APPLE__)
            dispatch_semaphore_signal (sem);
#else
            sem_post (&sem);
#endif
        }
        void wait() noexcept
        {
#if defined(__APPLE__)
            dispatch_semaphore_wait (sem, DISPATCH_TIME_FOREVER);
#else
            while (sem_wait (&sem) != 0) {}   // EINTR: wait again
#endif
        }

    private:
#if defined(__APPLE__)
        dispatch_semaphore_t sem;
#else
        sem_t sem;
#endif
    };

    // The scheduler's workers (parallelTracks on): a fixed set of real-time threads made off the audio thread, each woken by its own WakeSignal
    // for one level. A worker runs renderNodeFirst on nodes that the level hands out by an atomic index, and the audio thread takes nodes too.
    // The level's barrier is two counts: the nodes finished and the woken workers that went back to sleep, so no worker is still in a level
    // when the next one starts. Joined in the destructor (the session rebuilds the pool when the device or the setting changes).
    class NodeWorkers
    {
    public:
        NodeWorkers (Session& s, int count, const juce::AudioWorkgroup* group, double rate) : session (s), workgroup (group)
        {
            const int fault = workerStartFault.load (std::memory_order_relaxed);
            for (int i = 0; i < count; ++i)
            {
                auto w = std::make_unique<Worker> (*this);
                // A worker that does not start is dropped: a level waits for the workers it woke, so only the started ones may be counted.
                // A real-time start that fails falls back to a normal thread at the highest priority.
                bool started = fault == 0 && w->startRealtimeThread (juce::Thread::RealtimeOptions{}.withApproximateAudioProcessingTime (kBlockSize, rate));
                if (! started && fault != 2)
                    started = w->startThread (juce::Thread::Priority::highest);
                if (started)
                    workers.push_back (std::move (w));
            }
            // A thread that has just been made may run much later on a busy machine, and a block that woke it would wait for that. Bounded: a pool that is
            // not ready by then works as it did, with that wait.
            for (int ms = 0; ms < 500 && readyWorkers.load (std::memory_order_acquire) < (int) workers.size(); ++ms)
                juce::Thread::sleep (1);
        }

        ~NodeWorkers()
        {
            stopping.store (true, std::memory_order_release);
            for (auto& w : workers)
                w->wake.post();
            for (auto& w : workers)
                w->stopThread (-1);   // joins: each worker leaves its loop and its workgroup
        }

        NodeWorkers (const NodeWorkers&) = delete;
        NodeWorkers& operator= (const NodeWorkers&) = delete;

        int workerCount() const noexcept { return (int) workers.size(); }

        // Audio thread: the first parts of `nodes` (one level's tracks that are not serial), with up to workerCount() workers. The caller
        // takes nodes too, so a level of n nodes wakes at most n - 1 workers; the caller waits for every node and every woken worker.
        void runLevel (const std::vector<int>& nodes, const BlockChunk& c) noexcept
        {
            const int total = (int) nodes.size();
            const int woken = juce::jmax (0, juce::jmin ((int) workers.size(), total - 1));
            levelNodes = nodes.data();
            levelTotal = total;
            levelChunk = &c;
            nextIndex.store (0, std::memory_order_relaxed);
            doneNodes.store (0, std::memory_order_relaxed);
            acked.store (0, std::memory_order_relaxed);
            for (int i = 0; i < woken; ++i)   // the post publishes the fields above to the worker
                workers[(size_t) i]->wake.post();
            drain();
            while (doneNodes.load (std::memory_order_acquire) < total || acked.load (std::memory_order_acquire) < woken)
                std::this_thread::yield();
        }

    private:
        struct Worker : public juce::Thread
        {
            explicit Worker (NodeWorkers& o) : juce::Thread ("Olympus track worker"), owner (o) {}
            void run() override { owner.serve (wake); }
            NodeWorkers& owner;
            WakeSignal wake;
        };

        // Worker thread: joins the device's workgroup once (when it has one), then runs one level per wake-up.
        void serve (WakeSignal& wake) noexcept
        {
            juce::ScopedNoDenormals noDenormals;   // the same float results as the audio thread (its own denormal state)
            juce::WorkgroupToken token;
            if (workgroup != nullptr && *workgroup)
                workgroup->join (token);
            readyWorkers.fetch_add (1, std::memory_order_release);
            for (;;)
            {
                wake.wait();
                if (stopping.load (std::memory_order_acquire))
                    return;
                drain();
                acked.fetch_add (1, std::memory_order_release);
            }
        }

        // Any thread: takes nodes of the current level until none is left, and renders the first part of each.
        void drain() noexcept
        {
            for (;;)
            {
                const int idx = nextIndex.fetch_add (1, std::memory_order_relaxed);
                if (idx >= levelTotal)
                    return;
                // the node's flag is the second part's go-ahead (runNodesOfChunk), so it is stored where the caller reads it after the barrier
                session.nodeActive[(size_t) levelNodes[idx]] = session.renderNodeFirst (levelNodes[idx], *levelChunk);
                doneNodes.fetch_add (1, std::memory_order_release);
            }
        }

        Session& session;
        const juce::AudioWorkgroup* workgroup;
        std::vector<std::unique_ptr<Worker>> workers;
        std::atomic<bool> stopping { false };
        std::atomic<int> readyWorkers { 0 };
        const int* levelNodes = nullptr;
        int levelTotal = 0;
        const BlockChunk* levelChunk = nullptr;
        std::atomic<int> nextIndex { 0 }, doneNodes { 0 }, acked { 0 };
    };

    // Audio thread: runs the scheduler over one chunk. Serial (the topological loop, as before the scheduler) unless parallelTracks is on and
    // the graph has levels. With it on, a level's first parts run on the workers, then its second parts and the serial-only nodes run here
    // in the topological order. Within a level the first parts are independent; the second parts (every write into a shared destination)
    // run in the topological order, so the sums match the serial loop.
    void runNodesOfChunk (const BlockChunk& c);

    // Part one of a node: its clips or input, its MIDI and chain, the polarity and the fader and pan into its postScratch. It writes only the
    // node's own buffers, its peaks and its clocks. Returns false when the node is silent for this chunk (then there is no part two).
    bool renderNodeFirst (int ti, const BlockChunk& c);

    // Part two of a node, in the serial loop's order: its pre-fader sends (from its scratch), its post-fader sends, then its main output's line.
    // Every write into a shared destination (a bus, the device's output) is here, and the levels make the destinations' adds come in topological order.
    void renderNodeSecond (int ti, const BlockChunk& c);

    // Audio thread, under `lock`, at the end of a locked block: the block's load and each node's share of it, then the nodes' clocks are
    // cleared for the next block. Without a sample rate there is no block time to divide by, so nothing is counted.
    void recordEngineBlock (juce::int64 began, int n) noexcept;
    void clearEngineStatsLocked() noexcept;             // and lets go of a pending request, last
    EngineLoad readEngineNode (const EngineNode& node) const noexcept;   // zero while a reset is pending

    // The stopped transport (F6): what the monitoring tracks hear, through their chains, the buses, the master chain and the fader, as
    // processBlock makes it, with no clips, no MIDI, no metronome and no move of the playhead (`start` is the held position). The caller runs
    // processMonitor after it, as for playback. Audio thread.
    void processMonitoringOnly (juce::AudioBuffer<float>& out, juce::int64 start);

    // Audio thread, the transport stopped with nothing to play them (no monitoring track, no armed MIDI track): the notes of the block are taken out
    // of both FIFOs and dropped, so that a track armed later does not sound them all at once.
    void dropLiveMidi (int n) noexcept;

    // Audio thread. The hardware notes of a block that the take keeps: note on and off, control changes (all but the channel mode
    // messages, 120 and up), pitch bend, both pressures and program changes, each at `start` plus its offset in the block.
    // Allocates nothing, takes no lock.
    void captureMidiInput (const juce::MidiBuffer& input, juce::int64 start) noexcept;

    // ---- rendering ------------------------------------------------------------------------------------------------------
    // Who else can bring audio files back into the project: each editor's undo and redo steps, and the named snapshots of the server and of the
    // window. `collect` adds their paths and `where` says what they are; the owner puts itself here while it lives.
    struct FileKeeper
    {
        const void* owner = nullptr;
        juce::String where;
        std::function<void (std::set<juce::String>&)> collect;
    };
    std::vector<FileKeeper> historyFiles;
    void addFileKeeper (FileKeeper keeper);
    void removeFileKeeper (const void* owner);

    // False, with the reason, when one of `targets` is a file the session uses: the audio of a clip (in any playlist), the original a clip's
    // effects were rendered from, or a frozen track's audio. Writing there would replace the recording with the render. The files of the edits
    // in the undo history, of the clipboard and of the named snapshots count too: an undo, a paste or a restore would bring the clip back over the render.
    bool canWriteOver (const std::vector<juce::File>& targets, juce::String& error) const;

    // The name of a track's stem, without its extension, and the names of the stems a render would write now (the audible tracks). Under the lock.
    juce::String stemNameLocked (int track) const
    {
        return juce::String (track + 1).paddedLeft ('0', 2) + "-" + juce::File::createLegalFileName (tracks[(size_t) track]->name);
    }
    juce::StringArray stemNamesLocked() const;

    // Writes every audible track as a WAV of its own (named `NN-track.wav`, after its clips, chain, fader and pan, aligned to the audio:
    // the chain's latency is taken off the front; no master gain), and the mix (the stems summed, with the master gain). All tracks run
    // together, block by block, which is what a plugin that listens to the others (Hestia's bus) needs. `progress` gets 0..1 and returns
    // false to stop. Covers [0, length() + tail). The files are written under temporary names and take their own when the whole run
    // succeeded, so a stop or an error leaves an earlier render as it was; a file the session uses is refused before anything is written.
    bool renderStems (const RenderOptions& options, RenderResult& result, juce::String& error, const std::function<bool (float)>& progress = {});

    // ---- the project file -----------------------------------------------------------------------------------------------
    // Every slot's state is read from its plugin at this moment. A clip keeps its file even when the audio is missing.
    // The clips and MIDI clips of a track or of one playlist, as <Clip> and <MidiClip> children of `e`. One writer for both, so a playlist
    // reads back as the track's own clips do (readClipsXml).
    static void writeClipsXml (juce::XmlElement* e, const std::vector<Clip>& clips, const std::vector<MidiClip>& midiClips, const juce::File& relativeTo, bool forUndo);

    std::unique_ptr<juce::XmlElement> toXml (const juce::File& relativeTo, bool forUndo = false) const;

    bool save (const juce::File& file, juce::String& error);

    // Writes the project to `file` and leaves the session as it is: the name, the project file and the dirty flag do not change (the
    // autosave, Olympus' MainComponent). Holds the lock while the XML is made, like save(); the file is written beside and moved over.
    bool saveCopy (const juce::File& file, juce::String& error);

    // Reads a project. A clip whose audio is gone stays (silent, with its length) and a plugin that is not installed stays (passed
    // through), both with their settings, so saving again loses nothing; each is a line in `warnings`. A version 1 track (one file, no
    // clips) becomes one clip at sample 0 covering the whole file.
    bool load (const juce::File& file, juce::String& error);

    // Restores tracks, master chain and timeline state from an XML snapshot (structural undo/redo) without touching projectFile, monitor or undo.
    // An XML written at another sample rate is read at its own rate and then converted by adoptRate, as a project opened under a device at
    // another rate is: its positions count that rate's samples. False (the reason in `why`) changes nothing.
    bool restoreEditXml (const juce::XmlElement& xml, juce::StringArray* warningsOut = nullptr, juce::String* why = nullptr);

    // The settings of one plugin as it is now.
    // Message thread. Reads every plugin's state BEFORE the caller takes `lock`, so a sampler's multi-megabyte state is not copied while the audio
    // callback's try-lock fails (a dropped block). Only the message thread changes a chain, so the slots cannot move meanwhile. stateOf then
    // answers from this map; the guard clears it, so a later edit never sees an old state.
    struct StatePrefetch
    {
        explicit StatePrefetch (const Session& owner) : session (owner)
        {
            if (! juce::MessageManager::getInstance()->isThisTheMessageThread())
                return; // another thread reads under the lock, as before
            const auto take = [this] (const Slot& slot)
            {
                if (slot.instance != nullptr)
                    slot.instance->getStateInformation (session.prefetched[&slot]);
            };
            for (const auto& t : session.tracks)
            {
                if (t->instrument != nullptr) take (*t->instrument);
                for (const auto& sl : t->chain) take (*sl);
            }
            for (const auto& sl : session.masterChain) take (*sl);
            for (const auto& sl : session.monitor) take (*sl);
        }
        ~StatePrefetch() { session.prefetched.clear(); }
        StatePrefetch (const StatePrefetch&) = delete;
        StatePrefetch& operator= (const StatePrefetch&) = delete;
        const Session& session;
    };
    mutable std::unordered_map<const Slot*, juce::MemoryBlock> prefetched;

    juce::MemoryBlock stateOf (const Slot& s) const;

    // Everything an edit can change (tracks' clips and mix, master, timeline), copied out for undo.
    EditState captureEdit() const;

    // What the clips of a track hold down where the last block ended: the notes that have started and whose note-off is still to come, and the pedal and bend.
    struct Sounding
    {
        std::vector<int> notes; // (channel - 1) * 128 + pitch, sorted; a pitch two clips hold is there twice
        HeldControllers controllers;
    };
    mutable int midiClipsScanned = 0;   // how many clips it has read, for the tests: it runs twice in every step of a drag
    static constexpr int kAllTracks = -1;
    std::vector<Sounding> soundingLocked (int only = kAllTracks) const;   // of every track, or of one: the others are empty then

    // After an edit of the clips, with what sounded before it: a note no clip holds any more (its clip was cut, moved or muted, the note deleted or
    // transposed) will never get its note-off, so it ends in the next block, and a pedal or bend whose clip went goes back to what the clips say now
    // (runChain). Nothing else on the track is touched, but a note that another clip holds at the same pitch starts again. A note that is held again before that
    // block (a clip dragged off and back) goes on. `only`: what `before` was taken with. Under the lock.
    void releaseStoppedLocked (const std::vector<Sounding>& before, int only = kAllTracks);

    // Puts an edit back. Ignored when the number of tracks is not the one the edit was taken with (tracks are not undone).
    void restoreEdit (const EditState& e);

    // An empty session under a name: no tracks, no audio pool, the timeline at its defaults. Plugins stop listening to the playhead.
    void newProject (const juce::String& projectName);

    // What the session holds, as the MCP server and the tests read it.
    juce::var describe() const;

    // Tells the model whether a slot's plugin will do anything: `licensed` (false when the user listed it in Settings::unlicensedPlugins),
    // `usable` (installed, licensed and not refused by the stereo check) and, when it is not usable for a licence reason, `licence_warning`.
    // An unlicensed plugin still loads, so without this it would look like a working one.
    void addLicence (juce::DynamicObject& o, const Slot& s) const;

    // Why a slot holds no instance, for anything that describes it: a plugin the catalog here does have was refused by the stereo check
    // with the settings it saved; one the catalog does not have is not installed. catalog.has is the very lookup create() used, so the
    // two can never disagree about what is installed.
    juce::String slotProblem (const Slot& s) const
    {
        return catalog.has (s.plugin) ? "cannot run in stereo with its saved settings" : "not installed on this machine";
    }

    // Makes a slot for a plugin. With `state`, the plugin is given those settings. Null, with the reason, if the plugin cannot be made.
    std::unique_ptr<Slot> makeSlot (const juce::String& pluginName, const juce::MemoryBlock* state, juce::String& error, double rate = 0.0, bool allowSidechain = true);

    // Message thread (the window's timer): true once after a plugin reported a change of its latency. The caller then calls updateLatencies(),
    // so the tracks' delays and the take compensation follow the new latency.
    bool takeLatencyChange() { return latencyWatch.changed.exchange (false); }

    // The playhead the plugins read (a plugin that listens to the transport sees this one). The audio thread sets it in processBlock, so
    // a plugin never reads the tempo map itself.
    struct Head : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setTimeInSamples (position.load());
            info.setIsPlaying (playing.load());
            info.setBpm (bpm.load());
            TimeSignature signature;
            signature.numerator = numerator.load();
            signature.denominator = denominator.load();
            info.setTimeSignature (signature);
            info.setPpqPosition (ppq.load());
            info.setIsLooping (looping.load());
            if (looping.load())
            {
                LoopPoints points;
                points.ppqStart = loopStart.load();
                points.ppqEnd = loopEnd.load();
                info.setLoopPoints (points);
            }
            return info;
        }
        void set (juce::int64 p, bool isPlaying) { position = p; playing = isPlaying; }
        void set (juce::int64 p, bool isPlaying, double bpmNow, double ppqNow) { set (p, isPlaying); bpm = bpmNow; ppq = ppqNow; }
        void setTimeSignature (int num, int den) { numerator = num; denominator = den; }
        void setIsLooping (bool on) { looping = on; }
        void setLoopPoints (double startPpq, double endPpq) { loopStart = startPpq; loopEnd = endPpq; }

        std::atomic<juce::int64> position { 0 };
        std::atomic<bool> playing { false }, looping { false };
        std::atomic<double> bpm { 120.0 }, ppq { 0.0 }, loopStart { 0.0 }, loopEnd { 0.0 };
        std::atomic<int> numerator { 4 }, denominator { 4 };
    };
    Head head;

    void updateLatencies() { const juce::ScopedLock sl (lock); updateLatenciesLocked(); }

    // Message thread: the setting (Settings.h, parallelTracks). On, processBlock runs the scheduler with the workers; off, the serial loop. The
    // two give the same bytes (tests [91]). Takes the lock, so a change lands between two blocks.
    void setParallelTracks (bool on);
    bool parallelTracks() const noexcept { return parallelTracksOn.load (std::memory_order_relaxed); }
    // The pool's size (0: none, or the setting is off). The message thread reads it; the pool is rebuilt under the lock.
    int trackWorkers() const noexcept { return workerCountNow.load (std::memory_order_relaxed); }
    // Check hook, read when a pool's workers start: 1 makes the real-time start fail (a plain thread is tried), 2 makes every start fail.
    // The app never sets it; tests [91] do.
    static inline std::atomic<int> workerStartFault { 0 };
    // Message thread, as the device starts (before its callbacks run): the device's workgroup for the workers, and the pool made again with it.
    void setDeviceWorkgroup (juce::AudioWorkgroup&& group);

    // Message thread, under the lock: every missing plugin of the tracks and of the monitor chain gets another try, since a scan may have found
    // it since. One that now loads takes its slot and is given the saved state the slot kept. Returns how many came back.
    int retryMissing();

    bool hasMissingAudio() const;

    static juce::File findAudioFileByName (const juce::String& fileName, const juce::File& searchRoot, int maxDepth = 3);

    std::shared_ptr<const juce::AudioBuffer<float>> loadPooledLocked (const juce::File& file, juce::String& error);

    void finishRelinkLocked()
    {
        updateLatenciesLocked();
    }

    // Gives `clip` the audio of `newFile`. A stretched clip is rendered again from it with its own stretch; a stretch the new file cannot
    // take is dropped with a line in `warnings`, as a project load does.
    void relinkClipLocked (Clip& clip, const juce::File& newFile, std::shared_ptr<const juce::AudioBuffer<float>> buf);

    int rescanMissingAudioLocked (const juce::File& searchRoot, juce::String& error);

    int rescanMissingAudio (const juce::File& searchRoot, juce::String& error);

    void pruneResolvedAudioWarningsLocked();

private:
    juce::AudioFormatManager formats;
    juce::AudioBuffer<float> masterScratch;  // masterChain's view of a block (channels x kBlockSize), sized here, never in the callback
    juce::AudioBuffer<float> monitorScratch; // the monitor chain's view of a block (kMaxMonitorChannels x kBlockSize), sized here, never in the callback
    float monitorHeard = -1.0f;              // how much of the monitor chain is heard, 0..1 (-1: no switch to cross over yet). Audio thread
    int monitorRunIn = 0;                    // samples the chain still runs unheard after it was switched on (-1: it was off). Audio thread
    bool settleMonitorSlots = false;         // settleMonitor's ask for the chain's plugins, done by processMonitor under the lock
    juce::AudioBuffer<float> snapshotScratch;
    juce::MidiBuffer midiScratch;
    juce::MidiBuffer snapshotMidiScratch;
    juce::MidiBuffer liveMidiScratch;
    LiveHeld liveHeld;                   // what is held down live, whether or not a track played it (audio thread only)
    juce::MidiBuffer inputMidiScratch;   // the hardware input's events of the block: captured, then appended to liveMidiScratch
    std::array<std::atomic<int>, 2> snapshotReaders {};
    // one per track, sized for 256 tracks: the missed-block fallback runs while another thread holds the lock, so the array cannot be resized there
    std::array<BasicSynth, 256> fallbackSynths {};
    bool lastBlockWasFallback = false;
    size_t lastFallbackTrackCount = 0;
    juce::uint32 trackOrder = 0, lastFallbackTrackOrder = 0;   // raised when a track number may have become another track's (fallbackSynths go by number)
    juce::int64 lastProcessedEnd = -1;
    // false only inside processMonitoringOnly (the stopped pass). Atomic because renderStems and freezeTrack run on the message thread and read
    // it too; they never monitor, because monitoringInput checks rendering() and the frozen flag first, so the value they read does not matter.
    std::atomic<bool> rollingPass { true };
    // requestDelayClear's flags: set by the audio thread, consumed by processBlock under the lock (rolling pass only)
    std::atomic<bool> clearLinesRequest { false }, resetSynthsRequest { false };
    const float* const* liveInputs = nullptr;             // setLiveInputs: the device's inputs of this block, by absolute number
    int liveInputCount = 0, liveInputSamples = 0;
    std::vector<int> cachedTopoOrder;
    std::vector<int> cachedInLat;
    std::vector<int> cachedOutLat;
    int cachedMaxLatency = 0;                 // the longest route (maxLatency), kept for the audio thread
    DelayLine clickDelay;                     // the metronome's: the longest route's and the master chain's latency (updateLatenciesLocked)
    std::vector<bool> cachedAudibleScratch, cachedPreOnlyScratch;   // preOnly: muted, but its pre-fader sends still sound
    // The scheduler (computeScheduleLocked): the levels in topological order, the tracks that run on the audio thread whatever the workers do,
    // and a flag that the levels are usable (false: a cycle, or levels out of topological order, and the serial loop runs).
    std::vector<std::vector<int>> cachedLevels;
    std::vector<bool> cachedSerialOnly;
    std::vector<char> nodeActive;   // per track, this chunk: its first part rendered (see runNodesOfChunk)
    std::vector<std::vector<int>> cachedLevelParallel;   // per level: its tracks that are not serial-only (the workers' share)
    bool cachedParallelOk = false;
    std::atomic<bool> parallelTracksOn { false };        // the setting (Settings.h parallelTracks), read by the audio thread
    std::atomic<int> workerCountNow { 0 };               // the pool's size, for the stats and describe(); written under lock
    juce::AudioWorkgroup deviceWorkgroup;                // the device's workgroup, joined by the workers (empty: none)
    std::unique_ptr<NodeWorkers> nodeWorkers;            // made and destroyed under lock (rebuildWorkersLocked)

    // The audio pool: a file's buffer, shared by the clips that play it. Held weakly, so a buffer goes when its last clip does.
    // Message thread only; the audio thread never reads it.
    using Pool = std::map<juce::String, std::weak_ptr<const juce::AudioBuffer<float>>>;
    Pool pool;

public:
    // How late a track's input arrives: 0, or for a bus the longest latency of what feeds it. Under the lock.
    int inputLatencyLocked (int track) const
    {
        std::vector<int> order, inLat, outLat;
        computeRoutingLocked (order, inLat, outLat);
        return inLat[(size_t) track];
    }

    // The stretch cache is read and written by the editor under the lock.
    // The stretched audio of a source with these parameters, if a live clip holds one (see StretchCacheEntry).
    std::shared_ptr<const juce::AudioBuffer<float>> findStretched (const std::shared_ptr<const juce::AudioBuffer<float>>& source, double rate, double ratio, double pitch,
                                                                   bool fast, const std::vector<StretchWarp>& warp);

    void rememberStretched (const std::shared_ptr<const juce::AudioBuffer<float>>& source, double rate, double ratio, double pitch, bool fast,
                            const std::vector<StretchWarp>& warp, const std::shared_ptr<const juce::AudioBuffer<float>>& audio);

    // The audio of a clip whose source and stretch are set: found in the cache or rendered now. Message thread, with `lock` held.
    std::shared_ptr<const juce::AudioBuffer<float>> stretchedAudioLocked (const Clip& c, double rate);

    std::vector<StretchCacheEntry> stretchCache;
private:

    // The buffer of a file from the pool, or read now at `rate` (0 = the file's own rate, which is then written to `rate`).
    std::shared_ptr<const juce::AudioBuffer<float>> pooledAudio (const juce::File& file, double& rate, juce::String& error);

    // Reads a file as two channels at `wantedRate` (0 = keep the file's rate); `rateOut` is the rate of the result.
    bool readAudio (const juce::File& file, double wantedRate, juce::AudioBuffer<float>& out, double& rateOut, juce::String& error);

    // Two channels of `raw` at `fromRate`, as two channels at `toRate` (Lagrange interpolation; the one resampler of the session).
    static juce::AudioBuffer<float> resampled (const juce::AudioBuffer<float>& raw, double fromRate, double toRate);

    static juce::File resolveSavedFile (const juce::String& relAttr, const juce::String& pathAttr, const juce::File& base);

    // The beat ticks of a beat-locked element. True when it has a valid one (a whole number of ticks, 0 or more, not past the last beat the
    // map allows); an attribute that is not one leaves the element sample-locked and sets `warning`, so the load says so.
    static bool readBeatTicks (const juce::XmlElement& e, juce::int64& ticks, juce::String& warning);

    // One clip from a project element. A version 1 track is read as its own clip: the whole file at sample 0.
    // `index` is the clip's place in its track: a clip without a layer attribute (version 3 and older) is on the layer of its index.
    Clip readClip (const juce::XmlElement& e, const juce::File& base, double& rate, bool legacy, const juce::String& trackName, juce::StringArray& problems,
                   int index);

    void setSampleRateLocked (double r);

    // Stereo main buses, optional stereo 2nd input bus (sidechain) kept enabled when stereo-compatible (unless disabled),
    // every other bus disabled, then the rate and the block, then the verdict. Returns false when the plugin does not run stereo
    // as set up here (see runsStereo): it is set up all the same, so a slot that is kept is never handed a buffer after releaseResources().
    bool configure (juce::AudioPluginInstance& p, double rate, bool nonRealtime, bool allowSidechain = true);

    // Whether the plugin takes two channels in and out on its main buses (or 0 in for an instrument),
    // with an optional stereo 2nd input bus (sidechain) and no other auxiliary bus enabled.
    static bool runsStereo (const juce::AudioPluginInstance& p);

    // The channels the plugin has, for the refusal's words: "1 in, 1 out".
    static juce::String layoutWords (const juce::AudioPluginInstance& p)
    {
        return juce::String (p.getTotalNumInputChannels()) + " in, " + juce::String (p.getTotalNumOutputChannels()) + " out";
    }

    // A track's buffers before it plays: two channels at the block size (the chain may need more; prepareLocked grows them).
    void makeTrackLocked (Track& t);

    void clearDelayRingsLocked();

    void writeSlotXml (juce::XmlElement& parent, const juce::String& tagName, const Slot& s) const;

    // Nothing is written without a scene, so a project that has none keeps the bytes it had before scenes existed. The element names differ
    // from the mix's own (Strip, Insert), so no reader of tracks or slots ever takes a scene's for one.
    void writeScenesXml (juce::XmlElement& project) const;

    // A scene's number: absent is `fallback`; one that is not finite is dropped for `fallback`, one outside the range is clamped to it, and
    // both are said.
    static float readSceneValue (const juce::XmlElement& e, const char* attribute, double low, double high, const juce::String& who,
                                 juce::StringArray& problems);

    // A track's or a scene strip's width: absent is 1, one that is not a number is read as 1 (never as 0, which is mono), one outside
    // -1..1 is limited to it. Both are said.
    static float readWidth (const juce::XmlElement& e, const juce::String& who, juce::StringArray& problems);

    // How many plugins a project file names (instruments, chain slots and the master chain), for the load's progress line.
    static int countSavedPlugins (const juce::XmlElement& xml);

    std::unique_ptr<Slot> readSlotXml (const juce::XmlElement& c, double rate, const juce::String& ownerLabel,
                                       juce::StringArray& problems, std::vector<double>& slotPreparedRates);

    // A track's or group's colour as the project writes it: hex text (RRGGBB, or AARRGGBB with the alpha ignored); absent or empty is 0
    // (automatic). Text that is not hex is reported and ignored, so a bad colour never stops a load.
    static juce::uint32 readColourAttribute (const juce::XmlElement& e, const char* attribute, const juce::String& who, juce::StringArray& problems);

    struct ParsedXml
    {
        double rate = 0.0;
        std::vector<double> slotPreparedRates;
        std::vector<std::unique_ptr<Track>> tracks;
        std::vector<TrackGroup> groups;
        std::vector<std::unique_ptr<Slot>> masterChain;
        TempoMap tempo;
        std::vector<Marker> markers;
        float masterDb = 0.0f;
        std::vector<std::shared_ptr<const Scene>> scenes;
        juce::int64 loopStart = 0;
        juce::int64 loopEnd = 0;
        bool loopOn = false;
        bool punchOn = false;
        juce::int64 punchStart = 0;
        juce::int64 punchEnd = 0;
        bool metronomeOn = false;
        bool snapOn = true;
        Grid grid = Grid::Quarter;
        bool layered = false;   // a project without the attribute (version 3 and older) keeps its clips summed
        int crossfadeMs = 10;
        juce::StringArray problems;
    };

    // The scenes of a project, read after its tracks: a send of a scene must go to a bus of this project, as a live send must.
    static void readScenesXml (const juce::XmlElement& list, ParsedXml& out);

    // The clips and MIDI clips of a track element or of one playlist element: the same reader for both (writeClipsXml writes both). A
    // version 1 track (no Clip child, its own file attribute) is one clip at 0.
    void readClipsXml (const juce::XmlElement& e, const juce::File& baseDir, double& rate, const juce::String& trackName,
                       std::vector<Clip>& clips, std::vector<MidiClip>& midiClips, juce::StringArray& problems);

    // The playlists of one track element (P4). The playing one's clips are the track's direct children, so an active entry's own clips
    // are added to the track's clips rather than dropped. A file that names no active playlist keeps its clips as the playing one, a
    // second active one is made inactive, a blank name gets the smallest free "Playlist N" and a repeated name gets a number after it;
    // each is a warning, and nothing is lost.
    void readPlaylistsXml (const juce::XmlElement& e, Track& t, const juce::File& baseDir, double& rate, juce::StringArray& problems);

    ParsedXml parseXml (const juce::XmlElement& xml, const juce::File& baseDir,
                        double initialRate, const juce::String& initialProblem = {});

    void clearProjectPlayheadsLocked();

    void attachProjectPlayheadsLocked();

    static void ensureSlotDryScratch (Slot& s);

    static bool wouldCreateCycleIn (const std::vector<std::unique_ptr<Track>>& trackList, int fromTrack, int toTrack);

    bool wouldCreateCycleLocked (int fromTrack, int toTrack) const
    {
        return wouldCreateCycleIn (tracks, fromTrack, toTrack);
    }

    // How late a track's audio leaves its chain when it enters `in` late, `outLat` being the other tracks': its latencies, and what its keyed slots
    // wait for a key that is later than the audio. `slots` (one per chain slot) gets how long each slot's audio and key are to wait.
    struct KeyWait { int audio = 0, key = 0; };
    int chainOutLatency (const Track& t, int in, const std::vector<int>& outLat, std::vector<KeyWait>* slots = nullptr) const;

    void computeRoutingLocked (std::vector<int>& order, std::vector<int>& inLat, std::vector<int>& outLat) const;

    template <typename TrackVec, typename OrderVec>
    // outPreOnly: the muted tracks that still run for their pre-fader sends (mutePreSends off); never true together with outAudible.
    static void computeAudibility (const TrackVec& trackList, const OrderVec& topoOrder, std::vector<bool>& outAudible,
                                   std::vector<bool>& outPreOnly)
    {
        const int n = (int) trackList.size();
        if ((int) outPreOnly.size() != n)
            outPreOnly.assign ((size_t) n, false);
        else
            std::fill (outPreOnly.begin(), outPreOnly.end(), false);
        if ((int) outAudible.size() != n)
            outAudible.assign ((size_t) n, false);
        else
            std::fill (outAudible.begin(), outAudible.end(), false);
        if (n == 0)
            return;

        auto getTrack = [&trackList] (int idx) -> const auto&
        {
            if constexpr (std::is_same_v<std::decay_t<decltype (trackList[(size_t) idx])>, std::unique_ptr<Track>>)
                return *trackList[(size_t) idx];
            else
                return trackList[(size_t) idx];
        };

        // muted, keeps its pre-fader sends and has one that sounds: it can be a source for those buses
        auto keepsPre = [n] (const auto& t)
        {
            if (! t.mute || t.mutePreSends)
                return false;
            for (const auto& snd : t.sends)
                if (snd.preFader && ! snd.mute && juce::isPositiveAndBelow (snd.targetTrack, n))
                    return true;
            return false;
        };
        // a signal arrives at `target`: an unmuted bus is heard, a muted one may still pass it to its pre-fader sends
        auto open = [&] (int target)
        {
            if (! getTrack (target).mute)
                outAudible[(size_t) target] = true;
            else if (keepsPre (getTrack (target)))
                outPreOnly[(size_t) target] = true;
        };
        auto active = [&] (int i) { return outAudible[(size_t) i] || outPreOnly[(size_t) i]; };

        bool anySolo = false;
        for (int i = 0; i < n; ++i)
            if (getTrack (i).solo) { anySolo = true; break; }

        if (! anySolo)
        {
            for (int i = 0; i < n; ++i)
            {
                outAudible[(size_t) i] = ! getTrack (i).mute;
                outPreOnly[(size_t) i] = keepsPre (getTrack (i));
            }
            return;
        }

        for (int i = 0; i < n; ++i)
        {
            const auto& t = getTrack (i);
            outAudible[(size_t) i] = ! t.mute && t.solo;
            outPreOnly[(size_t) i] = t.solo && keepsPre (t);
        }
        // Upstream propagation: if a soloed bus is active, unmuted tracks feeding it become audible
        for (int idx = (int) topoOrder.size() - 1; idx >= 0; --idx)
        {
            const int u = topoOrder[(size_t) idx];
            if (! juce::isPositiveAndBelow (u, n)) continue;
            const auto& t = getTrack (u);
            const bool preOnly = keepsPre (t);
            if ((t.mute && ! preOnly) || active (u)) continue;
            bool feedsActiveBus = false;
            if (! preOnly && juce::isPositiveAndBelow (t.outputTrack, n) && active (t.outputTrack))
                feedsActiveBus = true;
            if (! feedsActiveBus)
            {
                for (const auto& snd : t.sends)
                    if (! snd.mute && (snd.preFader || ! preOnly) && juce::isPositiveAndBelow (snd.targetTrack, n) && active (snd.targetTrack))
                        { feedsActiveBus = true; break; }
            }
            if (feedsActiveBus)
            {
                if (preOnly)
                    outPreOnly[(size_t) u] = true;
                else
                    outAudible[(size_t) u] = true;
            }
        }
        // Isolated tracks join after the walk upstream, so an isolated bus does not open the tracks that feed it; the walk below still opens
        // the buses they feed.
        for (int i = 0; i < n; ++i)
            if (getTrack (i).soloIsolate)
                open (i);
        // Downstream propagation: if an active track routes/sends to an unmuted bus, that bus becomes audible
        for (int u : topoOrder)
        {
            if (! juce::isPositiveAndBelow (u, n) || ! active (u)) continue;
            const auto& t = getTrack (u);
            const bool preOnly = outPreOnly[(size_t) u];
            if (! preOnly && juce::isPositiveAndBelow (t.outputTrack, n))
                open (t.outputTrack);
            for (const auto& snd : t.sends)
                if (! snd.mute && (snd.preFader || ! preOnly) && juce::isPositiveAndBelow (snd.targetTrack, n))
                    open (snd.targetTrack);
        }
    }

    void computeTrackAudibilityLocked (std::vector<bool>& outAudible, std::vector<bool>& outPreOnly) const;

    void prepareLocked (bool nonRealtime);

    // How long each track is delayed in real time so the tracks stay aligned with each other (the one with the most latency is not).
    void updateLatenciesLocked();

    // Message thread, under `lock`, after computeRoutingLocked: the scheduler's levels. A node is one level after every track it feeds (its output
    // and its sends) and after its sidechain sources, so the nodes of one level depend on nothing in that level. The levels hold the tracks in
    // topological order (Kahn's queue is sorted by longest path), which keeps the destinations' adds in the serial loop's order.
    void computeScheduleLocked();

    // Message thread (the setting, the device's start and the message thread's stats), under `lock`: the pool is made when parallelTracks is on
    // and the device has a worker count, and joined (destroyed) otherwise. The audio thread's try-lock misses a block while it is rebuilt.
    void rebuildWorkersLocked();

    // The tracks whose plugins share state between instances run on the audio thread, in the serial order, whatever the workers do: Hestia's
    // instances read each other through a process-wide bus (plugins/hestia/Source/DSP/Bus.h) and Iris' through a process-wide peer ring
    // (plugins/iris/Source/DSP/Peers.h). Matched by the plugin's catalog name; a new plugin with the same kind of state is added here.
    static bool sharesPluginState (const Track& t);

    // A fader (or a volume lane's value) in dB with a VCA offset added. -100 is silence, the fader's bottom, whatever the offset: the
    // offset must not lift a track that is switched off by its fader.
    static float faderGain (float db, float vcaDb)
    {
        return db <= -100.0f ? 0.0f : juce::Decibels::decibelsToGain (db + vcaDb, -100.0f);
    }

    // The fader and the balance of a track as the two channel gains; `vcaDb` is its group's offset (0 for none).
    static void trackGains (const Track& t, float vcaDb, float& left, float& right);

    static bool parsePluginTarget (const juce::String& targetId, int& slotIndex, int& paramIndex);

    static juce::String pluginTargetId (int slot, int param)
    {
        return "plugin:" + juce::String (slot) + ":" + juce::String (param);
    }

    // A plugin was put in at `insertedSlot`: the lanes of the plugins behind it follow them one place on.
    static void remapAutomationOnInsert (Track& t, int insertedSlot);

    static void remapAutomationOnRemove (Track& t, int removedSlot);

    static int remapMovedSlot (int s, int from, int to);

    static void remapAutomationOnMove (Track& t, int from, int to);

    static void clearPluginAutomation (Track& t);

    // Takes the lanes of the track's instrument off it (slot -1 with a parameter; volume and pan have none). Returns how many. A lane names a
    // parameter by its number, so one left behind would turn another control of the next instrument.
    static int clearInstrumentAutomation (Track& t);

    static const AutomationLane* findActiveLane (const std::vector<AutomationLane>& lanes, juce::StringRef targetId);

    static void mixTrackBlock (const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& out,
                               int outOffset, int count, juce::int64 blockStart,
                               float baseGainDb, float basePan,
                               const AutomationLane* volLane, const AutomationLane* panLane,
                               float vcaDb, float width, float* outPeakL = nullptr, float* outPeakR = nullptr);

    // Sets the playhead for the block that starts at `start`: the position, the tempo and the time signature, and the loop.
    void publishHead (juce::int64 start, bool playing);

public:
    // The metronome: a click of 15 ms at every beat that starts in [start - click, start + n). It is computed from the distance since
    // each beat, so a block that starts in the middle of a click gets the rest of it, and nothing is kept between blocks. Public: the count-in
    // (F5) draws its clicks on a tempo map of its own, on the transport's thread.
    static void addMetronomeWith (juce::AudioBuffer<float>& out, juce::int64 start, const TempoMap& map, bool on);

    // The session's own click, as late as the music leaves the master chain (clickDelay), so the two are heard together. Audio thread, under the lock.
    void addMetronome (juce::AudioBuffer<float>& out, juce::int64 start);

private:

    // The fallback for a block the lock missed (processBlock): it plays the clips from the snapshot, so it never monitors. An input is heard
    // only through runChain, on the locked path.
    void processBlockFromSnapshot (juce::AudioBuffer<float>& out, juce::int64 start);

    // Processes one chain slot in place, blending dry and wet, and crossing over when its bypass was switched (Slot::heard). `replaces`: an
    // instrument, which gets silence and takes the place of what is in `buf` (the track's own synth). Real-time safe (pre-allocated scratches).
    static void processSlot (Slot& s, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi, bool replaces = false);
    static void runSlot (Slot& s, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi);

    // Copies [start, start + n) of `frozenAudio` into `dest` (cleared first, clamped to buffer length). Audio-thread safe.
    static void copyFrozenSlice (const juce::AudioBuffer<float>& frozenAudio, juce::int64 start, int n, juce::AudioBuffer<float>& dest);

    // The block [start, start + n) of the track through its clips and its pre-fader slots, left in track.scratch. Silent outside the audio.
    // Whether `t` plays its device input now instead of its clips (F6). In Auto that is while a take records and while the transport is stopped
    // (`rolling` false, the stopped pass). Never in a render, never for a frozen track, a bus, a MIDI track or a track with no input.
    bool monitoringInput (const Track& t, bool rolling) const;

    // Copies a monitoring track's device inputs into its scratch: channel 0 from inputLeft, channel 1 from inputRight (inputLeft again for a mono
    // input). Sample i of this call is device sample liveInputOffset + liveOffset + i. An input that is off, or a sample past the device block,
    // is silence. No allocation.
    void copyMonitoredInputs (Track& t, int n, int liveOffset);

    void runChain (Track& t, juce::int64 start, int n, const juce::MidiBuffer* liveMidi = nullptr, int liveOffset = 0,
                   bool resumeSpanning = false);

    // Fills channels 2 and 3 of a track's chain buffer (scratch, or postScratch after the fader) for the slot's sidechain input: the source
    // track's output, or silence. Audio thread.
    void feedSidechain (Slot& s, juce::AudioBuffer<float>& buf, int n) const;

    // The post-fader slots of a track, in chain order, on the fader's output in postScratch, after runChain (which has set their automation
    // and left the block's MIDI in t.midi). A frozen track's audio is all it plays: freeze refuses a post-fader slot. Audio thread, no allocation.
    void runPostFader (Track& t, int n);

    // The offline run of one track, used by renderStems and, for what a key is made of, by freezeTrack (Render.cpp).
    struct OfflineRoute { int bus = -1; bool preFader = false; float gain = 1.0f; DelayLine line; };   // one route into a bus, delayed as live
    std::vector<OfflineRoute> offlineRoutesLocked (int ti, const std::vector<int>& inLat, const std::vector<int>& outLat, bool preOnly) const;
    void runRoutesLocked (const Track& t, std::vector<OfflineRoute>& routes, int n);
    void renderTrackLocked (int ti, juce::int64 start, int n, int outLat, bool preOnly);   // the chain, the fader and the slots after it, into postScratch
    std::vector<bool> keySourcesLocked (int track) const;   // the tracks that must play for the keys of `track` to sound

    bool rendering() const { return offline; }
    bool offline = false;
    struct OfflineScope
    {
        explicit OfflineScope (Session& s) : session (s), ownsScope (! s.offline)
        {
            if (ownsScope) { session.offline = true; session.prepareLocked (true); }
        }
        ~OfflineScope()
        {
            if (ownsScope) { session.offline = false; session.prepareLocked (false); }
        }
        Session& session;
        bool ownsScope = false;
    };

    std::unique_ptr<juce::AudioFormatWriter> makeWriter (const juce::File& file, int bits, juce::String& error);
};
}
