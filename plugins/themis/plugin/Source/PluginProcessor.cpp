// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The processor's wiring: buses, latency, state and the call into the engine.

#include "PluginProcessor.h"

#include "PluginEditor.h"

#include <pantheon/dsp/Biquad.h>

#include <algorithm>
#include <array>

ThemisProcessor::ThemisProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undo, "THEMIS", params::createLayout()),
      paramReader (apvts)
{
}

ThemisProcessor::~ThemisProcessor()
{
    stopAnalysis();
    alive->store (false);
    if (pool != nullptr)
        pool->removeAllJobs (true, 10000);
}

void ThemisProcessor::stopAnalysis()
{
    if (analysisThread != nullptr)
        analysisThread->stopThread (2000);
    analysisThread.reset();
}

void ThemisProcessor::prepareToPlay (double sr, int)
{
    stopAnalysis(); // prepare() must not overlap with pump()
    analyzer.prepare (sr);
    lowCrest.prepare (sr);
    bandCrest.prepare (sr);
    scope.prepare (sr);
    loudness.prepare (sr);
    monoLoudness.prepare (sr);
    audition.prepare (sr);
    listen.prepare (sr);
    wasPlaying = false;
    expectedPosition = -1;
    {
        const juce::ScopedLock sl (eventLock); // the meters start over, so the log of what they saw does too (the analysis thread is stopped)
        eventLog.clear();
    }
    prepared = true;
    // A reference decoded for another rate would play at the wrong pitch: stop it now, whether or not the editor is open,
    // and decode it again for this rate (on the message thread). Back at its own rate after a failed decode, the same call lets it play again.
    if (const double decoded = referenceRate.load(); decoded > 0.0 && (std::abs (decoded - sr) > 0.5 || referenceStale.load()))
    {
        referenceStale.store (true);
        listen.setReferenceOn (false);
        juce::MessageManager::callAsync ([this, aliveFlag = alive] {
            if (aliveFlag->load())
                syncReferenceRate();
        });
    }
    analysisThread = std::make_unique<AnalysisThread> (*this, analyzer, loudness);
    analysisThread->startThread();
}

void ThemisProcessor::releaseResources()
{
    prepared = false;
    stopAnalysis();
}

bool ThemisProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
           && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void ThemisProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    if (!prepared || buffer.getNumChannels() < 2 || buffer.getNumSamples() == 0)
        return;

    // Where the host is: playing or not, and its timeline position in samples (-1 when it gives none).
    bool hostPlaying = false;
    int64_t position = -1;
    if (auto* head = getPlayHead())
        if (const auto pos = head->getPosition(); pos.hasValue())
        {
            hostPlaying = pos->getIsPlaying();
            if (const auto t = pos->getTimeInSamples(); t.hasValue())
                position = *t;
        }
    // Reset on play: a start from the beginning of the timeline restarts the measurement (before this block is measured). Playing
    // on from where the last block ended is not a start, so a run of blocks never resets itself.
    if (hostPlaying && position >= 0 && paramReader.resetsOnPlay()
        && position <= static_cast<int64_t> (params::kStartWindowSeconds * getSampleRate()) && (!wasPlaying || position != expectedPosition))
        resetAnalyzer();
    wasPlaying = hostPlaying;
    expectedPosition = hostPlaying && position >= 0 ? position + buffer.getNumSamples() : -1;

    // Measure first: everything below sees the input, whatever is being auditioned. The FFT work happens on the analysis thread.
    const float avgSeconds = paramReader.averagingSeconds();
    const float* l = buffer.getReadPointer (0);
    const float* r = buffer.getReadPointer (1);
    const int n = buffer.getNumSamples();
    analyzer.setAveragingSeconds (avgSeconds);
    analyzer.push (l, r, n);
    lowCrest.setAveragingSeconds (avgSeconds);
    lowCrest.process (l, r, n);
    bandCrest.setAveragingSeconds (avgSeconds);
    bandCrest.process (l, r, n);
    scope.push (l, r, n);
    loudness.process (l, r, n);
    processMonoLoudness (l, r, n);

    // The audition is the only thing that writes to the buffer, and only while a Solo / Mute is engaged. A render
    // (non-realtime) is never altered.
    if (!isNonRealtime())
    {
        audition.process (buffer.getWritePointer (0), buffer.getWritePointer (1), n);
        listen.process (buffer.getWritePointer (0), buffer.getWritePointer (1), n, hostPlaying ? position : -1);
    }
}

