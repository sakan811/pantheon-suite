// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: the live input, the playback snapshot, the engine figures and the constructor.

#include "../Session.h"

namespace olympus
{
float Session::vcaDbOfLocked (int track) const
{
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) return 0.0f;
    const int g = tracks[(size_t) track]->group;
    return juce::isPositiveAndBelow (g, (int) groups.size()) ? groups[(size_t) g].vcaDb : 0.0f;
}

std::vector<int> Session::linkedTracksLocked (int track, bool alone, bool TrackGroup::*link) const
{
    std::vector<int> out { track };
    if (alone || ! juce::isPositiveAndBelow (track, (int) tracks.size())) return out;
    const int g = tracks[(size_t) track]->group;
    if (! juce::isPositiveAndBelow (g, (int) groups.size())) return out;
    const auto& grp = groups[(size_t) g];
    if (! grp.active || ! (grp.*link)) return out;
    out.clear();
    for (int i = 0; i < (int) tracks.size(); ++i)
        if (tracks[(size_t) i]->group == g)
            out.push_back (i);
    return out;
}

void Session::retireAudioLocked (PlaybackSnapshot& old)
{
    const juce::ScopedLock sl (retiredLock);
    const auto retire = [this] (std::shared_ptr<const juce::AudioBuffer<float>>& audio)
    {
        if (audio.use_count() == 1) retired.push_back (std::move (audio));
        else audio.reset();   // the last clip of the old snapshot to let go of a buffer retires it
    };
    for (auto& t : old.tracks)
    {
        for (auto& c : t.clips)
        {
            retire (c.audio);
            retire (c.source);
        }
        retire (t.frozenAudio);
    }
}

void Session::dropRetired()
{
    std::vector<std::shared_ptr<const juce::AudioBuffer<float>>> out;
    const juce::ScopedLock sl (retiredLock);
    out.swap (retired);
}

void Session::publishPlaybackSnapshotLocked()
{
    const int cur = activeSnapshot.load (std::memory_order_relaxed);
    const int next = 1 - cur;
    while (snapshotReaders[(size_t) next].load (std::memory_order_acquire) != 0)
        std::this_thread::yield();
    auto& dst = snapshots[(size_t) next];
    retireAudioLocked (dst);
    dst.trackOrder = trackOrder;
    dst.tracks.resize (tracks.size());
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        const auto& src = *tracks[i];
        auto& t = dst.tracks[i];
        t.clips = src.clips;
        t.midiClips = src.midiClips;
        t.automation = src.automation;
        t.kind = src.kind;
        t.outputTrack = src.outputTrack;
        t.sends = src.sends;
        t.isMidi = src.isMidi;
        t.hasMidiPlugin = (src.instrument != nullptr && src.instrument->instance != nullptr && ! src.instrument->bypass);
        if (! t.hasMidiPlugin)
        {
            for (const auto& s : src.chain)
            {
                if (s->instance != nullptr && ! s->bypass && s->instance->acceptsMidi())
                {
                    t.hasMidiPlugin = true;
                    break;
                }
            }
        }
        t.gainDb = src.gainDb;
        t.pan = src.pan;
        t.width = src.width;
        t.vcaDb = vcaDbOfLocked ((int) i);
        t.polarity = src.polarity;
        t.mute = src.mute;
        t.solo = src.solo;
        t.soloIsolate = src.soloIsolate;
        t.mutePreSends = src.mutePreSends;
        t.armed = src.armed;
        t.frozen = src.frozen;
        t.frozenAudio = src.frozenAudio;
    }
    std::vector<int> snapInLat, snapOutLat;
    computeRoutingLocked (dst.topoOrder, snapInLat, snapOutLat);
    dst.busInputs.resize (tracks.size());
    dst.postScratches.resize (tracks.size());
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        dst.busInputs[i].setSize (2, kBlockSize, false, true, false);
        dst.postScratches[i].setSize (2, kBlockSize, false, true, false);
    }
    dst.audibleScratch.assign (tracks.size(), false);
    dst.preOnlyScratch.assign (tracks.size(), false);
    dst.masterDb = masterDb;
    dst.layered = layered;
    dst.crossfadeSamples = crossfadeSamples;
    dst.sampleRate = sampleRate;
    if (sampleRate > 0.0)
        atomicSampleRate.store (sampleRate, std::memory_order_relaxed);
    dst.tempo = tempo;
    dst.metronomeOn = metronomeOn;
    activeSnapshot.store (next, std::memory_order_release);
    snapshotValid.store (true, std::memory_order_release);
}

void Session::refreshMonitoringLocked()
{
    // an armed MIDI track counts too: while the transport is stopped it plays its live input, which only the stopped pass runs
    bool any = false;
    for (const auto& t : tracks)
        any = any || (t->armed && ! t->isBus() && (t->isMidi || t->monitor != MonitorMode::Off));
    anyMonitoring.store (any);
}

void Session::setLiveInputs (const float* const* byAbsolute, int count, int samples)
{
    liveInputs = byAbsolute;
    liveInputCount = count;
    liveInputSamples = samples;
}

