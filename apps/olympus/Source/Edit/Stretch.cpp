// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: region effects, stretching, silence and conforming clips to the tempo.

#include "../Edit.h"

namespace olympus
{
bool Editor::stretchClip (int track, int clip, const StretchParams& params, bool dryRun, StretchResult& result, juce::String& error)
{
    std::shared_ptr<const juce::AudioBuffer<float>> source, audioBefore, rendered;
    double rate = 0.0;
    juce::int64 oldOffset = 0, oldLength = 0, oldFadeIn = 0, oldFadeOut = 0;
    std::size_t oldEnvCount = 0;
    juce::int64 newFadeIn = 0, newFadeOut = 0;
    std::vector<ClipGainPoint> newEnv;
    std::vector<pdsp::WarpAnchor> newMap;
    bool identity = false;
    StretchResult r;
    {
        const juce::ScopedLock sl (session.lock);
        if (isTrack (track) && session.tracks[(size_t) track]->isMidi) { error = "Track '" + session.tracks[(size_t) track]->name + "' is a MIDI track: it has no audio clips to stretch."; return false; }
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->audio == nullptr) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then stretch it."; return false; }
        rate = session.sampleRate;
        source = c->source != nullptr ? c->source : c->audio; // the file's audio, unstretched
        const juce::int64 srcLen = source->getNumSamples();
        const juce::String why = stretchProblem (srcLen, rate, params.ratio, params.pitch, params.warp);
        if (why.isNotEmpty()) { error = "Cannot stretch clip '" + c->name + "': " + why + "."; return false; }

        // positions: the old audio sample -> the file's sample -> the new audio sample
        const auto oldMap = stretchMap (srcLen, c->stretch, c->warp);
        newMap = stretchMap (srcLen, params.ratio, params.warp);
        const juce::int64 newLen = (juce::int64) newMap.back().out;
        const auto toNew = [&] (double audioPos) { return pdsp::mapPosition (newMap, pdsp::unmapPosition (oldMap, audioPos)); };
        const juce::int64 newOffset = juce::jlimit ((juce::int64) 0, newLen - 1, (juce::int64) std::llround (toNew ((double) c->offset)));
        const juce::int64 newEnd = (juce::int64) std::llround (toNew ((double) (c->offset + c->length)));
        const juce::int64 newLength = juce::jmin (juce::jmax ((juce::int64) 1, newEnd - newOffset), newLen - newOffset);
        const double scale = (double) newLength / (double) juce::jmax ((juce::int64) 1, c->length);
        newFadeIn = juce::jlimit ((juce::int64) 0, newLength, (juce::int64) std::llround ((double) c->fadeIn * scale));
        newFadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, newLength, (juce::int64) std::llround ((double) c->fadeOut * scale)), newLength - newFadeIn);
        for (const auto& p : c->gainEnv)
            newEnv.push_back (ClipGainPoint { juce::jlimit ((juce::int64) 0, newLen, (juce::int64) std::llround (toNew ((double) p.at))), p.db });

        r = { c->length, newLength, c->offset, newOffset, params.ratio };
        if (dryRun) { result = r; return true; }

        identity = params.ratio == 1.0 && params.pitch == 0.0 && params.warp.empty();
        oldOffset = c->offset;
        oldLength = c->length;
        oldFadeIn = c->fadeIn;
        oldFadeOut = c->fadeOut;
        oldEnvCount = c->gainEnv.size();
        audioBefore = c->audio;
        if (! identity)
            rendered = session.findStretched (source, rate, params.ratio, params.pitch, params.fast, params.warp);
    }
    if (! identity && rendered == nullptr)
    {
        // the render runs without the lock; the cache entry is taken under it
        slowly ([&] { rendered = renderStretched (*source, newMap, params.pitch, params.fast, rate); });
        const juce::ScopedLock sl (session.lock);
        session.rememberStretched (source, rate, params.ratio, params.pitch, params.fast, params.warp, rendered);
    }

    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    // the clip may have changed while the render ran: a changed clip is refused, not guessed at
    if (session.sampleRate != rate || c->audio != audioBefore || (c->source != nullptr ? c->source : c->audio) != source
        || c->offset != oldOffset || c->length != oldLength || c->fadeIn != oldFadeIn || c->fadeOut != oldFadeOut
        || c->gainEnv.size() != oldEnvCount)
    {
        error = "Clip '" + c->name + "' changed while its stretch was rendered; nothing was changed. Try again.";
        return false;
    }
    result = r;
    auto before = captureIfNeeded (kNoMidi);
    c->offset = r.offsetAfter;
    c->length = r.lengthAfter;
    c->fadeIn = newFadeIn;
    c->fadeOut = newFadeOut;
    for (std::size_t i = 0; i < newEnv.size(); ++i)
        c->gainEnv[i].at = newEnv[i].at; // the same points in the same order: the map is monotone
    if (identity)
    {
        c->audio = source; // back to the file's own buffer, which the pool shares
        c->source = nullptr;
        c->stretch = 1.0;
        c->pitch = 0.0;
        c->stretchFast = false;
        c->warp.clear();
    }
    else
    {
        c->source = source;
        c->audio = rendered;
        c->stretch = params.ratio;
        c->pitch = params.pitch;
        c->stretchFast = params.fast;
        c->warp = params.warp;
    }
    record (before, "Stretch clip");
    return true;
}

