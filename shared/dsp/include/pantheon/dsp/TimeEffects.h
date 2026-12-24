// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

// What a delay and a reverb both need: a delay line read between samples, the ducker that keeps the wet sound out of the way of the dry one,
// and the law of a MIX and a WIDTH knob, so the two plugins mean the same by them. Plain C++, no JUCE; nothing here allocates outside prepare().
namespace pdsp
{
// A ring that is written once per sample and read `delay` samples back, whole or in between (4-point Hermite). At a whole number the sample comes out bit-exact.
class DelayTape
{
public:
    // Allocates: not for the audio thread.
    void prepare (int maxDelaySamples)
    {
        int n = 8;
        while (n < maxDelaySamples + 4)
            n *= 2;
        ring.assign ((size_t) n, 0.0f);
        mask = n - 1;
        pos = 0;
    }
    void reset() noexcept { std::fill (ring.begin(), ring.end(), 0.0f); }
    int maxDelay() const noexcept { return mask - 3; }

    void write (float x) noexcept
    {
        pos = (pos + 1) & mask;
        ring[(size_t) pos] = x;
    }
    // The sample written `delay` writes ago (0 = the last one). Between 1 and maxDelay() for a fractional delay.
    float at (int delay) const noexcept { return ring[(size_t) ((pos - delay) & mask)]; }
    float read (double delay) const noexcept
    {
        const double d = std::clamp (delay, 1.0, (double) maxDelay());
        const int whole = (int) d;
        const float f = (float) (d - whole);
        const float x0 = at (whole);
        if (f == 0.0f)
            return x0;
        const float xm = at (whole - 1), x1 = at (whole + 1), x2 = at (whole + 2);
        const float c = 0.5f * (x1 - xm), v = x0 - x1, w = c + v, a = w + v + 0.5f * (x2 - x0), b = w + a;
        return ((a * f - b) * f + c) * f + x0;
    }

private:
    std::vector<float> ring { std::vector<float> (8, 0.0f) };
    int mask = 7, pos = 0;
};

// Turns the wet sound down while the dry one plays, and lets it back up in the gaps. `depthDb` is the most it takes off: nothing at kFloorDb of dry level,
// all of it from kFullDb up, in between in proportion. 5 ms down, 250 ms up.
class WetDucker
{
public:
    static constexpr double kFloorDb = -50.0, kFullDb = -25.0;

    void prepare (double sampleRate) noexcept
    {
        attack = 1.0 - std::exp (-1.0 / (0.005 * sampleRate));
        release = 1.0 - std::exp (-1.0 / (0.25 * sampleRate));
        fall = std::exp (-1.0 / (0.02 * sampleRate)); // holds the peak over a period of a low note, so the gain does not follow the waveform
        reset();
    }
    void reset() noexcept { peak = 0.0; shapeNow = 0.0; }

    // The gain for this sample; `dry` is the louder channel's absolute value. Exactly 1 at depth 0.
    double next (double dry, double depthDb) noexcept
    {
        peak = std::max (dry, peak * fall);
        const double db = 20.0 * std::log10 (std::max (peak, 1.0e-9));
        const double target = std::clamp ((db - kFloorDb) / (kFullDb - kFloorDb), 0.0, 1.0);
        shapeNow += (target > shapeNow ? attack : release) * (target - shapeNow);
        return depthDb <= 0.0 ? 1.0 : std::pow (10.0, -depthDb * shapeNow / 20.0);
    }

private:
    double attack = 1.0, release = 1.0, fall = 0.0, peak = 0.0, shapeNow = 0.0;
};

// MIX for an effect that is added to a sound: the dry sound stays whole up to the middle and only then leaves, so turning an echo up does not turn the track down.
// 0: dry only. 0.5: both whole. 1: wet only (the setting for a send).
struct MixGains { double dry = 1.0, wet = 0.0; };
inline MixGains mixGains (double mix) noexcept
{
    const double m = std::clamp (mix, 0.0, 1.0);
    return { std::min (1.0, 2.0 * (1.0 - m)), std::min (1.0, 2.0 * m) };
}

// WIDTH on a stereo pair: 0 mono, 1 as it is, 2 the side twice.
inline void applyWidth (double& l, double& r, double width) noexcept
{
    const double mid = 0.5 * (l + r), side = 0.5 * (l - r) * width;
    l = mid + side;
    r = mid - side;
}
} // namespace pdsp