// The mono sum (L+R)/2 goes through a second loudness meter as (m, m): what a mono playback sounds like. Converted in
// fixed chunks on the stack, so nothing is allocated on the audio thread.
void ThemisProcessor::processMonoLoudness (const float* l, const float* r, int n)
{
    constexpr int kChunk = 256;
    std::array<float, kChunk> mono {};
    for (int i = 0; i < n; i += kChunk)
    {
        const int count = std::min (kChunk, n - i);
        for (int j = 0; j < count; ++j)
            mono[static_cast<size_t> (j)] = 0.5f * (l[i + j] + r[i + j]);
        monoLoudness.process (mono.data(), mono.data(), count);
    }
}

// ---- listening aids -------------------------------------------------------------------------
void ThemisProcessor::updateListen()
{
    if (leavingClip != nullptr && listen.referenceFaded())
    {
        listen.setClip (nullptr);
        retiredClips.push_back (std::move (leavingClip));
    }
    if (!retiredClips.empty() && listen.retiredClipSafe())
        retiredClips.clear();

    syncReferenceRate();

    const float master = loudness.hasData() ? loudness.integrated() : themis::LoudnessMeter::kSilence;
    previewDb = previewOn.load() ? themis::listen::previewGainDb (master, deliveryTarget().lufs) : 0.0f;
    listen.setMasterGainDb (previewDb);
    refGain = referenceClip != nullptr ? themis::listen::referenceGainDb (*referenceClip, master + previewDb) : themis::listen::ReferenceGain {};
    if (leavingClip == nullptr)
        listen.setReferenceGainDb (refGain.db); // a removed clip fades out at the gain it was heard at
}

// Message thread. A reference decoded for another sample rate would play at the wrong pitch: it is switched off (prepareToPlay
// does that too, at once) and decoded again for the current rate.
void ThemisProcessor::syncReferenceRate()
{
    const double sr = getSampleRate();
    if (referenceClip == nullptr || sr <= 0.0)
        return;
    if (std::abs (referenceRate.load() - sr) <= 0.5)
    {
        // Back at the rate it was decoded for (a decode for another one may have failed): it plays again.
        referenceStale.store (false);
        referenceProblem.clear();
        failedRate = 0.0;
        return;
    }
    referenceStale.store (true);
    listen.setReferenceOn (false);
    if (!loadingReference.load() && std::abs (failedRate - sr) > 0.5) // tried once for each rate: the editor's timer comes here all the time
        loadReference (referenceFile, [this, sr] (const juce::String& error) { // called only while the processor is there
            referenceProblem = error;
            failedRate = error.isEmpty() ? 0.0 : sr;
            if (error.isNotEmpty())
                syncReferenceRate(); // the host may have moved on to another rate meanwhile, or back to the one that plays
        });
}

void ThemisProcessor::clearReference()
{
    ++referenceChoice;
    loadingReference.store (false); // another can be chosen at once
    listen.setReferenceOn (false);
    if (referenceClip != nullptr)
        leavingClip = std::move (referenceClip); // any older one has left: there is no clip to remove before a new one is installed
    referenceFile = juce::File();
    referenceRate.store (0.0);
    referenceStale.store (false);
    referenceProblem.clear();
    failedRate = 0.0;
    updateListen();
}

