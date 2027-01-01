// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: the order the tracks render in, and the threads that render some of them side by side.

#include "../Session.h"

namespace olympus
{
void Session::runNodesOfChunk (const BlockChunk& c)
{
    juce::ScopedNoDenormals noDenormals;   // the caller and the workers round the same way: denormals flushed in both paths
    if (! cachedParallelOk || ! parallelTracksOn.load (std::memory_order_relaxed))
    {
        for (int ti : cachedTopoOrder)
            if (renderNodeFirst (ti, c))
                renderNodeSecond (ti, c);
        return;
    }
    for (size_t L = 0; L < cachedLevels.size(); ++L)
    {
        const auto& parallel = cachedLevelParallel[L];
        if (nodeWorkers != nullptr && parallel.size() >= 2)
            nodeWorkers->runLevel (parallel, c);
        else
            for (int ti : parallel)
                nodeActive[(size_t) ti] = renderNodeFirst (ti, c);
        for (int ti : cachedLevels[L])
        {
            // a node whose plugins share state runs here, on the audio thread, in the serial order
            if (cachedSerialOnly[(size_t) ti])
                nodeActive[(size_t) ti] = renderNodeFirst (ti, c);
            if (nodeActive[(size_t) ti])
                renderNodeSecond (ti, c);
        }
    }
}

bool Session::renderNodeFirst (int ti, const BlockChunk& c)
{
    auto& t = *tracks[(size_t) ti];
    EngineScope nodeTime (t.engine.seconds);   // this node's share of the block: its chain, instrument and fader (part two adds its sends)
    const bool isAudible = (size_t) ti < cachedAudibleScratch.size() && cachedAudibleScratch[(size_t) ti];
    const bool preOnly = (size_t) ti < cachedPreOnlyScratch.size() && cachedPreOnlyScratch[(size_t) ti];
    const bool rolling = c.rolling;
    // a track plays its clips, or its input while it monitors (monitoringInput); the stopped pass plays nothing else
    const bool monitors = monitoringInput (t, rolling);
    // an armed MIDI track is a source in the stopped pass too: its live input plays (its clips do not, see runChain)
    const bool hasSource = t.isBus() || monitors || (t.isMidi && t.armed)
                           || (rolling && ((t.frozen && t.frozenAudio != nullptr) || ! t.clips.empty() || ! t.midiClips.empty() || t.isMidi));
    if (! (isAudible || preOnly) || ! hasSource)
    {
        if (t.synth != nullptr)
            t.synth->reset();
        if (t.activeNotes.any() || t.releasedChannels != 0)
        {
            if (t.scratch.getNumChannels() >= 2)
            {
                t.midi.clear();
                t.activeNotes.appendNoteOffs (t.midi, 0);
                restateControllers (t.midiClips, tempo, c.blockStart, t.releasedChannels, {}, t.midi);
                t.scratch.clear (0, c.count);
                juce::AudioBuffer<float> instView (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), c.count);
                if (t.instrument != nullptr && t.instrument->instance != nullptr && ! t.instrument->bypass)
                    processSlot (*t.instrument, instView, t.midi);
                for (auto& s : t.chain)
                    if (s->instance != nullptr && ! s->bypass && s->instance->acceptsMidi())
                        processSlot (*s, instView, t.midi);
            }
            t.activeNotes.reset();
        }
        t.pendingNoteFlush = false;
        t.releasedNotes.reset();
        t.releasedChannels = 0;
        t.live = {};
        t.settleSlots();
        // skipped: its delays must not come back with stale audio when it plays again
        if (t.delayDirty)
            clearDelayLines (t);
        t.scratch.clear (0, c.count);
        t.postScratch.clear (0, c.count);
        return false;
    }
    const juce::MidiBuffer* live = (! t.isBus() && t.isMidi && t.armed) ? &liveMidiScratch : nullptr;
    // the first block after a block the lock missed: the notes that sound across it start again, so a held bass or pad does not
    // stay silent until its next note (the missed block played none of them, see processBlockFromSnapshot)
    runChain (t, c.blockStart, c.count, live, c.done, c.resumeSpanning);
    t.delayDirty = true;

    t.postScratch.clear (0, c.count);
    float pL = 0.0f, pR = 0.0f;
    // the fader's signal is the track's output, which is its own latency late (the compensation comes after the fader), less what the
    // post-fader slots still add to it
    const juce::int64 autoOffset = (((size_t) ti < cachedOutLat.size()) ? (juce::int64) cachedOutLat[(size_t) ti] : (juce::int64) cachedMaxLatency)
                                   - (juce::int64) t.postLatency();
    mixTrackBlock (t.scratch, t.postScratch, 0, c.count, c.blockStart - autoOffset, t.gainDb, t.pan,
                   findActiveLane (t.automation, "volume"), findActiveLane (t.automation, "pan"),
                   vcaDbOfLocked (ti), t.width, &pL, &pR);
    if (t.hasPostFader())
    {
        runPostFader (t, c.count);
        // the meter shows what leaves the track
        pL = t.postScratch.getMagnitude (0, 0, c.count);
        pR = t.postScratch.getMagnitude (1, 0, c.count);
    }
    if (preOnly)
    {
        // muted: the output, the meter and a sidechain that reads this track hear silence (the post slots still ran, so their state goes on)
        t.postScratch.clear (0, c.count);
        return true;
    }
    if (std::isfinite (pL)) t.peakL = juce::jmax (t.peakL.load(), pL);
    if (std::isfinite (pR)) t.peakR = juce::jmax (t.peakR.load(), pR);
    return true;
}

void Session::renderNodeSecond (int ti, const BlockChunk& c)
{
    auto& t = *tracks[(size_t) ti];
    EngineScope nodeTime (t.engine.seconds);
    for (size_t si = 0; si < t.sends.size(); ++si)
        if (t.sends[si].preFader)
            sendBlock (t, si, t.scratch, c.count);
    if ((size_t) ti < cachedPreOnlyScratch.size() && cachedPreOnlyScratch[(size_t) ti])
    {
        // as for a skipped track: what the post-fader routes held is not heard, now or when the mute is lifted
        t.mainDelay.clear();
        for (size_t si = 0; si < t.sends.size() && si < t.sendDelays.size(); ++si)
            if (! t.sends[si].preFader)
                t.sendDelays[si].clear();
        return;
    }
    for (size_t si = 0; si < t.sends.size(); ++si)
        if (! t.sends[si].preFader)
            sendBlock (t, si, t.postScratch, c.count);

    if (juce::isPositiveAndBelow (t.outputTrack, (int) tracks.size()) && tracks[(size_t) t.outputTrack]->isBus())
        t.mainDelay.pushAndAdd (t.postScratch, c.count, tracks[(size_t) t.outputTrack]->busInput, 0, 2, 1.0f);
    else
        t.mainDelay.pushAndAdd (t.postScratch, c.count, *c.out, c.done, c.channels, 1.0f);
}
} // namespace olympus