juce::File Editor::clipEffectsFolder() const
{
    const juce::ScopedLock sl (session.lock);
    const auto projName = juce::File::createLegalFileName (session.name.isNotEmpty() ? session.name : "Untitled");
    return session.projectFile != juce::File()
               ? session.projectFile.getParentDirectory().getChildFile (projName + " Effects")
               : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Olympus Effects");
}

bool Editor::chainAsClipEffects (int track, std::vector<ClipEffectSpec>& specs, juce::String& error) const
{
    specs.clear();
    const Session::StatePrefetch states (session);   // the plugins' states, read before the lock is taken
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    const auto& t = *session.tracks[(size_t) track];
    for (const auto& slot : t.chain)
    {
        if (slot->bypass) continue;
        if (slot->wet < 1.0f) { error = "'" + slot->plugin + "' is mixed at " + juce::String (juce::roundToInt (slot->wet * 100.0f)) + "%: a clip's effects are always 100% wet. Set it to 100% first."; return false; }
        specs.push_back ({ slot->plugin, session.stateOf (*slot) });
    }
    if (specs.empty()) { error = "Track '" + t.name + "' has no plugin that is on."; return false; }
    return true;
}

bool Editor::setClipEffects (int track, int clip, const std::vector<ClipEffectSpec>& specs, const juce::File& folder, bool dryRun,
                     ClipEffectsResult& result, juce::String& error)
{
    // what the render needs, read under the lock
    juce::File original, fileBefore, folderUse = folder;
    std::shared_ptr<const juce::AudioBuffer<float>> audioBefore, sourceBefore;
    juce::String clipName, trackName;
    juce::int64 oldOffset = 0, oldLength = 0, oldFadeIn = 0, oldFadeOut = 0;
    std::size_t oldEnvCount = 0, oldFxCount = 0;
    juce::File oldFxOriginal;
    double rate = 0.0;
    int trackNumber = track;
    StretchParams stretchParams;
    bool stretched = false, hadEffects = false;
    {
        const juce::ScopedLock sl (session.lock);
        if (session.renderBusy.load()) { error = "A render is running: wait for it or cancel it first."; return false; }
        if (session.recording.load()) { error = "A take is recording: stop recording, then set the clip's effects."; return false; }
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        trackName = t.name;
        if (t.isBus()) { error = "Track '" + t.name + "' is a bus: it has no clips, so it has no clip effects."; return false; }
        if (t.isMidi) { error = "Track '" + t.name + "' is a MIDI track: it has no audio clips to process."; return false; }
        if (t.frozen) { error = "Track '" + t.name + "' is frozen: unfreeze it first, its audio is baked in and cannot take effects."; return false; }
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        clipName = c->name;
        // a clip with effects renders from its original, so a lost render can be made again or the original restored
        if (c->audio == nullptr && c->fx.empty()) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then set its effects."; return false; }
        for (const auto& s : specs)
            if (! session.catalog.has (s.plugin))
            { error = "No plugin named '" + s.plugin + "' is installed: it cannot go in a clip's chain (list_plugins names the installed ones)."; return false; }
        hadEffects = ! c->fx.empty();
        if (specs.empty() && ! hadEffects)
            return true; // nothing to restore: no change and no undo step
        rate = session.sampleRate;
        original = hadEffects ? c->fxOriginal : c->file;
        fileBefore = c->file;
        audioBefore = c->audio;
        sourceBefore = c->source;
        oldOffset = c->offset;
        oldLength = c->length;
        oldFadeIn = c->fadeIn;
        oldFadeOut = c->fadeOut;
        oldEnvCount = c->gainEnv.size();
        oldFxCount = c->fx.size();
        oldFxOriginal = c->fxOriginal;
        stretched = c->isStretched();
        stretchParams.ratio = c->stretch;
        stretchParams.pitch = c->pitch;
        stretchParams.fast = c->stretchFast;
        stretchParams.warp = c->warp;
    }
    result = {};
    result.original = original;

    // the original, as the project's pool reads it at the session's rate
    juce::String loadErr;
    const auto originalAudio = session.loadPooled (original, loadErr);
    if (originalAudio == nullptr)
    { error = "Clip '" + clipName + "': its original audio cannot be read (" + loadErr + "); nothing was changed."; return false; }
    const juce::int64 length = originalAudio->getNumSamples();
    result.samples = length;

    // the private instances, in order, made the way a track's are (a plugin that cannot run stereo is refused with its reason)
    std::vector<std::unique_ptr<Slot>> slots;
    std::vector<ClipEffect> newFx;
    const auto releaseAll = [&slots]
    {
        for (auto& s : slots)
            if (s->instance != nullptr) s->instance->releaseResources();
        slots.clear();
    };
    for (const auto& spec : specs)
    {
        juce::String problem;
        auto slot = session.makeSlot (spec.plugin, spec.state.getSize() > 0 ? &spec.state : nullptr, problem, rate, false);
        if (slot == nullptr)
        {
            releaseAll();
            error = "Clip '" + clipName + "': " + problem + "; nothing was changed.";
            return false;
        }
        slot->instance->setPlayHead (nullptr); // the render reads no transport: the same bytes whatever the playhead is
        slot->instance->releaseResources();    // an offline render: prepared again in non-realtime mode, as a mix render is
        slot->instance->setNonRealtime (true);
        slot->instance->prepareToPlay (rate, kBlockSize);
        ClipEffect fx;
        fx.plugin = spec.plugin;
        slot->instance->getStateInformation (fx.state); // the whole state, so a re-apply or a save gives the same plugin back
        newFx.push_back (std::move (fx));
        result.names.add (spec.plugin);
        slots.push_back (std::move (slot));
    }

    if (dryRun)
    {
        releaseAll();
        return true;
    }

    // the render: the original plus the chain's latency of silence, through the chain block by block; the first `latency` samples of
    // the chain's output are the latency and are not kept, and the output stops where the original does
    std::shared_ptr<const juce::AudioBuffer<float>> effectsAudio;
    if (! slots.empty())
    {
        juce::int64 latency = 0;
        for (const auto& s : slots)
            latency += s->latency();
        auto out = std::make_shared<juce::AudioBuffer<float>> (2, (int) length);
        out->clear();
        juce::AudioBuffer<float> work (2, kBlockSize);
        juce::MidiBuffer midi;
        const juce::int64 total = length + latency;
        slowly ([&]
        {
            for (juce::int64 pos = 0; pos < total; pos += kBlockSize)
            {
                for (int ch = 0; ch < 2; ++ch)
                {
                    float* d = work.getWritePointer (ch);
                    const float* src = originalAudio->getReadPointer (juce::jmin (ch, originalAudio->getNumChannels() - 1));
                    for (int i = 0; i < kBlockSize; ++i)
                    {
                        const juce::int64 t = pos + i;
                        const float x = t < length ? src[t] : 0.0f;
                        d[i] = std::isfinite (x) ? x : 0.0f;
                    }
                }
                for (auto& s : slots)
                {
                    s->instance->processBlock (work, midi);
                    midi.clear();
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        float* d = work.getWritePointer (ch);
                        for (int i = 0; i < kBlockSize; ++i)
                            if (! std::isfinite (d[i])) d[i] = 0.0f;
                    }
                }
                for (int i = 0; i < kBlockSize; ++i)
                {
                    const juce::int64 o = pos + i - latency;
                    if (o >= 0 && o < length)
                        for (int ch = 0; ch < 2; ++ch)
                            out->setSample (ch, (int) o, work.getSample (ch, i));
                }
            }
        });
        releaseAll();
        effectsAudio = out;
    }

    // the rendered audio goes to a new file (never an old one: undo needs the files it refers to) and is read back as a project
    // would read it, so the clip plays what the project will load
    std::shared_ptr<const juce::AudioBuffer<float>> playAudio;
    juce::File wavFile;
    if (effectsAudio != nullptr)
    {
        folderUse.createDirectory();
        const auto base = juce::String (trackNumber + 1).paddedLeft ('0', 2) + "-" + juce::File::createLegalFileName (trackName.isNotEmpty() ? trackName : "Track")
                          + "-" + juce::File::createLegalFileName (clipName.isNotEmpty() ? clipName : "Clip") + "-fx";
        wavFile = folderUse.getNonexistentChildFile (base, ".wav", false);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (wavFile.createOutputStream());
        if (stream == nullptr) { error = "Cannot write " + wavFile.getFullPathName() + "; nothing was changed."; return false; }
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                       .withSampleRate (rate)
                                                       .withNumChannels (2)
                                                       .withBitsPerSample (32)
                                                       .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (writer == nullptr)
        {
            stream.reset();
            wavFile.deleteFile();
            error = "Cannot create a WAV writer for " + wavFile.getFileName() + "; nothing was changed.";
            return false;
        }
        const bool written = writer->writeFromAudioSampleBuffer (*effectsAudio, 0, (int) length);
        writer.reset(); // the file is closed before it is read back
        if (! written)
        {
            wavFile.deleteFile();
            error = "Writing " + wavFile.getFileName() + " failed; nothing was changed.";
            return false;
        }
        playAudio = session.loadPooled (wavFile, loadErr);
        if (playAudio == nullptr)
        {
            wavFile.deleteFile();
            error = "The rendered file " + wavFile.getFileName() + " cannot be read back (" + loadErr + "); nothing was changed.";
            return false;
        }
        result.file = wavFile;
    }
    else
    {
        playAudio = originalAudio; // a restore: the original, as the pool holds it
    }

    // a stretched clip is stretched again from the audio it plays now (outside the lock, as stretchClip does)
    std::shared_ptr<const juce::AudioBuffer<float>> stretchedAudio;
    if (stretched)
    {
        const std::vector<pdsp::WarpAnchor> map = stretchMap (length, stretchParams.ratio, stretchParams.warp);
        {
            const juce::ScopedLock sl (session.lock);
            stretchedAudio = session.findStretched (playAudio, rate, stretchParams.ratio, stretchParams.pitch, stretchParams.fast, stretchParams.warp);
        }
        if (stretchedAudio == nullptr)
        {
            slowly ([&] { stretchedAudio = renderStretched (*playAudio, map, stretchParams.pitch, stretchParams.fast, rate); });
            const juce::ScopedLock sl (session.lock);
            session.rememberStretched (playAudio, rate, stretchParams.ratio, stretchParams.pitch, stretchParams.fast, stretchParams.warp, stretchedAudio);
        }
    }

    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    const bool changed = c == nullptr || session.sampleRate != rate || c->audio != audioBefore || c->file != fileBefore
                         || c->source != sourceBefore || c->offset != oldOffset || c->length != oldLength || c->fadeIn != oldFadeIn
                         || c->fadeOut != oldFadeOut || c->gainEnv.size() != oldEnvCount || c->fx.size() != oldFxCount || c->fxOriginal != oldFxOriginal;
    if (changed)
    {
        if (c != nullptr) error = "Clip '" + c->name + "' changed while its effects were rendered; nothing was changed. Try again.";
        if (wavFile != juce::File()) wavFile.deleteFile(); // the render is not used
        result.file = juce::File();
        return false;
    }
    auto before = captureIfNeeded (kNoMidi);
    c->fxOriginal = specs.empty() ? juce::File() : original;
    c->fx = specs.empty() ? std::vector<ClipEffect>() : newFx;
    c->file = specs.empty() ? original : wavFile;
    if (stretched)
    {
        c->source = playAudio;
        c->audio = stretchedAudio;
    }
    else
    {
        c->source = nullptr;
        c->audio = playAudio;
    }
    record (before, specs.empty() ? "Restore clip" : "Clip effects");
    return true;
}

