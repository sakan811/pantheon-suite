// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "BandGrid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace pdsp
{
// Turns the power spectrum of an FFT into the energy of each band of BandGrid, so that Themis and Olympus read the bands of one spectrum alike.
// Plain C++. How the frames are averaged is TonalAverage.h; the window and the judgement are each module's.
//
// The lowest bands are narrower than a bin or span two or three: the whole bins that happen to fall inside one say more about where the bins lie
// than about the sound. A band is therefore the mean power of its bins times its true width, and one that holds no bin is read between two.
class BandPower
{
public:
    // What measure() gives a band that the sample rate cannot carry: a power no sound reaches, and not 0, so that it has a logarithm.
    static constexpr double kNotCarried = 1.0e-20;

    // The FFT's length, as a power of two. It grows with the rate, so that the bins stay about 3 Hz wide and the low bands as well resolved as at 48 kHz.
    static int fftOrder (double sampleRate) noexcept
    {
        int order = 14; // 16384 -> ~2.9 Hz bins at 48 kHz
        if (sampleRate > 50000.0)
            order = 15;
        if (sampleRate > 100000.0)
            order = 16;
        return order;
    }

    void prepare (double sampleRate, int fftSize) noexcept
    {
        half = fftSize / 2;
        const double binHz = sampleRate / fftSize;
        const double nyquist = sampleRate * 0.5;
        for (int b = 0; b < BandGrid::kNum; ++b)
        {
            Band m;
            const double lo = BandGrid::lowEdgeHz (b), hi = BandGrid::highEdgeHz (b), c = BandGrid::centreHz (b);
            m.carried = lo < nyquist * 0.98;
            m.firstBin = static_cast<int> (std::ceil (lo / binHz));
            m.lastBin = std::min (static_cast<int> (std::ceil (hi / binHz)) - 1, half);
            m.binsWide = static_cast<float> ((hi - lo) / binHz);
            if (m.lastBin < m.firstBin)
            {
                const double pos = c / binHz;
                m.interpLo = static_cast<int> (std::floor (pos));
                m.interpFrac = static_cast<float> (pos - m.interpLo);
            }
            bands[static_cast<size_t> (b)] = m;
        }
    }

    // Whether the sample rate reaches the band; one that it does not reach has no level.
    bool carries (size_t band) const noexcept { return bands[band].carried; }

    // `power` holds the bins 0 to fftSize / 2 (a cross-spectrum may be given too: nothing here needs it to be positive). Returns the sum over the
    // bands that the sample rate carries. Allocates nothing.
    double measure (const std::vector<float>& power, std::array<double, BandGrid::kNum>& out) const noexcept
    {
        double total = 0.0;
        for (int b = 0; b < BandGrid::kNum; ++b)
        {
            const auto& m = bands[static_cast<size_t> (b)];
            double v = 0.0;
            if (! m.carried)
                v = kNotCarried;
            else if (m.lastBin >= m.firstBin)
            {
                double sum = 0.0;
                for (int k = m.firstBin; k <= m.lastBin; ++k)
                    sum += power[static_cast<size_t> (k)];
                v = sum / (m.lastBin - m.firstBin + 1) * m.binsWide;
            }
            else
            {
                const double p0 = power[static_cast<size_t> (m.interpLo)];
                const double p1 = power[static_cast<size_t> (std::min (m.interpLo + 1, half))];
                v = (p0 + (p1 - p0) * static_cast<double> (m.interpFrac)) * static_cast<double> (m.binsWide);
            }
            out[static_cast<size_t> (b)] = v;
            if (m.carried)
                total += v;
        }
        return total;
    }

private:
    struct Band
    {
        int firstBin = 0, lastBin = -1; // inclusive range of FFT bins inside the band
        int interpLo = 0;               // for a band that holds no bin: the bin below its centre
        float interpFrac = 0.0f;
        float binsWide = 0.0f;          // true band width in bins (not the number of whole bins it happens to contain)
        bool carried = false;
    };

    int half = 0;
    std::array<Band, BandGrid::kNum> bands {};
};
} // namespace pdsp