Session::Session()
{
    formats.registerBasicFormats();
    masterScratch.setSize (2, kBlockSize, false, true, false);
    monitorScratch.setSize (kMaxMonitorChannels, kBlockSize, false, true, false);
    snapshotScratch.setSize (2, kBlockSize, false, true, false);
    midiScratch.ensureSize (32768);
    snapshotMidiScratch.ensureSize (16384);
    liveMidiScratch.ensureSize (16384);
    inputMidiScratch.ensureSize (16384);
}

Session::~Session()
{
    for (auto& t : tracks)
    {
        if (t->instrument != nullptr && t->instrument->instance != nullptr)
            t->instrument->instance->setPlayHead (nullptr);
        for (auto& s : t->chain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    }
    for (auto& s : masterChain)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    for (auto& s : monitor)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
}

static constexpr const char* kMasterNodeName = "Master";   // the master chain among the engine's nodes

void Session::resetEngineStats()
{
    const juce::ScopedLock sl (lock);
    clearEngineStatsLocked();
}

void Session::clearEngineStatsLocked() noexcept
{
    engineStats.whole.clear();
    engineStats.master.clear();
    engineStats.overBudget.store (0, std::memory_order_relaxed);
    for (auto& t : tracks)
        t->engine.clear();
    engineStats.resetPending.store (false, std::memory_order_release);
}

EngineLoad Session::readEngineNode (const EngineNode& node) const noexcept
{
    return engineStats.resetPending.load (std::memory_order_acquire) ? EngineLoad {} : node.read();
}

EngineFigures Session::engineFigures() const
{
    EngineFigures f;
    static_cast<EngineLoad&> (f) = readEngineNode (engineStats.whole);
    if (! engineStats.resetPending.load (std::memory_order_acquire))
        f.overBudget = engineStats.overBudget.load (std::memory_order_relaxed);
    // the first of the slowest, as the stable sort of engineNodesLocked puts it
    EngineLoad slowest;
    const juce::String* name = nullptr;
    for (const auto& t : tracks)
        if (const auto load = readEngineNode (t->engine); name == nullptr || EngineLoad::slower (load, slowest))
        {
            slowest = load;
            name = &t->name;
        }
    const bool master = name == nullptr || EngineLoad::slower (readEngineNode (engineStats.master), slowest);
    f.slowestNode = master ? juce::String (kMasterNodeName) : *name;
    return f;
}

bool Session::measureEngine (double fromSeconds, double seconds, int blockFrames, TempoMap::Refusal& refusal)
{
    if (tracks.empty())
    {
        refusal = { "The session has no tracks, so there is nothing to measure.", "Add a track (add_track) or open a project, then measure again." };
        return false;
    }
    if (! (sampleRate > 0.0))
    {
        refusal = { "The session has no sample rate yet.", "Add an audio file or open a project first, so the rate is set." };
        return false;
    }
    if (renderRunning())
    {
        refusal = { "A render is running, and it holds the engine.", "Wait for the render to finish, or cancel it, then measure." };
        return false;
    }
    if (recording.load())
    {
        refusal = { "A take is recording.", "Stop recording, then measure." };
        return false;
    }
    const juce::int64 total = (juce::int64) std::llround (seconds * sampleRate);
    const juce::int64 from = (juce::int64) std::llround (fromSeconds * sampleRate);
    if (total <= 0 || blockFrames < 1 || blockFrames > 8192)
    {
        refusal = { "The measure needs a length above 0 and a block of 1 to 8192 frames.", "Give 'seconds' above 0 and 'block_frames' from 16 to 8192." };
        return false;
    }
    juce::AudioBuffer<float> buffer (2, blockFrames);   // made once here: the loop below allocates nothing
    resetEngineStats();
    missedBlocks.store (0);
    for (juce::int64 done = 0; done < total;)
    {
        const int n = (int) juce::jmin ((juce::int64) blockFrames, total - done);
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
        processBlock (view, from + done);
        done += n;
    }
    requestDelayClear (true);
    return true;
}

std::vector<Session::EngineNodeReport> Session::engineNodesLocked() const
{
    std::vector<EngineNodeReport> out;
    const auto addNames = [] (const std::vector<std::unique_ptr<Slot>>& chain, juce::StringArray& names)
    {
        for (const auto& slot : chain)
            if (slot != nullptr)
                names.add (slot->plugin);
    };
    for (std::size_t i = 0; i < tracks.size(); ++i)
    {
        const auto& t = *tracks[i];
        EngineNodeReport r;
        r.kind = t.isBus() ? "bus" : "track";
        r.track = (int) i;
        r.name = t.name;
        r.frozen = t.frozen;
        if (t.instrument != nullptr)
            r.plugins.add (t.instrument->plugin);
        addNames (t.chain, r.plugins);
        r.postFader = t.hasPostFader();
        r.freezable = ! t.isBus() && ! t.frozen && ! r.postFader && t.length() > 0 && (! r.plugins.isEmpty() || t.synth != nullptr);
        static_cast<EngineLoad&> (r) = readEngineNode (t.engine);
        out.push_back (std::move (r));
    }
    EngineNodeReport master;
    master.kind = "master";
    master.name = kMasterNodeName;
    addNames (masterChain, master.plugins);
    static_cast<EngineLoad&> (master) = readEngineNode (engineStats.master);
    out.push_back (std::move (master));
    std::stable_sort (out.begin(), out.end(), EngineLoad::slower);
    return out;
}
} // namespace olympus