void ThemisProcessor::loadReference (const juce::File& file, std::function<void (const juce::String&)> onDone)
{
    if (loadingReference.exchange (true))
    {
        onDone ("Already loading a reference.");
        return;
    }
    const double rate = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    if (pool == nullptr)
        pool = std::make_unique<juce::ThreadPool> (1);
    pool->addJob ([this, file, rate, onDone, aliveFlag = alive, choice = referenceChoice] {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        juce::String error;
        auto clip = std::make_unique<themis::ReferenceClip>();
        if (reader == nullptr || reader->lengthInSamples <= 0)
            error = "Could not read " + file.getFileName();
        else
        {
            const auto length = std::min<juce::int64> (reader->lengthInSamples, static_cast<juce::int64> (kMaxReferenceSeconds * reader->sampleRate));
            juce::AudioBuffer<float> source (2, static_cast<int> (length));
            const bool mono = reader->numChannels < 2;
            reader->read (&source, 0, static_cast<int> (length), 0, true, !mono);
            if (mono)
                source.copyFrom (1, 0, source, 0, 0, static_cast<int> (length));

            // Resampled once, here, so the audio thread only copies samples.
            const double ratio = reader->sampleRate / rate;
            if (ratio > 1.0)
            {
                // The interpolator below has no low-pass of its own: going down (a 96 kHz file at 48 kHz) everything above the new
                // Nyquist would fold back into the band. Two eighth-order Butterworths at 0.42 of the new rate take it out first
                // (about 55 dB down at 1.5x the new Nyquist).
                for (int c = 0; c < 2; ++c)
                {
                    pdsp::Butterworth lowpass[2];
                    for (auto& f : lowpass)
                        f.setup (pdsp::Butterworth::Type::lowpass, 8, reader->sampleRate, 0.42 * rate);
                    float* x = source.getWritePointer (c);
                    for (int i = 0; i < static_cast<int> (length); ++i)
                        x[i] = static_cast<float> (lowpass[1].process (lowpass[0].process (static_cast<double> (x[i]))));
                }
            }
            const auto outLength = static_cast<size_t> (static_cast<double> (length) / ratio);
            clip->left.resize (outLength);
            clip->right.resize (outLength);
            for (int c = 0; c < 2; ++c)
            {
                juce::LagrangeInterpolator interp;
                auto& out = c == 0 ? clip->left : clip->right;
                interp.process (ratio, source.getReadPointer (c), out.data(), static_cast<int> (outLength), static_cast<int> (length), 0);
            }
            clip->measure (rate);
            if (clip->integratedLufs <= themis::LoudnessMeter::kSilence + 1.0f)
                error = file.getFileName() + " is too short or silent to measure.";
        }
        juce::MessageManager::callAsync ([this, file, rate, onDone, error, aliveFlag, choice, raw = clip.release()] {
            std::unique_ptr<themis::ReferenceClip> loaded (raw);
            if (!aliveFlag->load())
                return;
            if (choice != referenceChoice)
            {
                onDone ({}); // removed in the meantime (and the flag may be another load's by now)
                return;
            }
            loadingReference.store (false);
            if (error.isEmpty() && getSampleRate() > 0.0 && std::abs (rate - getSampleRate()) > 0.5)
            {
                loaded.reset(); // the host changed the rate while this was decoding: decode again for the new one
                loadReference (file, onDone);
                return;
            }
            if (error.isEmpty())
            {
                // The old clip stays alive until the audio thread has finished a block without it (updateListen frees it: the editor's timer calls it, and so does the
                // next load; with the editor closed an old clip therefore waits for the next one).
                listen.setClip (loaded.get());
                for (auto* old : { &referenceClip, &leavingClip })
                    if (*old != nullptr)
                        retiredClips.push_back (std::move (*old));
                referenceClip = std::move (loaded);
                referenceFile = file;
                referenceRate.store (rate);
                referenceStale.store (false);
                referenceProblem.clear();
                failedRate = 0.0;
                updateListen();
            }
            onDone (error);
        });
    });
}

juce::AudioProcessorEditor* ThemisProcessor::createEditor()
{
    return new ThemisEditor (*this);
}

// ---- state ------------------------------------------------------------------------------------
void ThemisProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    {
        const juce::ScopedLock sl (curveLock);
        if (customCurveValid)
            state.setProperty ("customCurve", juce::String (customCurve.toJson()), nullptr);
    }
    programs.saveTo (state);
    ab.saveTo (state);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void ThemisProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName (apvts.state.getType()))
        return;
    auto tree = juce::ValueTree::fromXml (*xml);
    // Auto reset is on by default now. A session saved before it existed stores no value for it: give it the old default (off).
    if (! tree.getChildWithProperty ("id", params::resetOnPlay).isValid())
    {
        juce::ValueTree stored ("PARAM");
        stored.setProperty ("id", params::resetOnPlay, nullptr);
        stored.setProperty ("value", 0.0, nullptr);
        tree.appendChild (stored, nullptr);
    }
    // The reference is for listening and is not saved, so the one of the session before must not stay in this one. The message thread owns it; the host may load on another.
    int session = 0;
    {
        const juce::ScopedLock sl (curveLock);
        session = ++sessionLoads;
    }
    if (juce::MessageManager::existsAndIsCurrentThread())
        clearReference();
    else
        juce::MessageManager::callAsync ([this, session, aliveFlag = alive] {
            if (aliveFlag->load() && session == sessionLoads.load())
                clearReference();
        });
    ui::loadSession (apvts, tree);
    programs.loadFrom (tree); // a session from before the presets names none: it opens on Default, with its own settings
    ab.loadFrom (tree); // a session from before A / B has no abSlot: it opens on slot 0

    // The loaded state replaces the custom curve; one without a (valid) curve must not keep the previous one.
    themis::TargetCurve c;
    const bool valid = themis::TargetCurve::fromJson (tree.getProperty ("customCurve").toString().toStdString(), c);
    const juce::ScopedLock sl (curveLock);
    customCurveValid = valid;
    ++curveCount;
    if (valid)
        customCurve = c;
}

