// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

// The latency compensation of one route (a track's main output, one of its sends, or a sidechain key): the signal leaves the line `delay()` samples
// later. The real-time path (Session::processBlock) and the offline render (Session::renderStems) both use it, so they delay a route
// the same way. setDelay allocates and runs on the message thread; pushAndAdd allocates nothing and takes no lock (audio thread).
class DelayLine
{
public:
    // Message thread. A delay that is already set keeps the samples it holds; a new one starts silent.
    void setDelay (int samples)
    {
        samples = juce::jmax (0, samples);
        if (samples == delaySamples)
            return;
        delaySamples = samples;
        ring.setSize (2, juce::jmax (1, samples), false, true, false);
        ring.clear();
        pos = 0;
    }

    int delay() const noexcept { return delaySamples; }
    int position() const noexcept { return pos; }
    const juce::AudioBuffer<float>& samples() const noexcept { return ring; }   // what the line holds, for the checks

    // Empties the line (its samples and its position); the delay stays. Audio thread safe.
    void clear() noexcept
    {
        ring.clear();
        pos = 0;
    }

    // Stores the first n samples of src (channels 0 and 1) and adds the samples that leave the line, scaled by gain, into dst from
    // dstOffset, on its first dstChannels channels (at most two). With no delay the source itself is added. Audio thread.
    void pushAndAdd (const juce::AudioBuffer<float>& src, int n, juce::AudioBuffer<float>& dst, int dstOffset, int dstChannels, float gain) noexcept
    {
        jassert (src.getNumChannels() >= 2 && n <= src.getNumSamples());
        const int outChannels = juce::jmin (2, dstChannels, dst.getNumChannels());
        if (delaySamples <= 0)
        {
            for (int ch = 0; ch < outChannels; ++ch)
                dst.addFrom (ch, dstOffset, src, ch, 0, n, gain);
            return;
        }
        float* ring0 = ring.getWritePointer (0);
        float* ring1 = ring.getWritePointer (1);
        const float* in0 = src.getReadPointer (0);
        const float* in1 = src.getReadPointer (1);
        for (int i = 0; i < n; ++i)
        {
            const float out0 = ring0[pos];
            const float out1 = ring1[pos];
            ring0[pos] = in0[i];
            ring1[pos] = in1[i];
            if (outChannels > 0) dst.addSample (0, dstOffset + i, out0 * gain);
            if (outChannels > 1) dst.addSample (1, dstOffset + i, out1 * gain);
            if (++pos >= delaySamples)
                pos = 0;
        }
    }

    // Delays the first n samples of the first two channels of `b` in place. Audio thread.
    void delayInPlace (juce::AudioBuffer<float>& b, int n) noexcept
    {
        if (delaySamples <= 0)
            return;
        jassert (b.getNumChannels() >= 2 && n <= b.getNumSamples());
        for (int i = 0; i < n; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                const float in = b.getSample (ch, i);
                b.setSample (ch, i, ring.getSample (ch, pos));
                ring.setSample (ch, pos, in);
            }
            if (++pos >= delaySamples)
                pos = 0;
        }
    }

private:
    juce::AudioBuffer<float> ring;   // 2 x max (1, delay): preallocated by setDelay, never resized on the audio thread
    int delaySamples = 0;
    int pos = 0;
};
