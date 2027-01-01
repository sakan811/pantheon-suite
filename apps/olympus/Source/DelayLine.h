// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

// The latency compensation of one route (a track's main output, one of its sends, or a sidechain key): the signal leaves the line `delay()` samples
// later. The real-time path (Session::processBlock) and the offline render (Session::renderStems) both use it, so they delay a route
// the same way. setDelay allocates and runs on the message thread, under the lock the audio thread takes; the rest allocates nothing and
// takes no lock (audio thread).
// A delay that changes while the line plays (a late plugin bypassed on another track) makes no gap: the line keeps what it holds, goes on at the
// old delay until it holds enough for the new one, and crosses over to it in kFade samples.
class DelayLine
{
public:
    static constexpr int kFade = 512;   // about 10 ms at 48 kHz: long enough that the move is no click

    // Message thread. A line that has played nothing since it was made or cleared is at its new delay at once.
    void setDelay (int samples)
    {
        samples = juce::jmax (0, samples);
        if (samples == wanted)
            return;
        wanted = samples;
        if (! played)
            from = to = samples;
        else if (faded == 0)
            to = samples;       // else the crossover under way ends first, and the next one goes to `wanted`
        grow (juce::jmax (from, to, wanted));
    }

    int delay() const noexcept { return wanted; }
    int position() const noexcept { return pos; }
    const juce::AudioBuffer<float>& samples() const noexcept { return ring; }   // what the line holds, for the checks

    // True when the line changes nothing: no delay, and none it still comes from. A caller that then skips the line calls passed().
    bool atRest() const noexcept { return from == 0 && to == 0; }
    void passed() noexcept { played = true; held = 0; }

    // Empties the line (its samples and its position); the delay stays, and a crossover is over. Audio thread safe.
    void clear() noexcept
    {
        ring.clear();
        pos = held = faded = 0;
        from = to = wanted;
        played = false;
    }

    // Where the playing is interrupted (a start, a skipped track): a crossover that is not over is dropped with what it held, and the line is at its
    // delay at once. A line that is at its delay already keeps its samples. Audio thread safe.
    void settle() noexcept
    {
        if (from != wanted || to != wanted)
            clear();
    }

    // Stores the first n samples of src (channels 0 and 1) and adds the samples that leave the line, scaled by gain, into dst from
    // dstOffset, on its first dstChannels channels (at most two). With no delay the source itself is added. Audio thread.
    void pushAndAdd (const juce::AudioBuffer<float>& src, int n, juce::AudioBuffer<float>& dst, int dstOffset, int dstChannels, float gain) noexcept
    {
        jassert (src.getNumChannels() >= 2 && n <= src.getNumSamples());
        const int outChannels = juce::jmin (2, dstChannels, dst.getNumChannels());
        if (atRest())
        {
            passed();
            for (int ch = 0; ch < outChannels; ++ch)
                dst.addFrom (ch, dstOffset, src, ch, 0, n, gain);
            return;
        }
        const float* in0 = src.getReadPointer (0);
        const float* in1 = src.getReadPointer (1);
        for (int i = 0; i < n; ++i)
        {
            float a = in0[i], b = in1[i];
            step (a, b);
            if (outChannels > 0) dst.addSample (0, dstOffset + i, a * gain);
            if (outChannels > 1) dst.addSample (1, dstOffset + i, b * gain);
        }
    }

    // Delays the first n samples of the first two channels of `b` in place. Audio thread.
    void delayInPlace (juce::AudioBuffer<float>& b, int n) noexcept
    {
        if (atRest())
        {
            passed();
            return;
        }
        jassert (b.getNumChannels() >= 2 && n <= b.getNumSamples());
        float* left = b.getWritePointer (0);
        float* right = b.getWritePointer (1);
        for (int i = 0; i < n; ++i)
            step (left[i], right[i]);
    }

private:
    // One sample in, the sample that leaves the line out.
    void step (float& a, float& b) noexcept
    {
        played = true;
        const float in0 = a, in1 = b;
        a = tap (0, from, in0);
        b = tap (1, from, in1);
        if (to != from && (faded > 0 || held >= to))
        {
            const float g = (float) ++faded / (float) kFade;
            a += g * (tap (0, to, in0) - a);
            b += g * (tap (1, to, in1) - b);
            if (faded >= kFade)
            {
                from = to;
                to = wanted;
                faded = 0;
            }
        }
        ring.setSample (0, pos, in0);
        ring.setSample (1, pos, in1);
        const int size = ring.getNumSamples();
        if (++pos >= size)
            pos = 0;
        held = juce::jmin (held + 1, size);
    }

    // The sample that came in `ago` samples before `now`, read before `now` is stored.
    float tap (int ch, int ago, float now) const noexcept
    {
        if (ago == 0)
            return now;
        const int at = pos - ago;
        return ring.getSample (ch, at < 0 ? at + ring.getNumSamples() : at);
    }

    // Makes room for a delay of `samples`, and keeps what the line holds.
    void grow (int samples)
    {
        const int old = ring.getNumSamples();
        if (samples <= old)
            return;
        juce::AudioBuffer<float> larger (2, samples);
        larger.clear();
        for (int ch = 0; ch < juce::jmin (2, ring.getNumChannels()); ++ch)
            for (int i = 0; i < old; ++i)   // the oldest first, so the newest is the one before position 0
                larger.setSample (ch, samples - old + i, ring.getSample (ch, (pos + i) % old));
        ring = std::move (larger);
        pos = 0;
    }

    juce::AudioBuffer<float> ring;   // 2 x the longest delay so far: made by setDelay, never resized on the audio thread
    int wanted = 0;                  // the delay that was asked for
    int from = 0, to = 0;            // the delay that is heard, and the one it crosses over to (the same: no crossover)
    int faded = 0;                   // how far the crossover is, in samples (0: it waits, or there is none)
    int pos = 0;
    int held = 0;                    // how many samples in a row the line has stored
    bool played = false;
};
