// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: the audio callback's work, block by block, and its fallback from the snapshot.

#include "../Session.h"

namespace olympus
{
void Session::prepare (bool nonRealtime)
{
    const juce::ScopedLock sl (lock);
    offline = nonRealtime;
    prepareLocked (nonRealtime);
}

void Session::clearDelayRings()
{
    const juce::ScopedLock sl (lock);
    clearDelayRingsLocked();
}

void Session::requestDelayClear (bool synths) noexcept
{
    clearLinesRequest.store (true);
    if (synths)
        resetSynthsRequest.store (true);
}

void Session::sendBlock (Track& t, size_t si, const juce::AudioBuffer<float>& src, int count)
{
    const auto& snd = t.sends[si];
    if (! juce::isPositiveAndBelow (snd.targetTrack, (int) tracks.size()) || ! tracks[(size_t) snd.targetTrack]->isBus())
        return;
    // the lines follow the sends under the lock (updateLatenciesLocked): a mismatch is not heard rather than read out of range
    if (si >= t.sendDelays.size())
        return;
    const float gain = snd.mute ? 0.0f : juce::Decibels::decibelsToGain (snd.levelDb, -100.0f);
    t.sendDelays[si].pushAndAdd (src, count, tracks[(size_t) snd.targetTrack]->busInput, 0, 2, gain);
}

void Session::clearDelayLines (Track& t)
{
    t.mainDelay.clear();
    for (auto& line : t.sendDelays)
        line.clear();
    for (auto& s : t.chain)
    {
        s->audioDelay.clear();
        s->keyDelay.clear();
    }
    t.delayDirty = false;
}

void Session::processBlock (juce::AudioBuffer<float>& out, juce::int64 start)
{
    const int n = out.getNumSamples();
    if (n <= 0)
        return;
    const juce::int64 began = juce::Time::getHighResolutionTicks();   // the block's whole time, for the engine stats (recordEngineBlock)
    out.clear();
    liveMidiScratch.clear();
    inputMidiScratch.clear();
    // both FIFOs play in both passes: a note played while the transport is stopped sounds now (the stopped pass runs the armed MIDI tracks
    // through their live input), rather than bursting at the next play
    const double nowMs = juce::Time::getMillisecondCounterHiRes();   // read once per block: every event is placed against the same time
    liveMidiFifo.drain (liveMidiScratch, n);
    inputMidiFifo.drain (inputMidiScratch, n, atomicSampleRate.load (std::memory_order_relaxed), nowMs);
    // the take keeps the hardware notes only (not the piano roll's preview). Taken before the try-lock, so the snapshot fallback records too.
    if (rollingPass.load (std::memory_order_relaxed) && midiRecorder.isRecording())
        captureMidiInput (inputMidiScratch, start);
    liveMidiScratch.addEvents (inputMidiScratch, 0, n, 0);
    const LiveHeld heldBefore = liveHeld;   // what is down where this block begins, the blocks that missed the lock included
    liveHeld.update (liveMidiScratch, 0, n);
    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
    {
        missedBlocks.fetch_add (1, std::memory_order_relaxed);
        // the snapshot plays the clips, so the stopped pass, which plays none, does not take it: its block stays silent
        if (rollingPass.load (std::memory_order_relaxed) && snapshotValid.load (std::memory_order_acquire))
            processBlockFromSnapshot (out, start);
        return;
    }
    // a run's start asked for fresh engine stats (requestEngineStatsReset): cleared here, so this block is the first one counted
    if (engineStats.resetPending.load (std::memory_order_acquire))
        clearEngineStatsLocked();
    // the stopped pass leaves the fallback and the discontinuity state alone: nothing plays, so nothing is discontinuous, and the synths
    // are not reset every block while the transport is stopped
    const bool rolling = rollingPass.load (std::memory_order_relaxed);
    if (rolling)
    {
        if (loudnessStopped)
            liveLoudness.requestReset();
        loudnessStopped = false;
    }
    else
        loudnessStopped = true;
    // a clear asked for by the transport (requestDelayClear) happens here, under the lock, before the block renders; the stopped pass leaves it pending
    const bool resetSynths = rolling && resetSynthsRequest.exchange (false);
    if (rolling && (clearLinesRequest.exchange (false) || resetSynths))
    {
        for (auto& t : tracks)
        {
            clearDelayLines (*t);
            t->settleSlots();   // a bypass switched while stopped is there at once
            if (resetSynths && t->synth != nullptr)
                t->synth->reset();
        }
        for (auto& s : masterChain)
            s->settle();
        clickDelay.clear();
    }
    const bool wasFallback = rolling && lastBlockWasFallback;
    if (rolling)
        lastBlockWasFallback = false;
    const bool discontinuous = rolling && ! rendering() && lastProcessedEnd >= 0 && start != lastProcessedEnd;
    if (wasFallback || discontinuous)
    {
        for (auto& t : tracks)
        {
            if (t->synth != nullptr)
                t->synth->reset();
            if (t->activeNotes.any())
                t->pendingNoteFlush = true;
        }
    }
    if (! rendering())   // a release that a track did not get (it was disarmed, or the block missed the lock) is made good now
        for (auto& t : tracks)
            t->live.letGo (t->isMidi && t->armed ? heldBefore : LiveHeld {}, t->releasedNotes, t->releasedChannels);
    computeTrackAudibilityLocked (cachedAudibleScratch, cachedPreOnlyScratch);
    const int channels = juce::jmin (2, out.getNumChannels());
    bool hasMasterPlugin = false;
    for (const auto& s : masterChain)
        if (s->instance != nullptr) { hasMasterPlugin = true; break; }   // a bypassed one too: its switch crosses over in processSlot
    for (int done = 0; done < n; done += kBlockSize)
    {
        const int count = juce::jmin (kBlockSize, n - done);
        const juce::int64 blockStart = start + done;
        publishHead (blockStart, rolling);
        for (auto& t : tracks)
            if (t->isBus())
                t->busInput.clear (0, count);

        BlockChunk chunk;
        chunk.blockStart = blockStart;
        chunk.done = done;
        chunk.count = count;
        chunk.channels = channels;
        chunk.resumeSpanning = wasFallback && done == 0;
        chunk.rolling = rolling;
        chunk.out = &out;
        runNodesOfChunk (chunk);
        EngineScope masterTime (engineStats.master.seconds);
        if (hasMasterPlugin && channels > 0 && masterScratch.getNumChannels() >= 2)
        {
            const int viewChannels = masterScratch.getNumChannels();
            for (int ch = 0; ch < viewChannels; ++ch)
            {
                if (ch < channels) masterScratch.copyFrom (ch, 0, out, ch, done, count);
                else masterScratch.clear (ch, 0, count);
            }
            juce::AudioBuffer<float> view (masterScratch.getArrayOfWritePointers(), viewChannels, count);
            midiScratch.clear();
            for (auto& s : masterChain)
                processSlot (*s, view, midiScratch);
            for (int ch = 0; ch < channels; ++ch)
                out.copyFrom (ch, done, masterScratch, ch, 0, count);
        }
    }
    // the stopped pass has no metronome: the click belongs to the transport (the count-in adds its own, in Source)
    if (rolling)
        addMetronome (out, start);
    out.applyGain (juce::Decibels::decibelsToGain (masterDb, -100.0f));
    if (channels > 0)
    {
        const float mL = out.getMagnitude (0, 0, n);
        if (std::isfinite (mL)) masterPeakL = juce::jmax (masterPeakL.load(), mL);
    }
    if (channels > 1)
    {
        const float mR = out.getMagnitude (1, 0, n);
        if (std::isfinite (mR)) masterPeakR = juce::jmax (masterPeakR.load(), mR);
    }
    // before the device clamp, as the peaks: the meter reads what the master sends, not what the device can take
    if (rolling && channels > 0)
        liveLoudness.push (out.getReadPointer (0), out.getReadPointer (channels > 1 ? 1 : 0), n);
    if (rolling)
        lastProcessedEnd = start + n;
    recordEngineBlock (began, n);
}

void Session::recordEngineBlock (juce::int64 began, int n) noexcept
{
    const double seconds = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - began);
    const double duration = sampleRate > 0.0 ? (double) n / sampleRate : 0.0;
    if (duration > 0.0)
    {
        const double load = seconds / duration;
        engineStats.whole.addLoad (load);
        if (load > 1.0)   // one writer at a time, as in EngineNode
            engineStats.overBudget.store (engineStats.overBudget.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        engineStats.master.addLoad (engineStats.master.seconds / duration);
        for (auto& t : tracks)
            t->engine.addLoad (t->engine.seconds / duration);
    }
    engineStats.master.seconds = 0.0;
    for (auto& t : tracks)
        t->engine.seconds = 0.0;
}

void Session::processMonitoringOnly (juce::AudioBuffer<float>& out, juce::int64 start)
{
    rollingPass.store (false, std::memory_order_relaxed);
    processBlock (out, start);
    rollingPass.store (true, std::memory_order_relaxed);
}

void Session::dropLiveMidi (int n) noexcept
{
    liveMidiScratch.clear();
    inputMidiScratch.clear();
    liveMidiFifo.drain (liveMidiScratch, juce::jmax (1, n));
    inputMidiFifo.drain (inputMidiScratch, juce::jmax (1, n), atomicSampleRate.load (std::memory_order_relaxed), juce::Time::getMillisecondCounterHiRes());
    liveHeld.update (liveMidiScratch, 0, juce::jmax (1, n));
    liveHeld.update (inputMidiScratch, 0, juce::jmax (1, n));
}

void Session::captureMidiInput (const juce::MidiBuffer& input, juce::int64 start) noexcept
{
    for (const auto metadata : input)
    {
        if (metadata.numBytes < 2)
            continue;
        const auto* d = metadata.data;
        const int kind = d[0] & 0xF0, size = (kind == 0xC0 || kind == 0xD0) ? 2 : 3;
        if (kind >= 0x80 && kind < 0xF0 && metadata.numBytes >= size && ! (kind == 0xB0 && d[1] >= 120))
            midiRecorder.push (start + metadata.samplePosition, d, size);
    }
}

void Session::mixTrackBlock (const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& out,
                           int outOffset, int count, juce::int64 blockStart,
                           float baseGainDb, float basePan,
                           const AutomationLane* volLane, const AutomationLane* panLane,
                           float vcaDb, float width, float* outPeakL, float* outPeakR)
{
    const int channels = juce::jmin (2, out.getNumChannels());
    // a width of 1 is left out of the loops below, so a track that does not change its width is the same bytes as before
    const bool widened = width != 1.0f;
    float same = 1.0f, cross = 0.0f;
    widthGains (width, same, cross);
    if (volLane == nullptr && panLane == nullptr && ! widened)
    {
        const float gain = faderGain (baseGainDb, vcaDb);
        float l = 1.0f, r = 1.0f;
        panGains (basePan, l, r);
        const float left = gain * l, right = gain * r;
        for (int ch = 0; ch < channels; ++ch)
            out.addFrom (ch, outOffset, src, ch, 0, count, ch == 0 ? left : right);
        if (outPeakL != nullptr)
            *outPeakL = src.getNumChannels() > 0 ? src.getMagnitude (0, 0, count) * left : 0.0f;
        if (outPeakR != nullptr)
            *outPeakR = src.getNumChannels() > 1 ? src.getMagnitude (1, 0, count) * right : 0.0f;
        return;
    }

    const float* srcL = src.getNumChannels() > 0 ? src.getReadPointer (0) : nullptr;
    const float* srcR = src.getNumChannels() > 1 ? src.getReadPointer (1) : srcL;
    float* dstL = channels > 0 ? out.getWritePointer (0, outOffset) : nullptr;
    float* dstR = channels > 1 ? out.getWritePointer (1, outOffset) : nullptr;
    float pL = 0.0f, pR = 0.0f;
    for (int s = 0; s < count; ++s)
    {
        const juce::int64 pos = blockStart + s;
        const float gainDb = volLane != nullptr ? autoNormToDb (volLane->evaluateAt (pos)) : baseGainDb;
        const float panVal = panLane != nullptr ? juce::jlimit (-1.0f, 1.0f, panLane->evaluateAt (pos) * 2.0f - 1.0f) : basePan;
        const float gain = faderGain (gainDb, vcaDb);
        float panL = 1.0f, panR = 1.0f;
        panGains (panVal, panL, panR);
        float inL = srcL != nullptr ? srcL[s] : 0.0f;
        float inR = srcR != nullptr ? srcR[s] : 0.0f;
        if (widened)
        {
            const float l = same * inL + cross * inR;
            const float r = cross * inL + same * inR;
            inL = l;
            inR = r;
        }
        const float vL = inL * (gain * panL);
        const float vR = inR * (gain * panR);
        if (dstL != nullptr) dstL[s] += vL;
        if (dstR != nullptr) dstR[s] += vR;
        if (std::isfinite (vL)) pL = juce::jmax (pL, std::abs (vL));
        if (std::isfinite (vR)) pR = juce::jmax (pR, std::abs (vR));
    }
    if (outPeakL != nullptr) *outPeakL = pL;
    if (outPeakR != nullptr) *outPeakR = pR;
}

void Session::publishHead (juce::int64 start, bool playing)
{
    const double beat = tempo.samplesToBeats ((double) start);
    head.set (start, playing, tempo.bpmAtBeat (beat), beat);
    const MeterPoint meter = tempo.meterAtBeat (beat);
    head.setTimeSignature (meter.numerator, meter.denominator);
    head.setIsLooping (loopOn);
    if (loopOn)
        head.setLoopPoints (tempo.samplesToBeats ((double) loopStart), tempo.samplesToBeats ((double) loopEnd));
}

void Session::addMetronome (juce::AudioBuffer<float>& out, juce::int64 start)
{
    if (clickDelay.atRest())
    {
        clickDelay.passed();
        addMetronomeWith (out, start, tempo, metronomeOn);
        return;
    }
    // the line runs with the metronome off as well: what it holds is played out, and nothing old is left in it for the next time
    for (int done = 0; done < out.getNumSamples(); done += kBlockSize)
    {
        const int count = juce::jmin (kBlockSize, out.getNumSamples() - done);
        juce::AudioBuffer<float> clicks (masterScratch.getArrayOfWritePointers(), 2, count);   // the master chain is done with its scratch
        clicks.clear();
        addMetronomeWith (clicks, start + done, tempo, metronomeOn);
        clickDelay.pushAndAdd (clicks, count, out, done, out.getNumChannels(), 1.0f);
    }
}

void Session::addMetronomeWith (juce::AudioBuffer<float>& out, juce::int64 start, const TempoMap& map, bool on)
{
    if (! on)
        return;
    const int n = out.getNumSamples();
    const double sr = map.sampleRate;
    const juce::int64 click = (juce::int64) std::llround (0.015 * sr);
    if (click <= 0 || sr <= 0.0)
        return;
    const double beatsFrom = map.samplesToBeats ((double) (start - click));
    const double beatsTo = map.samplesToBeats ((double) (start + n));
    for (juce::int64 k = juce::jmax ((juce::int64) 0, (juce::int64) std::floor (beatsFrom)); (double) k <= beatsTo; ++k)
    {
        const double beatSample = map.beatsToSamples ((double) k);
        const juce::int64 onset = (juce::int64) std::llround (beatSample);
        const juce::int64 from = juce::jmax (start, onset), to = juce::jmin (start + n, onset + click);
        if (to <= from)
            continue;
        const bool bar = map.barBeatAt (beatSample).beat == 1;
        const double frequency = bar ? 1500.0 : 1000.0;
        const float amplitude = bar ? 0.35f : 0.25f;
        for (juce::int64 s = from; s < to; ++s)
        {
            const double t = (double) (s - onset);
            const float v = amplitude * (float) (std::exp (-6.0 * t / (double) click) * std::sin (2.0 * juce::MathConstants<double>::pi * frequency * t / sr));
            for (int ch = 0; ch < juce::jmin (2, out.getNumChannels()); ++ch)
                out.addSample (ch, (int) (s - start), v);
        }
    }
}

void Session::processBlockFromSnapshot (juce::AudioBuffer<float>& out, juce::int64 start)
{
    int snapIdx = 0;
    for (;;)
    {
        snapIdx = activeSnapshot.load (std::memory_order_acquire);
        snapshotReaders[(size_t) snapIdx].fetch_add (1, std::memory_order_acq_rel);
        if (activeSnapshot.load (std::memory_order_acquire) == snapIdx)
            break;
        snapshotReaders[(size_t) snapIdx].fetch_sub (1, std::memory_order_release);
    }
    struct ReaderGuard
    {
        std::atomic<int>& counter;
        ~ReaderGuard() { counter.fetch_sub (1, std::memory_order_release); }
    } guard { snapshotReaders[(size_t) snapIdx] };

    auto& snap = snapshots[(size_t) snapIdx];
    const bool continuing = lastBlockWasFallback && snap.tracks.size() == lastFallbackTrackCount && snap.trackOrder == lastFallbackTrackOrder;
    lastBlockWasFallback = true;
    lastFallbackTrackCount = snap.tracks.size();
    lastFallbackTrackOrder = snap.trackOrder;
    if (! continuing)
        for (auto& fs : fallbackSynths)
            fs.reset();

    computeAudibility (snap.tracks, snap.topoOrder, snap.audibleScratch, snap.preOnlyScratch);

    const int n = out.getNumSamples();
    const int channels = juce::jmin (2, out.getNumChannels());
    for (int done = 0; done < n; done += kBlockSize)
    {
        const int count = juce::jmin (kBlockSize, n - done);
        const juce::int64 blockStart = start + done;
        for (size_t i = 0; i < snap.tracks.size(); ++i)
            if (snap.tracks[i].kind == TrackKind::Bus && i < snap.busInputs.size())
                snap.busInputs[i].clear (0, count);

        for (int tiInt : snap.topoOrder)
        {
            if (! juce::isPositiveAndBelow (tiInt, (int) snap.tracks.size()))
                continue;
            const size_t ti = (size_t) tiInt;
            const auto& st = snap.tracks[ti];
            const bool isBus = (st.kind == TrackKind::Bus);
            const bool isAudible = ti < snap.audibleScratch.size() && snap.audibleScratch[ti];
            const bool preOnly = ti < snap.preOnlyScratch.size() && snap.preOnlyScratch[ti];
            if (! (isAudible || preOnly) || (! isBus && ! (st.frozen && st.frozenAudio != nullptr) && st.clips.empty() && st.midiClips.empty() && ! st.isMidi))
            {
                if (ti < fallbackSynths.size())
                    fallbackSynths[ti].reset();
                continue;
            }
            if (isBus)
            {
                snapshotScratch.clear (0, count);
                if (ti < snap.busInputs.size())
                    for (int ch = 0; ch < 2; ++ch)
                        snapshotScratch.copyFrom (ch, 0, snap.busInputs[ti], ch, 0, count);
                if (ti < fallbackSynths.size())
                    fallbackSynths[ti].reset();
            }
            else if (st.frozen && st.frozenAudio != nullptr)
            {
                copyFrozenSlice (*st.frozenAudio, blockStart, count, snapshotScratch);
                if (ti < fallbackSynths.size())
                    fallbackSynths[ti].reset();
            }
            else
            {
                mixClipList (st.clips, blockStart, count, snapshotScratch, snap.layered, snap.crossfadeSamples);
                if (st.isMidi && ! st.hasMidiPlugin && ti < fallbackSynths.size())
                {
                    auto& synth = fallbackSynths[ti];
                    if (snap.sampleRate > 0.0 && std::abs (synth.getSampleRate() - snap.sampleRate) > 0.5)
                        synth.prepare (snap.sampleRate);
                    snapshotMidiScratch.clear();
                    collectMidiEvents (st.midiClips, snap.tempo, blockStart, count, snapshotMidiScratch, ! continuing && done == 0, &synth);
                    if (st.isMidi && st.armed)
                        appendLiveMidiSlice (liveMidiScratch, done, count, snapshotMidiScratch);
                    juce::AudioBuffer<float> view (snapshotScratch.getArrayOfWritePointers(), 2, count);
                    synth.process (view, snapshotMidiScratch);
                }
                else if (ti < fallbackSynths.size())
                {
                    fallbackSynths[ti].reset();
                }
            }
            // Polarity at the source, as runChain puts it; a frozen track's audio already has it (its freeze ran runChain).
            if (st.polarity && ! (st.frozen && st.frozenAudio != nullptr))
                for (int ch = 0; ch < juce::jmin (2, snapshotScratch.getNumChannels()); ++ch)
                    juce::FloatVectorOperations::negate (snapshotScratch.getWritePointer (ch, 0), snapshotScratch.getReadPointer (ch, 0), count);
            for (const auto& snd : st.sends)
            {
                if (! snd.preFader || snd.mute) continue;
                if (juce::isPositiveAndBelow (snd.targetTrack, (int) snap.tracks.size())
                    && snap.tracks[(size_t) snd.targetTrack].kind == TrackKind::Bus
                    && (size_t) snd.targetTrack < snap.busInputs.size())
                {
                    const float sg = juce::Decibels::decibelsToGain (snd.levelDb, -100.0f);
                    for (int ch = 0; ch < 2; ++ch)
                        snap.busInputs[(size_t) snd.targetTrack].addFrom (ch, 0, snapshotScratch, ch, 0, count, sg);
                }
            }
            if (preOnly)
                continue;   // muted: nothing after the fader
            if (ti < snap.postScratches.size())
            {
                snap.postScratches[ti].clear (0, count);
                mixTrackBlock (snapshotScratch, snap.postScratches[ti], 0, count, blockStart, st.gainDb, st.pan,
                               findActiveLane (st.automation, "volume"), findActiveLane (st.automation, "pan"), st.vcaDb, st.width);
                for (const auto& snd : st.sends)
                {
                    if (snd.preFader || snd.mute) continue;
                    if (juce::isPositiveAndBelow (snd.targetTrack, (int) snap.tracks.size())
                        && snap.tracks[(size_t) snd.targetTrack].kind == TrackKind::Bus
                        && (size_t) snd.targetTrack < snap.busInputs.size())
                    {
                        const float sg = juce::Decibels::decibelsToGain (snd.levelDb, -100.0f);
                        for (int ch = 0; ch < 2; ++ch)
                            snap.busInputs[(size_t) snd.targetTrack].addFrom (ch, 0, snap.postScratches[ti], ch, 0, count, sg);
                    }
                }
                if (juce::isPositiveAndBelow (st.outputTrack, (int) snap.tracks.size())
                    && snap.tracks[(size_t) st.outputTrack].kind == TrackKind::Bus
                    && (size_t) st.outputTrack < snap.busInputs.size())
                {
                    for (int ch = 0; ch < 2; ++ch)
                        snap.busInputs[(size_t) st.outputTrack].addFrom (ch, 0, snap.postScratches[ti], ch, 0, count, 1.0f);
                }
                else
                {
                    for (int ch = 0; ch < channels; ++ch)
                        out.addFrom (ch, done, snap.postScratches[ti], ch, 0, count, 1.0f);
                }
            }
            else
            {
                mixTrackBlock (snapshotScratch, out, done, count, blockStart, st.gainDb, st.pan,
                               findActiveLane (st.automation, "volume"), findActiveLane (st.automation, "pan"), st.vcaDb, st.width);
            }
        }
    }
    addMetronomeWith (out, start, snap.tempo, snap.metronomeOn);
    out.applyGain (juce::Decibels::decibelsToGain (snap.masterDb, -100.0f));
    if (channels > 0)
    {
        const float mL = out.getMagnitude (0, 0, n);
        if (std::isfinite (mL)) masterPeakL = juce::jmax (masterPeakL.load(), mL);
    }
    if (channels > 1)
    {
        const float mR = out.getMagnitude (1, 0, n);
        if (std::isfinite (mR)) masterPeakR = juce::jmax (masterPeakR.load(), mR);
    }
    // no lock here, so the meter keeps the block and measures it with the next one that has it
    if (loudnessStopped)
        liveLoudness.requestReset();
    loudnessStopped = false;
    if (channels > 0)
        liveLoudness.pushLater (out.getReadPointer (0), out.getReadPointer (channels > 1 ? 1 : 0), n);
}

void Session::processSlot (Slot& s, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi, bool replaces)
{
    if (s.instance == nullptr)
        return;
    const float target = s.bypass ? 0.0f : 1.0f;
    if (s.heard < 0.0f)
        s.heard = target;
    if (s.bypass && s.heard <= 0.0f)
    {
        if (s.runIn >= 0) s.dryDelay.clear();   // it holds the moment the plugin went off
        s.runIn = -1;
        return;
    }
    const int n = buf.getNumSamples();
    const int channels = juce::jmin (2, buf.getNumChannels());
    if (s.heard == target || s.fadeScratch.getNumSamples() < n)
    {
        s.heard = target;
        if (s.bypass)
            return;
        if (s.tap != nullptr) s.tap->input (buf);
        runSlot (s, buf, midi);
        if (s.tap != nullptr) s.tap->output (buf);
        return;
    }
    const double rate = s.instance->getSampleRate() > 0.0 ? s.instance->getSampleRate() : 44100.0;
    if (s.runIn < 0)
        s.runIn = (int) (rate * Slot::kSwitchRunInSeconds) + s.latency();
    const float step = (float) (1.0 / (rate * Slot::kSwitchFadeSeconds));
    for (int ch = 0; ch < channels; ++ch)
        s.fadeScratch.copyFrom (ch, 0, buf, ch, 0, n);
    if (replaces)
        buf.clear();
    runSlot (s, buf, midi);
    for (int i = 0; i < n; ++i)
    {
        if (s.bypass) s.heard = juce::jmax (0.0f, s.heard - step);
        else if (s.runIn > 0) --s.runIn;
        else s.heard = juce::jmin (1.0f, s.heard + step);
        for (int ch = 0; ch < channels; ++ch)
        {
            const float without = s.fadeScratch.getSample (ch, i);
            // nothing of the plugin while it is not heard, not even a NaN of it
            buf.setSample (ch, i, s.heard > 0.0f ? without + s.heard * (buf.getSample (ch, i) - without) : without);
        }
    }
    if (s.bypass && s.heard <= 0.0f)
    {
        s.dryDelay.clear();
        s.runIn = -1;
    }
}

void Session::runSlot (Slot& s, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi)
{
    const float w = juce::jlimit (0.0f, 1.0f, s.wet);
    const bool blends = w < 0.9999f;
    if (! blends && s.dryDelay.atRest())
    {
        s.dryDelay.passed();
        s.instance->processBlock (buf, midi);
        return;
    }
    const int n = buf.getNumSamples();
    const int dryCh = juce::jmin (2, buf.getNumChannels(), s.dryScratch.getNumChannels());
    if (n <= 0 || dryCh <= 0 || s.dryScratch.getNumSamples() < n)
    {
        s.instance->processBlock (buf, midi);
        return;
    }
    for (int ch = 0; ch < dryCh; ++ch)
        s.dryScratch.copyFrom (ch, 0, buf, ch, 0, n);
    s.dryDelay.delayInPlace (s.dryScratch, n);
    s.instance->processBlock (buf, midi);
    if (! blends)
        return;
    const float dryGain = 1.0f - w;
    for (int ch = 0; ch < dryCh; ++ch)
    {
        const float* dry = s.dryScratch.getReadPointer (ch);
        float* dst = buf.getWritePointer (ch);
        for (int i = 0; i < n; ++i)
            dst[i] = dry[i] * dryGain + dst[i] * w;
    }
}

void Session::copyFrozenSlice (const juce::AudioBuffer<float>& frozenAudio, juce::int64 start, int n, juce::AudioBuffer<float>& dest)
{
    const int clearN = juce::jmin (n, dest.getNumSamples());
    if (clearN <= 0)
        return;
    dest.clear (0, clearN);
    const int audioLen = frozenAudio.getNumSamples();
    const int dstCh = dest.getNumChannels();
    const int srcCh = frozenAudio.getNumChannels();
    if (audioLen <= 0 || dstCh <= 0 || srcCh <= 0 || start >= (juce::int64) audioLen || start + clearN <= 0)
        return;
    const juce::int64 srcStart = juce::jmax ((juce::int64) 0, start);
    const juce::int64 srcEnd = juce::jmin ((juce::int64) audioLen, start + clearN);
    const int count = (int) (srcEnd - srcStart);
    const int dstOffset = (int) (srcStart - start);
    if (count <= 0)
        return;
    const int chs = juce::jmin (2, dstCh, srcCh);
    for (int ch = 0; ch < chs; ++ch)
        dest.copyFrom (ch, dstOffset, frozenAudio, ch, (int) srcStart, count);
    if (chs == 1 && dstCh >= 2)
        dest.copyFrom (1, dstOffset, dest, 0, dstOffset, count);
}

bool Session::monitoringInput (const Track& t, bool rolling) const
{
    if (rendering() || t.frozen || ! t.armed || t.isBus() || t.isMidi || t.inputLeft < 0 || t.monitor == MonitorMode::Off)
        return false;
    if (t.monitor == MonitorMode::In)
        return true;
    return recording.load() || ! rolling;
}

void Session::copyMonitoredInputs (Track& t, int n, int liveOffset)
{
    const int base = liveInputOffset + liveOffset;
    const int first = juce::jmax (0, -base);
    const int last = juce::jmin (n, liveInputSamples - base);
    for (int ch = 0; ch < juce::jmin (2, t.scratch.getNumChannels()); ++ch)
    {
        const int input = (ch == 1 && t.inputRight >= 0) ? t.inputRight : t.inputLeft;
        const float* src = (liveInputs != nullptr && juce::isPositiveAndBelow (input, liveInputCount)) ? liveInputs[input] : nullptr;
        t.scratch.clear (ch, 0, n);
        if (src != nullptr && last > first)
            juce::FloatVectorOperations::copy (t.scratch.getWritePointer (ch, first), src + base + first, last - first);
    }
}

void Session::runChain (Track& t, juce::int64 start, int n, const juce::MidiBuffer* liveMidi, int liveOffset,
               bool resumeSpanning)
{
    if (n <= 0)
        return;
    const bool rolling = rollingPass.load (std::memory_order_relaxed);
    const bool monitors = monitoringInput (t, rolling);
    if (t.frozen && t.frozenAudio != nullptr)
    {
        copyFrozenSlice (*t.frozenAudio, start, n, t.scratch);
    }
    else
    {
        t.midi.clear();
        if (t.isBus())
        {
            t.scratch.clear (0, n);
            for (int ch = 0; ch < 2; ++ch)
                t.scratch.copyFrom (ch, 0, t.busInput, ch, 0, n);
        }
        else
        {
            // a monitoring track plays its device input in place of its clips (the same chain, fader and pan follow)
            if (monitors)
                copyMonitoredInputs (t, n, liveOffset);
            else if (rolling)
                mixClips (t, start, n, t.scratch, layered, crossfadeSamples);
            else
                t.scratch.clear (0, n);   // the stopped pass plays no clips: an armed MIDI track sounds its live input only
            if (! rendering() && t.pendingNoteFlush)
            {
                t.activeNotes.appendNoteOffs (t.midi, 0);
                t.activeNotes.reset();
                t.pendingNoteFlush = false;
            }
            ActiveNoteMask resumed;   // notes another clip holds too: they go on
            if (! rendering() && (t.releasedChannels != 0 || t.releasedNotes.any()))
            {
                for (size_t w = 0; w < resumed.words.size(); ++w)
                {
                    resumed.words[w] = t.releasedNotes.words[w] & t.activeNotes.words[w] & ~t.live.notes.words[w];
                    t.activeNotes.words[w] &= ~resumed.words[w];
                }
                resumed.appendNoteOffs (t.midi, 0);
                restateControllers (t.midiClips, tempo, start, t.releasedChannels, t.live, t.midi);
                t.releasedNotes.reset();
                t.releasedChannels = 0;
            }
            if (rolling)   // the stopped pass plays no clip MIDI (its clips are not played either)
                collectMidiEvents (t.midiClips, tempo, start, n, t.midi, resumeSpanning, nullptr, &resumed);
            if (liveMidi != nullptr)
                appendLiveMidiSlice (*liveMidi, liveOffset, n, t.midi);
            if (! rendering())
            {
                t.activeNotes.updateFromBuffer (t.midi);
                if (liveMidi != nullptr)
                    t.live.update (*liveMidi, liveOffset, n);
                t.live.keepOnly (t.activeNotes);
            }
            // The track's own synth plays without an instrument, and under one that is switched: the two cross over in processSlot
            bool pluginAcceptsMidi = false;
            for (auto& s : t.chain)
                pluginAcceptsMidi = pluginAcceptsMidi || (s->heardWhole() && s->instance->acceptsMidi());
            const bool instrumentWhole = t.instrument != nullptr && t.instrument->heardWhole();
            if (t.isMidi && t.synth != nullptr && ! instrumentWhole && ! pluginAcceptsMidi)
            {
                juce::AudioBuffer<float> synthView (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), n);
                t.synth->process (synthView, t.midi);
            }
            if (t.instrument != nullptr && t.instrument->instance != nullptr)
            {
                for (const auto& lane : t.automation)
                {
                    if (! t.instrument->runs() || ! lane.enabled || lane.overriding || lane.points.empty() || lane.slotIndex != -1 || lane.paramIndex < 0)
                        continue;
                    const auto& params = t.instrument->instance->getParameters();
                    if (juce::isPositiveAndBelow (lane.paramIndex, params.size()) && params[lane.paramIndex] != nullptr)
                        params[lane.paramIndex]->setValue (lane.evaluateAt (start));
                }
                if (t.scratch.getNumChannels() >= 4)
                {
                    t.scratch.clear (2, 0, n);
                    t.scratch.clear (3, 0, n);
                }
                juce::AudioBuffer<float> instView (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), n);
                processSlot (*t.instrument, instView, t.midi, t.isMidi);
            }
        }
        juce::AudioBuffer<float> view (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), n);
        for (const auto& lane : t.automation)
        {
            if (! lane.enabled || lane.overriding || lane.points.empty() || lane.slotIndex < 0 || lane.paramIndex < 0)
                continue;
            if (lane.slotIndex < (int) t.chain.size())
            {
                auto* inst = t.chain[(size_t) lane.slotIndex]->instance.get();
                if (inst != nullptr)
                {
                    const auto& params = inst->getParameters();
                    if (juce::isPositiveAndBelow (lane.paramIndex, params.size()) && params[lane.paramIndex] != nullptr)
                        params[lane.paramIndex]->setValue (lane.evaluateAt (start));
                }
            }
        }
        // Polarity is at the source, before the chain (a frozen track has it baked in: its freeze ran this). A sign flip, no allocation.
        if (t.polarity)
            for (int ch = 0; ch < juce::jmin (2, t.scratch.getNumChannels()); ++ch)
                juce::FloatVectorOperations::negate (t.scratch.getWritePointer (ch, 0), t.scratch.getReadPointer (ch, 0), n);
        for (auto& s : t.chain)
        {
            if (s->postFader)
                continue;   // runPostFader, after the fader
            s->audioDelay.delayInPlace (t.scratch, n);
            feedSidechain (*s, t.scratch, n);
            processSlot (*s, view, t.midi);
        }
    }
}

