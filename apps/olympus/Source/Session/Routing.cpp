// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: routes, audibility, latencies and the schedule.

#include "../Session.h"

namespace olympus
{
void Session::setParallelTracks (bool on)
{
    const juce::ScopedLock sl (lock);
    parallelTracksOn.store (on, std::memory_order_relaxed);
    rebuildWorkersLocked();
}

void Session::setDeviceWorkgroup (juce::AudioWorkgroup&& group)
{
    const juce::ScopedLock sl (lock);
    nodeWorkers.reset();   // the old workers leave the old workgroup before its token is replaced
    workerCountNow.store (0, std::memory_order_relaxed);
    deviceWorkgroup = std::move (group);
    rebuildWorkersLocked();
}

void Session::setSampleRateLocked (double r)
{
    const bool changed = std::abs (r - sampleRate) > 0.5;
    sampleRate = r;
    if (changed)
        liveLoudness.prepare (r);
    atomicSampleRate.store (r > 0.0 ? r : 44100.0, std::memory_order_relaxed);
    if (r > 0.0)
        tempo.sampleRate = r;
    updateCrossfadeLocked(); // the crossfade is a time, so its length in samples follows the rate
    // the monitor chain is made before the rate may be known: it is set up again for the new one (never by a render, which leaves it alone)
    if (changed && r > 0.0)
        for (auto& s : monitor)
            if (s->instance != nullptr)
            {
                s->instance->releaseResources();
                configure (*s->instance, r, false, false);
                s->instance->reset();
                s->dryDelay.clear();
                ensureSlotDryScratch (*s);
            }
    if (changed)
        bumpRevision();
}

bool Session::configure (juce::AudioPluginInstance& p, double rate, bool nonRealtime, bool allowSidechain)
{
    auto base = p.getBusesLayout();
    for (int i = 0; i < base.inputBuses.size(); ++i)
        base.inputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
    for (int i = 0; i < base.outputBuses.size(); ++i)
        base.outputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
    bool applied = false;
    if (allowSidechain && base.inputBuses.size() > 1)
    {
        auto withSc = base;
        withSc.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        applied = p.setBusesLayout (withSc);
    }
    if (! applied)
        p.setBusesLayout (base); // a refusal is caught by runsStereo, which looks at the layout the plugin ended with
    p.setNonRealtime (nonRealtime);
    p.prepareToPlay (rate, kBlockSize);
    return runsStereo (p);
}

bool Session::runsStereo (const juce::AudioPluginInstance& p)
{
    const int mainIn = p.getBusCount (true) > 0 ? p.getChannelCountOfBus (true, 0) : 0;
    const int scIn = p.getBusCount (true) > 1 ? p.getChannelCountOfBus (true, 1) : 0;
    const int outputs = p.getTotalNumOutputChannels();
    bool auxOff = true;
    for (int i = 2; i < p.getBusCount (true); ++i) auxOff = auxOff && p.getChannelCountOfBus (true, i) == 0;
    for (int i = 1; i < p.getBusCount (false); ++i) auxOff = auxOff && p.getChannelCountOfBus (false, i) == 0;
    const bool validMainIn = (mainIn == 0 || mainIn == 2);
    const bool validScIn = (scIn == 0) || (mainIn == 2 && scIn == 2);
    return validMainIn && validScIn && outputs == 2 && auxOff;
}

void Session::makeTrackLocked (Track& t)
{
    t.scratch.setSize (juce::jmax (2, t.scratch.getNumChannels()), kBlockSize, false, true, false);
    t.busInput.setSize (2, kBlockSize, false, true, false);
    t.postScratch.setSize (2, kBlockSize, false, true, false);
    if (t.isMidi && t.synth == nullptr)
        t.synth = std::make_unique<BasicSynth>();
    if (t.synth != nullptr && sampleRate > 0.0)
        t.synth->prepare (sampleRate);
}

void Session::clearDelayRingsLocked()
{
    for (auto& t : tracks)
    {
        clearDelayLines (*t);
        if (t->synth != nullptr)
            t->synth->reset();
    }
    clickDelay.clear();
}

bool Session::wouldCreateCycleIn (const std::vector<std::unique_ptr<Track>>& trackList, int fromTrack, int toTrack)
{
    const int n = (int) trackList.size();
    if (fromTrack == toTrack) return true;
    if (! juce::isPositiveAndBelow (fromTrack, n) || ! juce::isPositiveAndBelow (toTrack, n)) return false;
    std::vector<bool> visited ((size_t) n, false);
    std::vector<int> stack { toTrack };
    visited[(size_t) toTrack] = true;
    while (! stack.empty())
    {
        const int u = stack.back();
        stack.pop_back();
        if (u == fromTrack) return true;
        const auto& t = *trackList[(size_t) u];
        auto push = [&] (int next)
        {
            if (juce::isPositiveAndBelow (next, n) && ! visited[(size_t) next])
            {
                visited[(size_t) next] = true;
                stack.push_back (next);
            }
        };
        if (t.outputTrack >= 0) push (t.outputTrack);
        for (const auto& snd : t.sends)
            if (snd.targetTrack >= 0) push (snd.targetTrack);
        for (int v = 0; v < n; ++v)
            for (const auto& s : trackList[(size_t) v]->chain)
                if (s->sidechainTrack == u) push (v);
    }
    return false;
}

int Session::chainOutLatency (const Track& t, int in, const std::vector<int>& outLat, std::vector<KeyWait>* slots) const
{
    if (slots != nullptr) slots->assign (t.chain.size(), {});
    if (t.frozen)
        return in;
    int at = in + (t.instrument != nullptr ? t.instrument->latency() : 0);
    for (const bool post : { false, true })   // the order they run in: runChain, then runPostFader
        for (size_t i = 0; i < t.chain.size(); ++i)
        {
            const auto& s = *t.chain[i];
            if (s.postFader != post) continue;
            if (s.keyed() && juce::isPositiveAndBelow (s.sidechainTrack, (int) outLat.size()))
            {
                const int key = outLat[(size_t) s.sidechainTrack];
                if (slots != nullptr) (*slots)[i] = { juce::jmax (0, key - at), juce::jmax (0, at - key) };
                at = juce::jmax (at, key);
            }
            at += s.latency();
        }
    return at;
}

void Session::computeRoutingLocked (std::vector<int>& order, std::vector<int>& inLat, std::vector<int>& outLat) const
{
    const int n = (int) tracks.size();
    order.clear();
    inLat.assign ((size_t) n, 0);
    outLat.assign ((size_t) n, 0);
    if (n == 0)
        return;

    std::vector<int> inDegree ((size_t) n, 0);
    std::vector<std::vector<int>> adj ((size_t) n);
    auto addEdge = [&] (int u, int v)
    {
        if (u >= 0 && u < n && v >= 0 && v < n && u != v)
        {
            adj[(size_t) u].push_back (v);
            ++inDegree[(size_t) v];
        }
    };
    // enumerated in the mix order, not the list's, so that moving a track in the list leaves the order of the sums as it was
    const auto listed = mixOrderLocked();
    for (int i : listed)
    {
        const auto& t = *tracks[(size_t) i];
        if (t.outputTrack >= 0)
            addEdge (i, t.outputTrack);
        for (const auto& s : t.sends)
            if (s.targetTrack >= 0)
                addEdge (i, s.targetTrack);
        for (const auto& slot : t.chain)
            if (slot->sidechainTrack >= 0)
                addEdge (slot->sidechainTrack, i);
    }
    std::vector<int> queue;
    queue.reserve ((size_t) n);
    for (int i : listed)
        if (inDegree[(size_t) i] == 0)
            queue.push_back (i);
    for (size_t headIdx = 0; headIdx < queue.size(); ++headIdx)
    {
        const int u = queue[headIdx];
        order.push_back (u);
        for (int v : adj[(size_t) u])
            if (--inDegree[(size_t) v] == 0)
                queue.push_back (v);
    }
    if ((int) order.size() < n)
    {
        std::vector<bool> seen ((size_t) n, false);
        for (int u : order) seen[(size_t) u] = true;
        for (int i : listed)
            if (! seen[(size_t) i])
                order.push_back (i);
    }

    for (int u : order)
    {
        const auto& t = *tracks[(size_t) u];
        outLat[(size_t) u] = chainOutLatency (t, inLat[(size_t) u], outLat);
        if (t.outputTrack >= 0 && t.outputTrack < n)
            inLat[(size_t) t.outputTrack] = juce::jmax (inLat[(size_t) t.outputTrack], outLat[(size_t) u]);
        for (const auto& s : t.sends)
            if (s.targetTrack >= 0 && s.targetTrack < n)
                inLat[(size_t) s.targetTrack] = juce::jmax (inLat[(size_t) s.targetTrack], outLat[(size_t) u]);
    }
}

void Session::computeTrackAudibilityLocked (std::vector<bool>& outAudible, std::vector<bool>& outPreOnly) const
{
    if (cachedTopoOrder.size() == tracks.size())
    {
        computeAudibility (tracks, cachedTopoOrder, outAudible, outPreOnly);
        return;
    }
    std::vector<int> order, inLat, outLat;
    computeRoutingLocked (order, inLat, outLat);
    computeAudibility (tracks, order, outAudible, outPreOnly);
}

void Session::prepareLocked (bool nonRealtime)
{
    const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto& t : tracks)
    {
        t->busInput.setSize (2, kBlockSize, false, true, false);
        t->postScratch.setSize (2, kBlockSize, false, true, false);
        if (t->isMidi && t->synth == nullptr)
            t->synth = std::make_unique<BasicSynth>();
        if (t->synth != nullptr && sampleRate > 0.0)
        {
            t->synth->prepare (sampleRate);
            t->synth->reset();
        }
        t->activeNotes.reset();
        t->pendingNoteFlush = false;
        t->releasedNotes.reset();
        t->releasedChannels = 0;
        t->live = {};
        if (t->instrument != nullptr)
        {
            ensureSlotDryScratch (*t->instrument);
            if (t->instrument->instance != nullptr)
            {
                t->instrument->instance->releaseResources();
                configure (*t->instrument->instance, rate, nonRealtime, true);
                t->instrument->instance->reset();
                t->instrument->dryDelay.clear();
            }
        }
        for (auto& s : t->chain)
        {
            ensureSlotDryScratch (*s);
            if (s->instance != nullptr)
            {
                s->instance->releaseResources();
                configure (*s->instance, rate, nonRealtime, true);
                s->instance->reset();
                s->dryDelay.clear();
            }
        }
    }
    for (auto& s : masterChain)
    {
        ensureSlotDryScratch (*s);
        if (s->instance != nullptr)
        {
            s->instance->releaseResources();
            configure (*s->instance, rate, nonRealtime, false);
            s->instance->reset();
            s->dryDelay.clear();
            s->instance->setPlayHead (&head);
        }
    }
    // a render, and the playback after it, start with every bypass as it is set
    for (auto& t : tracks)
        t->settleSlots();
    for (auto& s : masterChain)
        s->settle();
    for (auto& s : monitor)
        ensureSlotDryScratch (*s);
    masterScratch.setSize (2, kBlockSize, false, true, false);
    monitorScratch.setSize (kMaxMonitorChannels, kBlockSize, false, true, false);
    updateLatenciesLocked();
    clearDelayRingsLocked();
}

