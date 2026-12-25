// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: audio files, their pool and the stretched copies.

#include "../Session.h"

namespace olympus
{
std::shared_ptr<const juce::AudioBuffer<float>> Session::findStretched (const std::shared_ptr<const juce::AudioBuffer<float>>& source, double rate, double ratio, double pitch,
                                                               bool fast, const std::vector<StretchWarp>& warp)
{
    for (auto it = stretchCache.begin(); it != stretchCache.end();)
    {
        auto alive = it->audio.lock();
        if (alive == nullptr)
        {
            it = stretchCache.erase (it);
            continue;
        }
        const bool sameWarp = it->warp.size() == warp.size()
                              && std::equal (warp.begin(), warp.end(), it->warp.begin(),
                                             [] (const StretchWarp& a, const StretchWarp& b) { return a.source == b.source && a.out == b.out; });
        if (it->source.lock() == source && it->rate == rate && it->ratio == ratio && it->pitch == pitch && it->fast == fast && sameWarp)
            return alive;
        ++it;
    }
    return nullptr;
}

void Session::rememberStretched (const std::shared_ptr<const juce::AudioBuffer<float>>& source, double rate, double ratio, double pitch, bool fast,
                        const std::vector<StretchWarp>& warp, const std::shared_ptr<const juce::AudioBuffer<float>>& audio)
{
    for (auto it = stretchCache.begin(); it != stretchCache.end();)
        it = it->audio.expired() ? stretchCache.erase (it) : std::next (it);
    StretchCacheEntry entry;
    entry.source = source;
    entry.rate = rate;
    entry.ratio = ratio;
    entry.pitch = pitch;
    entry.fast = fast;
    entry.warp = warp;
    entry.audio = audio;
    stretchCache.push_back (std::move (entry));
}

std::shared_ptr<const juce::AudioBuffer<float>> Session::stretchedAudioLocked (const Clip& c, double rate)
{
    if (c.source == nullptr)
        return nullptr;
    if (auto found = findStretched (c.source, rate, c.stretch, c.pitch, c.stretchFast, c.warp))
        return found;
    const auto audio = renderStretched (*c.source, stretchMap (c.source->getNumSamples(), c.stretch, c.warp), c.pitch, c.stretchFast, rate);
    rememberStretched (c.source, rate, c.stretch, c.pitch, c.stretchFast, c.warp, audio);
    return audio;
}

std::shared_ptr<const juce::AudioBuffer<float>> Session::pooledAudio (const juce::File& file, double& rate, juce::String& error)
{
    if (! std::isfinite (rate) || rate < 0.0)
        rate = 0.0;
    const auto key = file.getFullPathName();
    if (auto it = pool.find (key); it != pool.end())
        if (auto found = it->second.lock())
            return found;
    auto buffer = std::make_shared<juce::AudioBuffer<float>>();
    double got = 0.0;
    if (! readAudio (file, rate, *buffer, got, error))
        return nullptr;
    if (rate <= 0.0)
        rate = got;
    for (auto it = pool.begin(); it != pool.end();)
        it = it->second.expired() ? pool.erase (it) : std::next (it);
    pool[key] = buffer;
    return buffer;
}

bool Session::readAudio (const juce::File& file, double wantedRate, juce::AudioBuffer<float>& out, double& rateOut, juce::String& error)
{
    const juce::int64 fileSize = file.getSize();
    if (fileSize <= 0) { error = file.getFileName() + " contains no audio."; return false; }
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr) { error = "Cannot read the audio file " + file.getFullPathName(); return false; }
    if (! std::isfinite (reader->sampleRate) || reader->sampleRate <= 0.0) { error = file.getFileName() + " has an invalid sample rate."; return false; }
    if (reader->numChannels == 0 || reader->lengthInSamples <= 0) { error = file.getFileName() + " contains no audio."; return false; }
    if (reader->lengthInSamples > (juce::int64) std::numeric_limits<int>::max()) { error = file.getFileName() + " is too long to load."; return false; }
    if ((double) reader->lengthInSamples > reader->sampleRate * 3600.0 * limits::kAudioFileHours) { error = file.getFileName() + " is longer than two hours."; return false; }

    const bool isWav = reader->getFormatName() == "WAV file";
    const bool isAiff = reader->getFormatName() == "AIFF file";
    if (isWav || isAiff)
    {
        const juce::int64 minHeader = isWav ? 44 : 54;
        const juce::int64 bytesPerSample = (juce::int64) (reader->bitsPerSample / 8);
        if (reader->bitsPerSample < 8 || (reader->bitsPerSample % 8) != 0 || bytesPerSample <= 0
            || fileSize <= minHeader
            || (juce::int64) reader->numChannels > (fileSize - minHeader) / bytesPerSample)
        {
            error = file.getFileName() + " is truncated or corrupt.";
            return false;
        }
        const juce::int64 frameBytes = (juce::int64) reader->numChannels * bytesPerSample;
        if (reader->lengthInSamples > (fileSize - minHeader) / frameBytes)
        {
            error = file.getFileName() + " is truncated or corrupt.";
            return false;
        }
    }
    else if (reader->lengthInSamples / 8192 > fileSize)
    {
        error = file.getFileName() + " is truncated or corrupt.";
        return false;
    }

    const int len = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> raw (2, len);
    raw.clear();
    if (! reader->read (&raw, 0, len, 0, true, true))
    {
        error = file.getFileName() + " is truncated or corrupt.";
        return false;
    }
    if (reader->numChannels == 1)
        raw.copyFrom (1, 0, raw, 0, 0, len);
    const double rate = (std::isfinite (wantedRate) && wantedRate > 0.0) ? wantedRate : reader->sampleRate;
    rateOut = rate;
    if (std::abs (rate - reader->sampleRate) < 0.5)
    {
        out = std::move (raw);
        return true;
    }
    const double resampledLen = std::ceil ((double) len * (rate / reader->sampleRate));
    if (! std::isfinite (resampledLen) || resampledLen > (double) std::numeric_limits<int>::max())
    {
        error = file.getFileName() + " is too long to resample.";
        return false;
    }
    out = resampled (raw, reader->sampleRate, rate);
    return true;
}

juce::AudioBuffer<float> Session::resampled (const juce::AudioBuffer<float>& raw, double fromRate, double toRate)
{
    const int len = raw.getNumSamples();
    if (len <= 0 || ! (fromRate > 0.0) || ! (toRate > 0.0) || ! std::isfinite (fromRate) || ! std::isfinite (toRate))
        return {};
    const double ratio = fromRate / toRate;
    const double wanted = std::ceil ((double) len / ratio);
    if (! std::isfinite (wanted) || wanted > (double) (std::numeric_limits<int>::max() - 16))
        return {};
    const int outLen = (int) wanted;
    juce::AudioBuffer<float> out (2, outLen);
    for (int ch = 0; ch < 2; ++ch)
    {
        juce::LagrangeInterpolator resampler;
        resampler.process (ratio, raw.getReadPointer (ch), out.getWritePointer (ch), outLen, len, 0);
    }
    return out;
}
} // namespace olympus