// ---- analysis / targets -----------------------------------------------------------------------
bool ThemisProcessor::readSpectrum (themis::BandArray& out) const
{
    if (!analyzer.hasData())
        return false;
    analyzer.readNormalisedDb (out);
    return true;
}

bool ThemisProcessor::readMonoFold (themis::BandArray& out) const
{
    if (!analyzer.hasMonoFoldData())
        return false;
    analyzer.readMonoFoldDb (out);
    return true;
}

bool ThemisProcessor::readPhase (themis::PhaseBands& out) const
{
    if (!analyzer.hasMonoFoldData())
        return false;
    analyzer.readPhase (out);
    return true;
}

const themis::DeviceProfile* ThemisProcessor::activeDevice() const
{
    return params::deviceForChoice (static_cast<int> (paramReader.value (params::device)));
}

bool ThemisProcessor::readLowCrest (float& outDb) const
{
    if (!lowCrest.hasData())
        return false;
    outDb = lowCrest.crestDb();
    return true;
}

bool ThemisProcessor::readBandCrest (themis::bandcrest::Crests& out) const
{
    out = bandCrest.crestDb();
    return bandCrest.hasData();
}

int ThemisProcessor::deliveryIndex() const
{
    return juce::jlimit (0, params::kNumLoudnessTargets - 1, static_cast<int> (paramReader.value (params::loudnessTarget)));
}

const params::LoudnessTarget& ThemisProcessor::deliveryTarget() const
{
    return params::loudnessTargets[deliveryIndex()];
}

juce::String ThemisProcessor::deliveryChoiceText() const
{
    return params::loudnessTargetNames()[deliveryIndex()];
}

themis::MasterInputs ThemisProcessor::masterInputs() const
{
    themis::MasterInputs in;
    in.analysedSeconds = loudness.seconds();
    in.haveLoudness = loudness.hasData();
    in.integratedLufs = loudness.integrated();
    const auto& delivery = deliveryTarget();
    in.targetLufs = delivery.lufs;
    in.truePeakCeilingDb = paramReader.truePeakCeilingDb();
    in.deliveryName = delivery.shortName;
    readClip (in.clip);
    in.maxShortTermLufs = loudness.maxShortTerm();
    in.loudnessRangeLu = loudness.loudnessRange();
    // The mono sum counts as measured once its time has passed, even when it is silent (the channels cancel): hasData() would hide that case.
    in.mono = themis::monoloud::compare (loudness.integrated(), loudness.hasData(), monoLoudness.integrated(),
                                         monoLoudness.seconds() >= themis::LoudnessMonitor::kMinSeconds);
    in.haveBlockDynamics = loudness.hasBlockDynamics();
    in.blockDynamicsDb = loudness.blockDynamicsDb();
    in.haveSilence = analyzer.soundHeard();
    in.leadingSilenceSeconds = analyzer.leadingSilenceSeconds();
    in.trailingSilenceSeconds = analyzer.trailingSilenceSeconds();

    themis::BandArray measured {}, fold {};
    in.haveCurve = readSpectrum (measured); // for narrow rings only: judged against each band's own neighbours, never the target
    in.curveDb = measured;
    const double fs = getSampleRate();
    in.usableMaxHz = fs > 0.0 ? themis::BandGrid::usableMaxHz (fs) : themis::BandGrid::kMaxHz;
    themis::PhaseBands phase {};
    in.havePhase = readPhase (phase);
    if (readMonoFold (fold)) // the plan only uses the mono fold: the device is judged against the reference, which is taste
    {
        if (in.haveCurve)
            themis::addMonoFold (in.translation, measured, fold);
        else if (in.havePhase && hasNoMid())
            themis::addMonoFoldWithoutMid (in.translation, phase.levelDb, fold);
    }
    if (in.havePhase)
        in.phase = themis::analysePhase (phase);
    in.haveCrest = readLowCrest (in.lowCrestDb);

    in.frames.resize (themis::FrameHistory::kCapacity);
    in.frames.resize (static_cast<size_t> (frameHistory().copyRecent (in.frames.data(), themis::FrameHistory::kCapacity)));
    in.spectrum.resize (themis::SpectrumHistory::kCapacity);
    in.spectrum.resize (static_cast<size_t> (spectrumHistory().copyRecent (in.spectrum.data(), themis::SpectrumHistory::kCapacity)));
    return in;
}