void Session::updateLatenciesLocked()
{
    computeRoutingLocked (cachedTopoOrder, cachedInLat, cachedOutLat);
    cachedAudibleScratch.assign (tracks.size(), false);
    cachedPreOnlyScratch.assign (tracks.size(), false);
    int most = 0;
    for (int lat : cachedOutLat) most = juce::jmax (most, lat);
    cachedMaxLatency = most;
    clickDelay.setDelay (most + masterLatencyLocked());
    computeScheduleLocked();

    for (size_t i = 0; i < tracks.size(); ++i)
    {
        auto& t = tracks[i];
        std::vector<KeyWait> waits;
        chainOutLatency (*t, cachedInLat[i], cachedOutLat, &waits);
        t->keyWaitPre = t->keyWaitPost = 0;
        for (size_t s = 0; s < waits.size(); ++s)
        {
            t->chain[s]->audioDelay.setDelay (waits[s].audio);
            t->chain[s]->keyDelay.setDelay (waits[s].key);
            (t->chain[s]->postFader ? t->keyWaitPost : t->keyWaitPre) += waits[s].audio;
        }
        t->busInput.setSize (2, kBlockSize, false, true, false);
        // a node's own MIDI scratch, sized here so the audio thread never grows it (the same size as the serial one it replaces)
        t->midi.ensureSize (32768);
        // the buffer the chain runs in has the channels of its widest plugin (two at least), so no plugin is handed more than it owns
        int channels = 2;
        if (t->instrument != nullptr)
        {
            ensureSlotDryScratch (*t->instrument);
            if (t->instrument->instance != nullptr)
                channels = juce::jmax (channels, t->instrument->instance->getTotalNumInputChannels(), t->instrument->instance->getTotalNumOutputChannels());
        }
        for (auto& s : t->chain)
        {
            ensureSlotDryScratch (*s);
            if (s->instance != nullptr)
                channels = juce::jmax (channels, s->instance->getTotalNumInputChannels(), s->instance->getTotalNumOutputChannels());
        }
        if (channels != t->scratch.getNumChannels())
            t->scratch.setSize (channels, kBlockSize, false, true, false);
        t->postScratch.setSize (t->hasPostFader() ? channels : 2, kBlockSize, false, true, false);   // no change, no reallocation
        // Each route is compensated on its own: the main output to the bus it feeds (that bus's input latency) or to Master (the longest
        // route), each send to its bus. A route's line keeps its samples, and crosses over to a new delay (DelayLine::setDelay).
        const bool toBus = t->outputTrack >= 0 && t->outputTrack < (int) tracks.size() && tracks[(size_t) t->outputTrack]->isBus();
        const int mainTargetLat = toBus ? cachedInLat[(size_t) t->outputTrack] : most;
        t->mainDelay.setDelay (mainTargetLat - cachedOutLat[i]);
        // A send keeps the line it had only while it feeds the same bus from the same point; a new send, or one whose route changed, gets a
        // silent line. Lines are matched by the bus's Track object, not its index (removeTrack shifts indices), so a line of another bus is never taken.
        std::vector<DelayLine> lines (t->sends.size());
        std::vector<const Track*> lineBus (t->sends.size(), nullptr);
        std::vector<bool> linePre (t->sends.size(), false);
        std::vector<bool> taken (t->sendDelays.size(), false);
        for (size_t si = 0; si < t->sends.size(); ++si)
        {
            const auto& snd = t->sends[si];
            lineBus[si] = (snd.targetTrack >= 0 && snd.targetTrack < (int) tracks.size()) ? tracks[(size_t) snd.targetTrack].get() : nullptr;
            linePre[si] = snd.preFader;
            for (size_t j = 0; j < t->sendDelays.size() && j < t->sendLineBus.size(); ++j)
            {
                if (! taken[j] && t->sendLineBus[j] == lineBus[si] && t->sendLinePreFader[j] == snd.preFader)
                {
                    lines[si] = std::move (t->sendDelays[j]);
                    taken[j] = true;
                    break;
                }
            }
        }
        t->sendDelays = std::move (lines);
        t->sendLineBus = std::move (lineBus);
        t->sendLinePreFader = std::move (linePre);
        for (size_t si = 0; si < t->sends.size(); ++si)
        {
            const int target = t->sends[si].targetTrack;
            const bool busTarget = target >= 0 && target < (int) tracks.size() && tracks[(size_t) target]->isBus();
            // a pre-fader send taps before the post-fader slots, so it is that much less late than the output and waits that much longer
            t->sendDelays[si].setDelay (busTarget ? cachedInLat[(size_t) target] - cachedOutLat[i] + (t->sends[si].preFader ? t->postLatency() : 0) : 0);
        }
    }
    int masterChannels = 2;
    for (auto& s : masterChain)
    {
        ensureSlotDryScratch (*s);
        if (s->instance != nullptr)
            masterChannels = juce::jmax (masterChannels, s->instance->getTotalNumInputChannels(), s->instance->getTotalNumOutputChannels());
    }
    for (auto& s : monitor)
        ensureSlotDryScratch (*s);
    if (masterChannels != masterScratch.getNumChannels() || masterScratch.getNumSamples() != kBlockSize)
        masterScratch.setSize (masterChannels, kBlockSize, false, true, false);
    bumpRevision();
}