bool Editor::stretchClipBy (int track, int clip, const StretchRequest& req, bool dryRun, StretchOutcome& out, juce::String& error)
{
    StretchParams p;
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const bool lengthForm = req.ratio.has_value() || req.lengthSeconds.has_value() || (req.fromBpm.has_value() && req.toBpm.has_value());
        p.ratio = c->stretch;
        if (req.ratio)
            p.ratio = *req.ratio;
        else if (req.lengthSeconds)
            p.ratio = c->stretch * (*req.lengthSeconds * session.sampleRate) / (double) juce::jmax ((juce::int64) 1, c->length);
        else if (req.fromBpm && req.toBpm)
            p.ratio = *req.fromBpm / *req.toBpm;
        p.pitch = req.pitch ? *req.pitch : c->pitch;
        p.fast = req.fast ? *req.fast : c->stretchFast;
        if (! lengthForm)
            p.warp = c->warp;
    }
    out.pitch = p.pitch;
    out.fast = p.fast;
    return stretchClip (track, clip, p, dryRun, out.result, error);
}

std::vector<juce::int64> Editor::playedTransients (const juce::AudioBuffer<float>& audio, juce::int64 from, juce::int64 count, double rate, double sensitivity)
{
    std::vector<const float*> channels;
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        channels.push_back (audio.getReadPointer (ch) + from);
    if (channels.empty() || count < 1)
        return {};
    const auto found = pdsp::detectTransients (channels, count, rate, sensitivity);
    return { found.begin(), found.end() }; // int64_t is not juce::int64 on Linux
}

