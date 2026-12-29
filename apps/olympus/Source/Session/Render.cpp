// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: writing the stems and the mix.

#include "../Session.h"

namespace olympus
{
void Session::addFileKeeper (FileKeeper keeper)
{
    const juce::ScopedLock sl (lock);
    historyFiles.push_back (std::move (keeper));
}

void Session::removeFileKeeper (const void* owner)
{
    const juce::ScopedLock sl (lock);
    historyFiles.erase (std::remove_if (historyFiles.begin(), historyFiles.end(), [owner] (const FileKeeper& k) { return k.owner == owner; }), historyFiles.end());
}

bool Session::canWriteOver (const std::vector<juce::File>& targets, juce::String& error) const
{
    // the same file under another path (a link to the folder) counts too
    const auto same = [] (const juce::File& a, const juce::File& b)
    {
        return a == b || (a.existsAsFile() && b.existsAsFile() && a.getFileIdentifier() != 0 && a.getFileIdentifier() == b.getFileIdentifier()
                          && a.getSize() == b.getSize() && a.getLastModificationTime() == b.getLastModificationTime());
    };
    const auto check = [&] (const juce::File& used, const juce::String& where)
    {
        if (used == juce::File()) return true;
        for (const auto& target : targets)
            if (same (used, target))
            {
                error = target.getFullPathName() + " is audio this project uses (" + where + "), and it would be replaced. Choose another folder. Nothing was written.";
                return false;
            }
        return true;
    };
    const juce::ScopedLock sl (lock);
    for (const auto& t : tracks)
    {
        if (! check (t->frozenFile, "the frozen audio of track '" + t->name + "'")) return false;
        for (const auto* clips : std::as_const (*t).clipLists())
            for (const auto& c : *clips)
                if (! check (c.file, "on track '" + t->name + "'") || ! check (c.fxOriginal, "the original of a clip with effects on track '" + t->name + "'"))
                    return false;
    }
    for (const auto& keeper : historyFiles)
    {
        std::set<juce::String> paths;   // the steps repeat the same few files
        keeper.collect (paths);
        for (const auto& path : paths)
            if (juce::File::isAbsolutePath (path) && ! check (juce::File (path), keeper.where)) return false;
    }
    return true;
}

juce::StringArray Session::stemNamesLocked() const
{
    std::vector<bool> audible, preOnly;
    computeTrackAudibilityLocked (audible, preOnly);
    juce::StringArray names;
    for (int ti = 0; ti < (int) tracks.size(); ++ti)
        if (audible[(size_t) ti]) names.add (stemNameLocked (ti));
    return names;
}

bool Session::renderStems (const RenderOptions& options, RenderResult& result, juce::String& error, const std::function<bool (float)>& progress)
{
    juce::ScopedNoDenormals noDenormals;   // the offline loop runs every block of the render in this scope
    struct Busy { std::atomic<bool>& flag; explicit Busy (std::atomic<bool>& f) : flag (f) { flag = true; } ~Busy() { flag = false; } };
    const Busy busy (renderBusy);   // set before the lock is taken: the message thread sees it while this waits for the lock too
    const juce::ScopedLock sl (lock);
    if (tracks.empty()) { error = "There are no tracks."; return false; }
    if (sampleRate <= 0.0) { error = "Nothing to render: no audio has been added."; return false; }
    if (! options.writeStems && ! options.writeMix) { error = "Nothing to write: stems and mix are both off."; return false; }
    // The tail is at most a minute: a reverb or delay ringing out, not a way to write hours of silence.
    const double tail = std::isfinite (options.tailSeconds) ? juce::jlimit (0.0, limits::kTailSeconds, options.tailSeconds) : 0.0;
    const juce::int64 stemLength = length() + (juce::int64) std::llround (tail * sampleRate);
    if (stemLength > (juce::int64) (limits::kRenderHours * 3600.0 * sampleRate)) { error = "The render would be longer than three hours."; return false; }
    const auto mixFile = options.folder.getChildFile ("mix.wav");
    const auto stemFile = [&] (int ti) { return options.folder.getChildFile (stemNameLocked (ti) + ".wav"); };
    std::vector<bool> trackAudible, trackPreOnly;
    computeTrackAudibilityLocked (trackAudible, trackPreOnly);
    {
        std::vector<juce::File> targets;
        if (options.writeMix) targets.push_back (mixFile);
        if (options.writeStems)
            for (int ti = 0; ti < (int) tracks.size(); ++ti)
                if (trackAudible[(size_t) ti]) targets.push_back (stemFile (ti));
        if (! canWriteOver (targets, error)) return false;
        for (const auto& f : targets)
            if (f.isDirectory()) { error = "Cannot write " + f.getFullPathName() + ": a folder has that name."; return false; }
    }
    if (! options.folder.createDirectory().wasOk()) { error = "Cannot make the folder " + options.folder.getFullPathName(); return false; }
    const OfflineScope offlineScope (*this); // plugins in render mode for this function; back to real time on every way out
    for (auto& t : tracks) clearDelayLines (*t);   // the slots' lines (keys) are the live path's own: nothing from before this render is in them

    struct Out { int trackIndex = -1; Track* track = nullptr; std::unique_ptr<juce::AudioFormatWriter> writer; juce::File file; int latency = 0; float left = 1.0f, right = 1.0f; juce::int64 written = 0; float peak = 0.0f; };
    std::vector<Out> outs;
    std::unique_ptr<juce::AudioFormatWriter> mixWriter;
    std::vector<PendingFile> pending;   // what this run writes, under temporary names until it is complete
    const auto openPending = [&] (const juce::File& target)
    {
        const auto temp = target.getSiblingFile ("." + target.getFileNameWithoutExtension() + ".part.wav");
        pending.push_back ({ temp, target });
        auto writer = makeWriter (temp, options.bits, error);
        if (writer == nullptr) error = error.replace (temp.getFileName(), target.getFileName());   // the name the user knows
        return writer;
    };
    // a stop, or an error after files were made: this run's files go, and those of an earlier render stay as they were
    const auto discardRun = [&]
    {
        for (auto& o : outs) o.writer.reset();
        mixWriter.reset();
        for (auto& p : pending) p.temp.deleteFile();
    };
    std::vector<int> topoOrder, inLat, outLat;
    computeRoutingLocked (topoOrder, inLat, outLat);
    std::vector<int> trackToOut (tracks.size(), -1);
    for (int ti = 0; ti < (int) tracks.size(); ++ti)
    {
        if (! trackAudible[(size_t) ti]) continue;
        auto& t = tracks[(size_t) ti];
        Out o;
        o.trackIndex = ti;
        o.track = t.get();
        o.latency = outLat[(size_t) ti];
        trackGains (*o.track, vcaDbOfLocked (ti), o.left, o.right);
        o.file = stemFile (ti);
        if (options.writeStems)
        {
            o.writer = openPending (o.file);
            if (o.writer == nullptr) { discardRun(); return false; }
        }
        trackToOut[(size_t) ti] = (int) outs.size();
        outs.push_back (std::move (o));
    }
    if (outs.empty()) { error = "No track is audible (all muted, or others soloed and none solo-isolated)."; return false; }

    if (options.writeMix)
    {
        mixWriter = openPending (mixFile);
        if (mixWriter == nullptr)
        {
            if (error.isEmpty()) error = "Writing mix.wav failed.";
            discardRun();
            return false;
        }
    }

    // one route of a track into a bus, delayed like the real-time route (DelayLine.h): the same lines, not a copy of their code
    struct EdgeDelay
    {
        int dstBus = -1;
        bool preFader = false;
        float gain = 1.0f;
        DelayLine line;
    };
    std::vector<std::vector<EdgeDelay>> edgeDelays (tracks.size());
    for (int ti = 0; ti < (int) tracks.size(); ++ti)
    {
        const bool preOnly = trackPreOnly[(size_t) ti];
        if (! trackAudible[(size_t) ti] && ! preOnly) continue;
        const auto& t = *tracks[(size_t) ti];
        auto addEdge = [&] (int targetBus, bool preFader, float gain)
        {
            if (! juce::isPositiveAndBelow (targetBus, (int) tracks.size()) || ! tracks[(size_t) targetBus]->isBus())
                return;
            EdgeDelay ed;
            ed.dstBus = targetBus;
            ed.preFader = preFader;
            ed.gain = gain;
            ed.line.setDelay (inLat[(size_t) targetBus] - outLat[(size_t) ti] + (preFader ? t.postLatency() : 0));   // as updateLatenciesLocked
            edgeDelays[(size_t) ti].push_back (std::move (ed));
        };
        for (const auto& snd : t.sends)
            if (! snd.mute && (snd.preFader || ! preOnly))
                addEdge (snd.targetTrack, snd.preFader, juce::Decibels::decibelsToGain (snd.levelDb, -100.0f));
        if (t.outputTrack >= 0 && ! preOnly)
            addEdge (t.outputTrack, false, 1.0f);
    }

    int totalLatency = 0;
    for (auto& o : outs) totalLatency = juce::jmax (totalLatency, o.latency);
    const int masterLat = options.writeMix ? masterLatencyLocked() : 0;
    int masterChannels = 2;
    bool hasMasterPlugin = false;
    if (options.writeMix)
    {
        for (const auto& s : masterChain)
        {
            if (s->instance != nullptr && ! s->bypass)
            {
                hasMasterPlugin = true;
                masterChannels = juce::jmax (masterChannels, s->instance->getTotalNumInputChannels(), s->instance->getTotalNumOutputChannels());
            }
        }
    }
    const int mixRingSize = totalLatency + kBlockSize;
    juce::AudioBuffer<float> mixRing (2, options.writeMix ? mixRingSize : 0);
    mixRing.clear();
    juce::AudioBuffer<float> masterBlock (masterChannels, (options.writeMix && hasMasterPlugin) ? kBlockSize : 0);
    const float masterGain = juce::Decibels::decibelsToGain (masterDb, -100.0f);
    float mixPeak = 0.0f;
    juce::int64 mixFlushed = 0;

    const juce::int64 mixTotalInput = stemLength + masterLat;
    const juce::int64 end = stemLength + totalLatency + masterLat;
    juce::AudioBuffer<float> block (2, kBlockSize);
    struct HeadStop
    {
        Session& session;
        juce::int64 pos = 0;
        ~HeadStop() { session.publishHead (pos, false); }
    } headStop { *this, 0 };

    for (juce::int64 start = 0; start < end; start += kBlockSize)
    {
        const int n = (int) juce::jmin ((juce::int64) kBlockSize, end - start);
        headStop.pos = start;
        publishHead (start, true);
        for (auto& t : tracks)
            if (t->isBus())
                t->busInput.clear (0, n);

        for (int ti : topoOrder)
        {
            auto& t = *tracks[(size_t) ti];
            if (! trackAudible[(size_t) ti] && ! trackPreOnly[(size_t) ti])
            {
                t.scratch.clear (0, n);
                t.postScratch.clear (0, n);
                continue;
            }
            runChain (t, start, n);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* sDst = t.scratch.getWritePointer (ch);
                for (int i = 0; i < n; ++i)
                    if (! std::isfinite (sDst[i]))
                        sDst[i] = 0.0f;
            }
            const auto* volLane = findActiveLane (t.automation, "volume");
            const auto* panLane = findActiveLane (t.automation, "pan");
            const int trackLat = outLat[(size_t) ti] - t.postLatency();   // the fader's signal: before the post-fader slots
            const float vcaDb = vcaDbOfLocked (ti);
            const bool widened = t.width != 1.0f;
            if (volLane == nullptr && panLane == nullptr && ! widened)
            {
                float gL = 1.0f, gR = 1.0f;
                trackGains (t, vcaDbOfLocked (ti), gL, gR);
                for (int ch = 0; ch < 2; ++ch)
                {
                    t.postScratch.copyFrom (ch, 0, t.scratch, ch, 0, n);
                    t.postScratch.applyGain (ch, 0, n, ch == 0 ? gL : gR);
                }
            }
            else
            {
                float same = 1.0f, cross = 0.0f;
                widthGains (t.width, same, cross);
                const float* src0 = t.scratch.getReadPointer (0);
                const float* src1 = t.scratch.getReadPointer (1);
                float* dst0 = t.postScratch.getWritePointer (0);
                float* dst1 = t.postScratch.getWritePointer (1);
                for (int i = 0; i < n; ++i)
                {
                    const juce::int64 stemPos = start + i - trackLat;
                    const float gainDb = volLane != nullptr ? autoNormToDb (volLane->evaluateAt (stemPos)) : t.gainDb;
                    const float panVal = panLane != nullptr ? juce::jlimit (-1.0f, 1.0f, panLane->evaluateAt (stemPos) * 2.0f - 1.0f) : t.pan;
                    const float g = faderGain (gainDb, vcaDb);
                    float pL = 1.0f, pR = 1.0f;
                    panGains (panVal, pL, pR);
                    float a = src0[i], b = src1[i];
                    if (widened)
                    {
                        const float l = same * a + cross * b;
                        const float r = cross * a + same * b;
                        a = l;
                        b = r;
                    }
                    dst0[i] = a * (g * pL);
                    dst1[i] = b * (g * pR);
                }
            }
            if (t.hasPostFader())
                runPostFader (t, n);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* dst = t.postScratch.getWritePointer (ch);
                for (int i = 0; i < n; ++i)
                    if (! std::isfinite (dst[i]))
                        dst[i] = 0.0f;
            }
            if (trackPreOnly[(size_t) ti])
                t.postScratch.clear (0, n);   // as renderNodeFirst: only the pre-fader sends hear a muted track
            for (auto& ed : edgeDelays[(size_t) ti])
                ed.line.pushAndAdd (ed.preFader ? t.scratch : t.postScratch, n, tracks[(size_t) ed.dstBus]->busInput, 0, 2, ed.gain);

            const int outIdx = trackToOut[(size_t) ti];
            if (outIdx < 0) continue;
            auto& o = outs[(size_t) outIdx];
            // this block holds output samples [start, start + n): sample j of it is stem sample j - latency
            const juce::int64 first = juce::jmax ((juce::int64) 0, (juce::int64) o.latency - start);
            const juce::int64 last = juce::jmin ((juce::int64) n, stemLength + o.latency - start);
            if (last <= first) continue;
            const int count = (int) (last - first);
            block.setSize (2, count, false, false, true);
            for (int ch = 0; ch < 2; ++ch)
            {
                block.copyFrom (ch, 0, t.postScratch, ch, (int) first, count);
                const float mag = block.getMagnitude (ch, 0, count);
                if (std::isfinite (mag))
                    o.peak = juce::jmax (o.peak, mag);
            }
            if (options.writeStems && o.writer != nullptr && ! o.writer->writeFromAudioSampleBuffer (block, 0, count))
            {
                error = "Writing " + o.file.getFileName() + " failed.";
                discardRun();
                return false;
            }
            if (options.writeMix && t.outputTrack < 0)
            {
                const juce::int64 dest = start + first - o.latency;
                const int r0 = (int) (dest % mixRingSize);
                const int s1 = juce::jmin (count, mixRingSize - r0);
                const int s2 = count - s1;
                for (int ch = 0; ch < 2; ++ch)
                {
                    mixRing.addFrom (ch, r0, block, ch, 0, s1, 1.0f);
                    if (s2 > 0)
                        mixRing.addFrom (ch, 0, block, ch, s1, s2, 1.0f);
                }
            }
        }
        if (options.writeMix)
        {
            const juce::int64 readyEnd = juce::jmin (mixTotalInput, start + n - totalLatency);
            while (mixFlushed < readyEnd)
            {
                const int r0 = (int) (mixFlushed % mixRingSize);
                const int chunk = (int) juce::jmin (readyEnd - mixFlushed, (juce::int64) (mixRingSize - r0), (juce::int64) kBlockSize);
                const juce::int64 outStart = mixFlushed;
                const juce::int64 outEnd = mixFlushed + chunk;
                const juce::int64 keepFrom = juce::jmax (outStart, (juce::int64) masterLat);
                const juce::int64 keepTo = juce::jmin (outEnd, (juce::int64) masterLat + stemLength);
                const int keepCount = keepTo > keepFrom ? (int) (keepTo - keepFrom) : 0;
                const int keepOffset = keepCount > 0 ? (int) (keepFrom - outStart) : 0;

                if (hasMasterPlugin)
                {
                    for (int ch = 0; ch < masterChannels; ++ch)
                    {
                        if (ch < 2) masterBlock.copyFrom (ch, 0, mixRing, ch, r0, chunk);
                        else masterBlock.clear (ch, 0, chunk);
                    }
                    mixRing.clear (r0, chunk);
                    juce::AudioBuffer<float> masterView (masterBlock.getArrayOfWritePointers(), masterChannels, chunk);
                    midiScratch.clear();
                    for (auto& s : masterChain)
                        processSlot (*s, masterView, midiScratch);
                    if (keepCount > 0)
                    {
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            masterBlock.applyGain (ch, keepOffset, keepCount, masterGain);
                            auto* dst = masterBlock.getWritePointer (ch, keepOffset);
                            for (int i = 0; i < keepCount; ++i)
                                if (! std::isfinite (dst[i]))
                                    dst[i] = 0.0f;
                            const float mag = masterBlock.getMagnitude (ch, keepOffset, keepCount);
                            if (std::isfinite (mag))
                                mixPeak = juce::jmax (mixPeak, mag);
                        }
                        juce::AudioBuffer<float> stereoOut (masterBlock.getArrayOfWritePointers(), 2, keepOffset + keepCount);
                        if (! mixWriter->writeFromAudioSampleBuffer (stereoOut, keepOffset, keepCount))
                        {
                            error = "Writing mix.wav failed.";
                            discardRun();
                            return false;
                        }
                    }
                }
                else
                {
                    if (keepCount > 0)
                    {
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            mixRing.applyGain (ch, r0 + keepOffset, keepCount, masterGain);
                            auto* dst = mixRing.getWritePointer (ch, r0 + keepOffset);
                            for (int i = 0; i < keepCount; ++i)
                                if (! std::isfinite (dst[i]))
                                    dst[i] = 0.0f;
                            const float mag = mixRing.getMagnitude (ch, r0 + keepOffset, keepCount);
                            if (std::isfinite (mag))
                                mixPeak = juce::jmax (mixPeak, mag);
                        }
                        if (! mixWriter->writeFromAudioSampleBuffer (mixRing, r0 + keepOffset, keepCount))
                        {
                            error = "Writing mix.wav failed.";
                            discardRun();
                            return false;
                        }
                    }
                    mixRing.clear (r0, chunk);
                }
                mixFlushed += chunk;
            }
        }
        if (progress && ! progress ((float) ((double) (start + n) / (double) end)))
        {
            discardRun();   // the caller says nothing
            result.stopped = true;
            error = "Stopped.";
            return false;
        }
    }
    for (auto& o : outs) o.writer.reset();   // closed, so the files are complete before they are moved
    mixWriter.reset();
    if (! moveIntoPlace (pending, error)) return false;
    for (auto& o : outs)
    {
        if (options.writeStems)
            result.stems.push_back ({ o.track->name, o.file.getFullPathName(), o.peak > 0.0f ? (double) juce::Decibels::gainToDecibels (o.peak) : -200.0 });
    }
    if (options.writeMix)
    {
        result.mixFile = mixFile.getFullPathName();
        result.mixPeakDb = (double) juce::Decibels::gainToDecibels (mixPeak, -200.0f);
    }
    result.seconds = (double) stemLength / sampleRate;
    return true;
}

std::unique_ptr<juce::AudioFormatWriter> Session::makeWriter (const juce::File& file, int bits, juce::String& error)
{
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    if (stream == nullptr) { error = "Cannot write " + file.getFullPathName(); return nullptr; }
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (sampleRate).withNumChannels (2).withBitsPerSample (bits == 16 || bits == 24 ? bits : 32));
    if (writer == nullptr) error = "Cannot create a WAV writer for " + file.getFileName();
    return writer;
}
} // namespace olympus
