// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// How the frames of a song become one long-term tonal balance: which frames count (TonalGate) and what each adds (TonalAverage), so that every
// module gives one song one curve. Plain C++; allocates nothing and takes no lock. The window, the hop and what is made of the curve stay each module's.
#include "BandPower.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace pdsp
{
// Weight for the `count`-th value (1-based) of a running average: a plain cumulative mean until the weight `smoothing` of an exponential average
// is larger, so a fresh average is not dominated by its zero start value. A smoothing of 0 keeps the mean over everything.
inline double runningMeanWeight (double smoothing, int count) { return std::max (smoothing, 1.0 / static_cast<double> (count)); }

// Which frames count. Powers are mean squares of both channels, (L^2 + R^2) / 2, so that a sound without a mid is gated like any other.
class TonalGate
{
public:
    static constexpr double kSilenceDb = -90.0; // a frame below this (dBFS) is digital silence or dither
    static constexpr double kFarBelowDb = -35.0;

    static bool isSilent (double meanPower) noexcept { return 10.0 * std::log10 (meanPower + 1.0e-20) < kSilenceDb; }

    // So far below the reference that it is not the sound: a fade's tail, a gap, a noise floor. Relative, or a gain could change what counts.
    static bool isFarBelow (double power, double reference) noexcept { return power < reference * std::pow (10.0, kFarBelowDb / 10.0); }

    // Whether a frame has a mid to read. What the rounding of a 16-bit file leaves between two opposite channels is not one.
    static bool hasMid (double midPower, double meanPower) noexcept { return ! isFarBelow (midPower, meanPower); }

    // Asked once for every frame that is not silent, in the order of the song. A frame is judged by the running mean from before it, and feeds that
    // mean whether it counts or not, so that the gate follows the song down as well as up.
    bool accepts (double meanPower, double smoothing) noexcept
    {
        const bool counts = frames == 0 || ! isFarBelow (meanPower, reference);
        ++frames;
        reference += runningMeanWeight (smoothing, frames) * (meanPower - reference);
        return counts;
    }

    void reset() noexcept { *this = {}; }

private:
    int frames = 0;
    double reference = 0.0; // running mean power of the frames so far
};

// The running mean of the frames' shapes: each frame's bands are divided by its total first, so that a loud chorus does not outweigh a quiet verse.
class TonalAverage
{
public:
    // `energies` and `total` are what `bands` measured of the frame. One without any power adds nothing.
    void add (const BandPower& bands, const std::array<double, BandGrid::kNum>& energies, double total, double smoothing) noexcept
    {
        if (total < BandPower::kNotCarried)
            return;
        ++count;
        const double alpha = runningMeanWeight (smoothing, count);
        const double invTotal = 1.0 / total;
        for (size_t b = 0; b < mean.size(); ++b)
        {
            const double v = bands.carries (b) ? energies[b] * invTotal : BandPower::kNotCarried;
            mean[b] += alpha * (v - mean[b]);
        }
    }

    // Each band's share of a frame's power, averaged; zeros before the first frame.
    const std::array<double, BandGrid::kNum>& shares() const noexcept { return mean; }
    int frames() const noexcept { return count; }
    void reset() noexcept { *this = {}; }

private:
    std::array<double, BandGrid::kNum> mean {};
    int count = 0;
};
} // namespace pdsp