bool Editor::transientsOf (int track, int clip, double sensitivity, std::vector<juce::int64>& timeline, juce::String& error)
{
    std::shared_ptr<const juce::AudioBuffer<float>> audio;
    juce::int64 start = 0, offset = 0, length = 0;
    double rate = 0.0;
    {
        const juce::ScopedLock sl (session.lock);
        if (isTrack (track) && session.tracks[(size_t) track]->isMidi) { error = "Track '" + session.tracks[(size_t) track]->name + "' is a MIDI track: it has no audio clips."; return false; }
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->audio == nullptr) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then try again."; return false; }
        audio = c->audio;
        start = c->start;
        offset = c->offset;
        length = c->length;
        rate = session.sampleRate;
    }
    if (offset < 0 || length < 1 || offset + length > audio->getNumSamples()) { error = "The clip plays past the end of its audio; nothing was read."; return false; }
    timeline.clear();
    for (const auto i : playedTransients (*audio, offset, length, rate, sensitivity))
        timeline.push_back (start + i);
    return true;
}

bool Editor::stripSilence (int track, int clip, const SilenceParams& p, bool dryRun, SilenceResult& out, juce::String& error)
{
    if (! std::isfinite (p.thresholdDb) || p.thresholdDb > 0.0 || p.thresholdDb < -120.0) { error = "'threshold_db' must be from -120 to 0 dB."; return false; }
    if (! std::isfinite (p.minSilenceMs) || p.minSilenceMs < 0.0 || p.minSilenceMs > 60000.0) { error = "'min_silence_ms' must be from 0 to 60000."; return false; }
    if (! std::isfinite (p.padMs) || p.padMs < 0.0 || p.padMs > 1000.0) { error = "'pad_ms' must be from 0 to 1000."; return false; }
    if (! std::isfinite (p.fadeMs) || p.fadeMs < 0.0 || p.fadeMs > 1000.0) { error = "'fade_ms' must be from 0 to 1000."; return false; }

    std::shared_ptr<const juce::AudioBuffer<float>> audio;
    juce::String name;
    juce::int64 start = 0, offset = 0, length = 0, fadeIn = 0, fadeOut = 0;
    double rate = 0.0;
    {
        const juce::ScopedLock sl (session.lock);
        if (isTrack (track) && session.tracks[(size_t) track]->isMidi) { error = "Track '" + session.tracks[(size_t) track]->name + "' is a MIDI track: it has no audio clips to strip."; return false; }
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->audio == nullptr) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then try again."; return false; }
        audio = c->audio;
        name = c->name;
        start = c->start;
        offset = c->offset;
        length = c->length;
        fadeIn = c->fadeIn;
        fadeOut = c->fadeOut;
        rate = session.sampleRate;
    }
    if (offset < 0 || length < 1 || offset + length > audio->getNumSamples()) { error = "The clip plays past the end of its audio; nothing was changed."; return false; }

    std::vector<const float*> channels;
    for (int ch = 0; ch < audio->getNumChannels(); ++ch)
        channels.push_back (audio->getReadPointer (ch) + offset);
    const auto regions = pdsp::soundingRegions (channels, length, rate, p.thresholdDb, p.minSilenceMs, p.padMs, p.padMs);
    if (regions.empty())
    {
        error = "Clip '" + name + "' is below " + juce::String (p.thresholdDb, 1) + " dB throughout, so stripping it would leave nothing. Use delete_clip to remove it, or a lower threshold_db.";
        return false;
    }
    out.start = start;
    out.regions = regions;
    out.nothingToCut = regions.size() == 1 && regions[0].start <= 0 && regions[0].end >= length;
    if (dryRun || out.nothingToCut)
        return true;

    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (c->audio != audio || c->start != start || c->offset != offset || c->length != length || c->fadeIn != fadeIn || c->fadeOut != fadeOut)
    {
        error = "Clip '" + c->name + "' changed while its silence was read; nothing was changed. Try again.";
        return false;
    }
    const juce::int64 fadeSamples = (juce::int64) std::llround (p.fadeMs * 0.001 * rate);
    std::vector<Clip> pieces;
    for (const auto& r : regions)
    {
        Clip piece = *c; // as split does: the layer, the gain line, the mute, the stretch and the take all stay
        piece.offset = offset + r.start;
        piece.length = r.end - r.start;
        session.placeStart (piece.start, piece.beatTicks, piece.beatLocked, start + r.start);
        piece.fadeIn = juce::jlimit ((juce::int64) 0, piece.length, r.start == 0 ? fadeIn : fadeSamples);
        piece.fadeOut = juce::jlimit ((juce::int64) 0, piece.length - piece.fadeIn, r.end == length ? fadeOut : fadeSamples);
        pieces.push_back (std::move (piece));
    }
    auto before = captureIfNeeded (kNoMidi);
    auto& clips = session.tracks[(size_t) track]->clips;
    clips.erase (clips.begin() + clip);
    clips.insert (clips.begin() + clip, std::make_move_iterator (pieces.begin()), std::make_move_iterator (pieces.end()));
    record (before, "Strip silence");
    return true;
}