void Session::computeScheduleLocked()
{
    const int n = (int) tracks.size();
    cachedLevels.clear();
    cachedSerialOnly.assign ((size_t) n, false);
    nodeActive.assign ((size_t) n, 0);
    cachedLevelParallel.clear();
    for (int i = 0; i < n; ++i)
        cachedSerialOnly[(size_t) i] = sharesPluginState (*tracks[(size_t) i]);
    cachedParallelOk = n > 0 && (int) cachedTopoOrder.size() == n;
    if (! cachedParallelOk)
        return;

    std::vector<std::vector<int>> successors ((size_t) n);
    auto addEdge = [&] (int u, int v)
    {
        if (u >= 0 && u < n && v >= 0 && v < n && u != v)
            successors[(size_t) u].push_back (v);
    };
    for (int i = 0; i < n; ++i)
    {
        const auto& t = *tracks[(size_t) i];
        if (t.outputTrack >= 0)
            addEdge (i, t.outputTrack);
        for (const auto& s : t.sends)
            if (s.targetTrack >= 0)
                addEdge (i, s.targetTrack);
        for (const auto& slot : t.chain)
            if (slot->sidechainTrack >= 0)
                addEdge (slot->sidechainTrack, i);
    }
    std::vector<int> level ((size_t) n, 0);
    for (int u : cachedTopoOrder)
        for (int v : successors[(size_t) u])
            level[(size_t) v] = juce::jmax (level[(size_t) v], level[(size_t) u] + 1);
    int previous = 0;
    for (int u : cachedTopoOrder)
    {
        if (level[(size_t) u] < previous)
        {
            cachedParallelOk = false;
            cachedLevels.clear();
            return;
        }
        previous = level[(size_t) u];
        if ((int) cachedLevels.size() <= previous)
            cachedLevels.resize ((size_t) previous + 1);
        cachedLevels[(size_t) previous].push_back (u);
    }
    cachedLevelParallel.resize (cachedLevels.size());
    for (size_t L = 0; L < cachedLevels.size(); ++L)
        for (int u : cachedLevels[L])
            if (! cachedSerialOnly[(size_t) u])
                cachedLevelParallel[L].push_back (u);
}

void Session::rebuildWorkersLocked()
{
    nodeWorkers.reset();
    workerCountNow.store (0, std::memory_order_relaxed);
    if (! parallelTracksOn.load (std::memory_order_relaxed))
        return;
    // one thread is the audio thread's; the rest are capped so a small machine is not overrun
    const int count = juce::jlimit (0, 7, juce::SystemStats::getNumCpus() - 1);
    if (count <= 0)
        return;
    nodeWorkers = std::make_unique<NodeWorkers> (*this, count, &deviceWorkgroup, sampleRate > 0.0 ? sampleRate : 48000.0);
    workerCountNow.store (nodeWorkers->workerCount(), std::memory_order_relaxed);   // the workers that started (none: the caller runs every node)
}
} // namespace olympus
