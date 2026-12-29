// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Takes the click out of a place where the output jumps: the loop's wrap and the end of the audio. The step between the two sides is added to
// what follows and fades out over kFrames, so the output goes on from where it was. It is not a fade in: a sound that rises from silence on the
// loop's first sample is left as it is, and so is a loop whose sides meet. (One cut to begin at full level is a jump, and is smoothed.)
// Audio thread: no allocation, no lock.
namespace olympus
{
class JoinSmoother
{
public:
    static constexpr int kFrames = 128;
    static constexpr int kChannels = 8;
    static constexpr float kStep = 0.001f;   // a smaller step (-60 dB) is not heard, so nothing is added
    static constexpr float kOwn = 1.2f;      // nor for a step no larger than this times the largest the sound itself took just before

    // The output jumps at this frame of the coming block, or of a later one (a latency after the wrap). A loop shorter than its latency has several
    // on the way; past the array's size they are not smoothed.
    void expect (int framesFromBlockStart) noexcept
    {
        if (count < (int) due.size())
            due[(size_t) count++] = now + framesFromBlockStart;
    }

    // What was expected from this frame of the coming block on does not come (the transport stopped or moved, with a ramp of its own); a step already
    // fading goes on.
    void forgetFrom (int framesFromBlockStart) noexcept
    {
        const auto from = now + framesFromBlockStart;
        count = (int) (std::remove_if (due.begin(), due.begin() + count, [from] (int64_t d) { return d >= from; }) - due.begin());
    }
    void reset() noexcept { count = 0; left = 0; }

    // One output block. A null channel is passed over.
    void process (float* const* channels, int numChannels, int offset, int n) noexcept
    {
        numChannels = std::min (numChannels, kChannels);
        int at = 0;
        while (at < n)
        {
            if (take (now + at))
                start (channels, numChannels, offset + at);
            int end = n;
            for (int i = 0; i < count; ++i)
                end = std::min (end, (int) std::min ((int64_t) n, due[(size_t) i] - now));
            const int fading = std::min (left, end - at);
            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto& s = side[(size_t) ch];
                if (channels[ch] == nullptr) continue;
                float* d = channels[ch] + offset + at;
                for (int i = 0; i < fading; ++i)
                    d[i] += s.step * (float) (left - i) / (float) kFrames;
                const int m = end - at;
                for (int i = 0; i < m; ++i)
                    s.moved (d[i] - (i > 0 ? d[i - 1] : s.last));
                s.before = m > 1 ? d[m - 2] : s.last;
                s.last = d[m - 1];
            }
            left -= fading;
            at = end;
        }
        now += n;
    }

private:
    struct Side
    {
        float last = 0.0f, before = 0.0f, step = 0.0f;
        // the largest step of the last kFrames to 2 x kFrames samples: the window that fills and the one before it
        float filling = 0.0f, full = 0.0f;
        int filled = 0;
        void moved (float by) noexcept
        {
            filling = std::max (filling, std::abs (by));
            if (++filled < kFrames) return;
            full = filling;
            filling = 0.0f;
            filled = 0;
        }
        float largest() const noexcept { return std::max (filling, full); }
    };

    // Removes the jumps due at `frame` (and any that is past); true when there was one.
    bool take (int64_t frame) noexcept
    {
        const auto end = std::remove_if (due.begin(), due.begin() + count, [frame] (int64_t d) { return d <= frame; });
        const int kept = (int) (end - due.begin());
        const bool found = kept < count;
        count = kept;
        return found;
    }

    void start (float* const* channels, int numChannels, int at) noexcept
    {
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto& s = side[(size_t) ch];
            s.step = 0.0f;
            if (channels[ch] == nullptr) continue;
            // the smaller of the steps from the last sample and from where its slope was going: a slow wave that runs on has none. A bright one may turn
            // between two samples, so its step is held against those it took before.
            const float a = s.last - channels[ch][at], b = a + s.last - s.before;
            const float step = a * b <= 0.0f ? 0.0f : (std::abs (a) < std::abs (b) ? a : b);
            if (std::isfinite (step) && std::abs (step) > kStep && std::abs (a) > kOwn * s.largest()) s.step = step;
        }
        left = kFrames;
    }

    std::array<Side, kChannels> side {};
    std::array<int64_t, 32> due {};
    int count = 0, left = 0;
    int64_t now = 0;
};
}