bool Editor::conformToTempo (int track, Grid grid, double sensitivity, bool dryRun, std::vector<ConformClip>& out, juce::String& error)
{
    struct Snap
    {
        int clip = 0;
        juce::String name;
        std::shared_ptr<const juce::AudioBuffer<float>> audio, source;
        juce::int64 start = 0, offset = 0, length = 0, srcLen = 0;
        double stretch = 1.0, pitch = 0.0;
        bool fast = false;
        std::vector<StretchWarp> warp;
        std::vector<juce::int64> transients; // indices from the played part's start
    };
    std::vector<Snap> snaps;
    double rate = 0.0;
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto& trk = *session.tracks[(size_t) track];
        if (trk.isMidi) { error = "Track '" + trk.name + "' is a MIDI track: it has no audio clips to conform."; return false; }
        rate = session.sampleRate;
        for (int i = 0; i < (int) trk.clips.size(); ++i)
        {
            const Clip& c = trk.clips[(size_t) i];
            if (c.mute) continue;
            if (c.audio == nullptr) { error = "Clip '" + c.name + "' has no audio: its file is missing. Put the file back where the project expects it, then conform."; return false; }
            Snap s;
            s.clip = i;
            s.name = c.name;
            s.audio = c.audio;
            s.source = c.source != nullptr ? c.source : c.audio;
            s.start = c.start;
            s.offset = c.offset;
            s.length = c.length;
            s.srcLen = s.source->getNumSamples();
            s.stretch = c.stretch;
            s.pitch = c.pitch;
            s.fast = c.stretchFast;
            s.warp = c.warp;
            snaps.push_back (std::move (s));
        }
    }
    if (snaps.empty()) { error = "Track " + juce::String (track) + " has no unmuted audio clip to conform."; return false; }

    for (auto& s : snaps)
    {
        if (s.offset < 0 || s.length < 1 || s.offset + s.length > s.audio->getNumSamples()) { error = "Clip '" + s.name + "' plays past the end of its audio; nothing was changed."; return false; }
        s.transients = playedTransients (*s.audio, s.offset, s.length, rate, sensitivity);
    }

    std::vector<ConformClip> plans;
    {
        const juce::ScopedLock sl (session.lock);
        for (const auto& s : snaps)
        {
            Clip* c = clipAt (track, s.clip, error);
            if (c == nullptr) return false;
            if (c->audio != s.audio || c->start != s.start || c->offset != s.offset || c->length != s.length || c->stretch != s.stretch)
            {
                error = "Clip '" + c->name + "' changed while its transients were read; nothing was changed. Try again.";
                return false;
            }
        }

        for (const auto& s : snaps)
        {
            ConformClip plan;
            plan.clip = s.clip;
            plan.clipFrom = s.start;
            plan.clipTo = s.start;
            const auto targetOf = [&] (juce::int64 at) { return (juce::int64) std::llround (session.tempo.snapSample ((double) at, grid)); };
            const auto curMap = stretchMap (s.srcLen, s.stretch, s.warp);
            const juce::int64 sEnd = (juce::int64) std::llround (pdsp::unmapPosition (curMap, (double) (s.offset + s.length)));
            juce::int64 start = s.start;
            std::size_t first = 0;

            if (! s.transients.empty() && s.transients[0] < (juce::int64) std::llround (0.010 * rate))
            {
                const juce::int64 at0 = s.start + s.transients[0];
                const juce::int64 to0 = targetOf (at0);
                const juce::int64 newStart = s.start + (to0 - at0);
                first = 1;
                if (newStart < 0)
                    plan.skipped.push_back ({ at0, "moving the clip to put it on the grid would start it before 0" });
                else
                {
                    start = newStart;
                    plan.clipMoved = newStart != s.start;
                    plan.clipTo = newStart;
                    plan.moves.push_back ({ at0, to0 });
                }
            }

            std::vector<StretchWarp> anchors;
            const juce::int64 sOff = (juce::int64) std::llround (pdsp::unmapPosition (curMap, (double) s.offset));
            juce::int64 prevS = 0, prevOut = 0;
            if (sOff > 0)
            {
                anchors.push_back (StretchWarp { sOff, s.offset });
                prevS = sOff;
                prevOut = s.offset;
            }
            for (std::size_t i = first; i < s.transients.size(); ++i)
            {
                const juce::int64 at = start + s.transients[i];
                const juce::int64 to = targetOf (at);
                const juce::int64 sI = (juce::int64) std::llround (pdsp::unmapPosition (curMap, (double) (s.offset + s.transients[i])));
                const juce::int64 outI = s.offset + (to - start);
                if (sI >= sEnd) { plan.skipped.push_back ({ at, "it is past the end of the played part" }); continue; }
                if (sI <= prevS) { plan.skipped.push_back ({ at, "it is on the same source sample as the one before" }); continue; }
                if (outI <= prevOut) { plan.skipped.push_back ({ at, "its grid line does not come after the previous transient's" }); continue; }
                const double segment = (double) (outI - prevOut) / (double) (sI - prevS);
                if (segment < 0.25 || segment > 4.0)
                {
                    plan.skipped.push_back ({ at, "the stretch of the part before it would be " + juce::String (segment, 3) + " (0.25 to 4 allowed)" });
                    continue;
                }
                anchors.push_back (StretchWarp { sI, outI });
                prevS = sI;
                prevOut = outI;
                plan.moves.push_back ({ at, to });
            }

            if (sEnd <= prevS) { error = "Clip '" + s.name + "' is too short to conform; nothing was changed."; return false; }
            const double outEnd = (double) prevOut + (double) (sEnd - prevS) * s.stretch;
            if (sEnd < s.srcLen)
                anchors.push_back (StretchWarp { sEnd, (juce::int64) std::llround (outEnd) });
            plan.params.ratio = (outEnd + (double) (s.srcLen - sEnd) * s.stretch) / (double) s.srcLen;
            plan.params.pitch = s.pitch;
            plan.params.fast = s.fast;
            plan.params.warp = anchors;

            const juce::String why = stretchProblem (s.srcLen, rate, plan.params.ratio, plan.params.pitch, plan.params.warp);
            if (why.isNotEmpty()) { error = "Cannot conform clip '" + s.name + "': " + why + ". Nothing was changed."; return false; }
            plans.push_back (std::move (plan));
        }
    }

    if (! dryRun)
    {
        // every plan was checked above, so a failure from here on is not expected; if one happens, the earlier clips are put back
        Gesture gesture (*this, "Conform to tempo");
        const auto was = session.captureEdit();
        const auto putBack = [&]
        {
            const juce::ScopedLock sl (session.lock);
            session.restoreEdit (was);
            return false;
        };
        for (const auto& plan : plans)
        {
            if (plan.clipMoved && ! moveClip (track, plan.clip, plan.clipTo, error))
                return putBack();
            StretchResult r;
            if (! stretchClip (track, plan.clip, plan.params, false, r, error))
                return putBack();
        }
    }
    out = std::move (plans);
    return true;
}
} // namespace olympus
