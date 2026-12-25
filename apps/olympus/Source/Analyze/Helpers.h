// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The small calculations the analysis shares: band frequencies, target curves, the K-weighting filter, percentiles and slopes.
#include "Types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace olympus::analyze
{
namespace detail
{
inline double sanitize (float x) noexcept
{
    return std::isfinite (x) ? static_cast<double> (x) : 0.0;
}

inline double bandCentreHz (int index) noexcept
{
    return 20.0 * std::pow (2.0, static_cast<double> (index) / 6.0);
}

inline double interpolateAnchors (const AnchorPoint* pts, size_t count, double freqHz) noexcept
{
    if (count == 0)
        return 0.0;
    if (freqHz <= pts[0].freqHz)
        return pts[0].db;
    if (freqHz >= pts[count - 1].freqHz)
        return pts[count - 1].db;

    const double logF = std::log2 (freqHz);
    for (size_t i = 0; i + 1 < count; ++i)
    {
        if (freqHz <= pts[i + 1].freqHz)
        {
            const double log0 = std::log2 (pts[i].freqHz);
            const double log1 = std::log2 (pts[i + 1].freqHz);
            const double t = (logF - log0) / std::max (1e-12, log1 - log0);
            return pts[i].db + t * (pts[i + 1].db - pts[i].db);
        }
    }
    return pts[count - 1].db;
}

inline void normalizeMidBand (std::array<double, kNumSpectrumBands>& db) noexcept
{
    double sum = 0.0;
    int count = 0;
    for (int i = 0; i < kNumSpectrumBands; ++i)
    {
        const double f = bandCentreHz (i);
        if (f >= 200.0 && f <= 5000.0)
        {
            sum += db[static_cast<size_t> (i)];
            ++count;
        }
    }
    if (count > 0)
    {
        const double offset = sum / static_cast<double> (count);
        for (double& v : db)
            v -= offset;
    }
}

// ITU-R BS.1770-4 K-weighting two-stage biquad pre-filter via bilinear transform for any sample rate.
struct KWeightingFilter
{
    pdsp::Biquad stage1;
    pdsp::Biquad stage2;

    void prepare (double fs) noexcept
    {
        const double safeFs = std::max (8000.0, fs);

        // Stage 1: High-shelf (+4 dB around 1682 Hz)
        {
            const double f0 = 1681.974450955533;
            const double g = 3.999843853973347;
            const double q = 0.7071752369554196;
            const double k = std::tan (M_PI * f0 / safeFs);
            const double vh = std::pow (10.0, g / 20.0);
            const double vb = std::pow (vh, 0.4996667741545416);
            const double a0 = 1.0 + k / q + k * k;
            stage1.set (vh + vb * k / q + k * k,
                        2.0 * (k * k - vh),
                        vh - vb * k / q + k * k,
                        a0,
                        2.0 * (k * k - 1.0),
                        1.0 - k / q + k * k);
        }

        // Stage 2: 2nd-order RLB high-pass (~38 Hz)
        {
            const double f0 = 38.13547087602444;
            const double q = 0.5003270373238773;
            const double k = std::tan (M_PI * f0 / safeFs);
            const double a0 = 1.0 + k / q + k * k;
            stage2.set (1.0, -2.0, 1.0, a0, 2.0 * (k * k - 1.0), 1.0 - k / q + k * k);
        }

        reset();
    }

    void reset() noexcept
    {
        stage1.reset();
        stage2.reset();
    }

    inline double process (double x) noexcept
    {
        return stage2.process (stage1.process (x));
    }
};

inline double percentileSorted (const std::vector<double>& sorted, double p) noexcept
{
    if (sorted.empty())
        return 0.0;
    if (sorted.size() == 1)
        return sorted[0];

    const double idx = std::clamp (p, 0.0, 1.0) * static_cast<double> (sorted.size() - 1);
    const size_t lo = static_cast<size_t> (std::floor (idx));
    const size_t hi = std::min (lo + 1, sorted.size() - 1);
    const double frac = idx - static_cast<double> (lo);
    return sorted[lo] + frac * (sorted[hi] - sorted[lo]);
}

inline double computeSlopeDbPerOct (const std::array<double, kNumSpectrumBands>& db, double maxFreqHz) noexcept
{
    double sumX = 0.0, sumY = 0.0, sumXX = 0.0, sumXY = 0.0;
    int n = 0;
    for (int i = 0; i < kNumSpectrumBands; ++i)
    {
        const double f = bandCentreHz (i);
        if (f > maxFreqHz)
            break;
        const double x = std::log2 (f);
        const double y = db[static_cast<size_t> (i)];
        sumX += x;
        sumY += y;
        sumXX += x * x;
        sumXY += x * y;
        ++n;
    }
    if (n < 2)
        return 0.0;
    const double denom = static_cast<double> (n) * sumXX - sumX * sumX;
    if (std::abs (denom) < 1e-12)
        return 0.0;
    return (static_cast<double> (n) * sumXY - sumX * sumY) / denom;
}

inline juce::String formatDb (double db, bool withSign = true)
{
    const double rounded = std::round (db * 10.0) / 10.0;
    if (withSign && rounded > 0.0)
        return "+" + juce::String (rounded, 1);
    return juce::String (rounded, 1);
}
} // namespace detail
} // namespace olympus::analyze