themis::events::EventLog ThemisProcessor::eventLogCopy() const
{
    const juce::ScopedLock sl (eventLock);
    return eventLog;
}

// Analysis thread, once per pump. Reads what the meters publish (never the audio) and feeds the event log. Nothing is read while a
// reset is pending (readClip reports no data then), and the log is cleared the first time audio is measured after a reset.
void ThemisProcessor::observeEvents()
{
    themis::ClipTotals clip;
    if (!readClip (clip))
        return;
    themis::events::Reading r;
    r.seconds = loudness.seconds();
    r.clipped = clip.clipEvents > 0 || clip.overSamples > 0;
    r.truePeakDb = clip.truePeakDb;
    r.ceilingDb = paramReader.truePeakCeilingDb();
    r.haveLoudness = loudness.hasData();
    r.shortTermLufs = loudness.shortTerm();
    r.targetLufs = deliveryTarget().lufs;

    const juce::ScopedLock sl (eventLock);
    if (const uint32_t generation = resetCount.load (std::memory_order_relaxed); generation != eventsResetCount)
    {
        eventsResetCount = generation;
        eventLog.clear();
    }
    eventLog.observe (r);
}

bool ThemisProcessor::readClip (themis::ClipTotals& out) const
{
    out = analyzer.clipTotals();
    return out.have;
}

themis::TargetCurve ThemisProcessor::activeTarget() const
{
    const auto& built = themis::TargetCurve::builtIns();
    const int idx = static_cast<int> (paramReader.value (params::target));
    if (idx >= 0 && idx < params::customTargetIndex())
        return built[static_cast<size_t> (idx)];
    const juce::ScopedLock sl (curveLock);
    return customCurveValid ? customCurve : built.front();
}

bool ThemisProcessor::hasCustomCurve() const
{
    const juce::ScopedLock sl (curveLock);
    return customCurveValid;
}

bool ThemisProcessor::customWithoutCurve() const
{
    return static_cast<int> (paramReader.value (params::target)) >= params::customTargetIndex() && !hasCustomCurve();
}

usage::Input ThemisProcessor::usageState() const
{
    usage::Input in;
    in.signal = stereoScope().hasData();
    in.auditionActive = auditionSwitches().active();
    in.comparing = streamingPreview() || referenceOn();
    in.analysedSeconds = loudnessMonitor().seconds();
    in.measurementStarted = measurementStarted();
    in.resetOnPlay = paramReader.resetsOnPlay();
    in.customWithoutCurve = customWithoutCurve();
    return in;
}

void ThemisProcessor::setParameterValue (const juce::String& id, float plainValue)
{
    if (auto* p = apvts.getParameter (id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (plainValue));
        p->endChangeGesture();
    }
}

bool ThemisProcessor::putCustomCurve (const themis::TargetCurve& c, bool valid, int session)
{
    const juce::ScopedLock sl (curveLock);
    if (session != sessionLoads.load())
        return false;
    customCurve = c;
    customCurveValid = valid;
    ++curveCount;
    return true;
}