void Session::feedSidechain (Slot& s, juce::AudioBuffer<float>& buf, int n) const
{
    if (buf.getNumChannels() < 4)
        return;
    const int sc = s.sidechainTrack;
    if (s.instance != nullptr && s.instance->getTotalNumInputChannels() >= 4 && juce::isPositiveAndBelow (sc, (int) tracks.size()))
    {
        const auto& scBuf = tracks[(size_t) sc]->postScratch;
        if (! s.keyDelay.atRest() && scBuf.getNumChannels() >= 2)
        {
            float* const channels[] = { buf.getWritePointer (2), buf.getWritePointer (3) };
            juce::AudioBuffer<float> key (channels, 2, n);
            key.clear();
            s.keyDelay.pushAndAdd (scBuf, n, key, 0, 2, 1.0f);
            return;
        }
        s.keyDelay.passed();
        const int scCh = juce::jmin (2, scBuf.getNumChannels());
        for (int ch = 0; ch < scCh; ++ch)
            buf.copyFrom (2 + ch, 0, scBuf, ch, 0, n);
        for (int ch = scCh; ch < 2; ++ch)
            buf.clear (2 + ch, 0, n);
    }
    else
    {
        s.keyDelay.clear();   // the next key brings nothing of this one
        buf.clear (2, 0, n);
        buf.clear (3, 0, n);
    }
}

void Session::runPostFader (Track& t, int n)
{
    if (n <= 0 || (t.frozen && t.frozenAudio != nullptr))
        return;
    for (int ch = 2; ch < t.postScratch.getNumChannels(); ++ch)
        t.postScratch.clear (ch, 0, n);
    juce::AudioBuffer<float> view (t.postScratch.getArrayOfWritePointers(), t.postScratch.getNumChannels(), n);
    for (auto& s : t.chain)
    {
        if (! s->postFader)
            continue;
        s->audioDelay.delayInPlace (t.postScratch, n);
        feedSidechain (*s, t.postScratch, n);
        processSlot (*s, view, t.midi);
    }
}
} // namespace olympus