// There is one custom curve and it is not a parameter: without this UNDO would bring the target choice back but not the curve that was replaced.
struct ThemisProcessor::CurveChange : juce::UndoableAction
{
    CurveChange (ThemisProcessor& p, const themis::TargetCurve& c, int forSession, const juce::ScopedLock&) : owner (p), before (p.customCurve), after (c), hadOne (p.customCurveValid), session (forSession) {}
    bool perform() override { return owner.putCustomCurve (after, true, session); }
    bool undo() override { return owner.putCustomCurve (before, hadOne, session); }
    ThemisProcessor& owner;
    const themis::TargetCurve before, after;
    const bool hadOne;
    const int session; // a step that a load overtakes on its way into the history (the load clears it) must not touch the next session's curve
};

bool ThemisProcessor::setCustomCurve (const themis::TargetCurve& c, bool selectIt, std::optional<int> session)
{
    ui::beginUndoStep (apvts, "Custom curve");
    std::unique_ptr<CurveChange> change;
    {
        const juce::ScopedLock sl (curveLock); // a host may load a session off this thread
        change = std::make_unique<CurveChange> (*this, c, session.value_or (sessionLoads.load()), sl);
    }
    if (!undo.perform (change.release()))
        return false; // another session was loaded first
    if (session.has_value() && *session != sessionLoads.load())
        return false;
    if (selectIt)
        setParameterValue (params::target, static_cast<float> (params::customTargetIndex()));
    return true;
}

void ThemisProcessor::learnFromFiles (const juce::Array<juce::File>& files, std::function<void (const juce::String&)> onDone)
{
    if (learning.exchange (true))
    {
        onDone ("Already analysing reference tracks.");
        return;
    }

    if (pool == nullptr)
        pool = std::make_unique<juce::ThreadPool> (1);
    pool->addJob ([this, files, onDone, aliveFlag = alive, session = sessionLoads.load()] {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        std::vector<themis::BandArray> tracks;
        juce::StringArray failed;
        for (const auto& file : files)
        {
            if (!aliveFlag->load())
                return;
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            if (reader == nullptr || reader->lengthInSamples <= 0)
            {
                failed.add (file.getFileName());
                continue;
            }
            // On the heap: a TonalAnalyzer holds its history rings (about 390 KB), too big for a pool thread's stack.
            auto analyzerOwner = std::make_unique<themis::TonalAnalyzer>();
            auto& trackAnalyzer = *analyzerOwner;
            trackAnalyzer.prepareOffline (reader->sampleRate); // whole-track average

            constexpr int chunkSize = 1 << 15;
            juce::AudioBuffer<float> buf (2, chunkSize);
            const bool mono = reader->numChannels < 2;
            for (juce::int64 pos = 0; pos < reader->lengthInSamples && aliveFlag->load(); pos += chunkSize)
            {
                const int n = static_cast<int> (std::min<juce::int64> (chunkSize, reader->lengthInSamples - pos));
                reader->read (&buf, 0, n, pos, true, !mono);
                trackAnalyzer.process (buf.getReadPointer (0), buf.getReadPointer (mono ? 0 : 1), n);
            }
            themis::BandArray arr {};
            if (trackAnalyzer.hasData())
            {
                trackAnalyzer.readNormalisedDb (arr);
                tracks.push_back (arr);
            }
            else
                failed.add (file.getFileName() + (trackAnalyzer.hasMonoFoldData() ? " (left and right are out of phase)" : " (too short or silent)"));
        }

        juce::String error;
        themis::TargetCurve curve;
        if (tracks.empty())
            error = "Could not analyse any of the files" + (failed.isEmpty() ? juce::String() : ": " + failed.joinIntoString (", "));
        else
        {
            const auto name = files.size() == 1 ? files[0].getFileNameWithoutExtension()
                                                : "Custom (" + juce::String (static_cast<int> (tracks.size())) + " tracks)";
            curve = themis::TargetCurve::fromTracks (name.toStdString(), tracks);
            if (!failed.isEmpty())
                error = "Skipped: " + failed.joinIntoString (", ");
        }

        juce::MessageManager::callAsync ([this, aliveFlag, curve, error, onDone, session, ok = !tracks.empty()] {
            if (!aliveFlag->load())
                return;
            learning.store (false);
            if (ok ? !setCustomCurve (curve, true, session) : session != sessionLoads.load())
            {
                onDone ("Another session was loaded while the tracks were analysed, so its target was left as it is. Learn again to use them here.");
                return;
            }
            onDone (error);
        });
    });
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ThemisProcessor();
}
