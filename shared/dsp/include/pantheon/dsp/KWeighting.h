// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Biquad.h"

// The K-weighting of ITU-R BS.1770, the filter in front of every loudness reading of the suite: a +4 dB shelf over about 1.7 kHz, then a high-pass at 38 Hz.
// Plain C++, one channel, nothing allocated.
namespace pdsp
{
struct KWeighting
{
    Biquad shelf, highpass;

    // The analog prototypes through the bilinear transform, which give the standard's table at 48 kHz and its response within 0.01 dB from 44.1 kHz to 192 kHz.
    // Lower rates bend the shelf: the standard's 997 Hz tone reads 0.02 LU low at 22.05 kHz and 0.2 LU low at 8 kHz.
    void prepare (double sampleRate) noexcept
    {
        const double fs = std::fmax (4000.0, sampleRate); // under 3.4 kHz the shelf would lie over half the rate; also what a NaN becomes
        {
            const double q = 0.7071752369554196, k = std::tan (M_PI * 1681.974450955533 / fs);
            const double vh = std::pow (10.0, 3.999843853973347 / 20.0), vb = std::pow (vh, 0.4996667741545416);
            shelf.set (vh + vb * k / q + k * k, 2.0 * (k * k - vh), vh - vb * k / q + k * k, 1.0 + k / q + k * k, 2.0 * (k * k - 1.0), 1.0 - k / q + k * k);
        }
        {
            // The table's numerator is 1, -2, 1, not divided by a0, and the standard's offset of -0.691 counts on it: divided, all readings are 0.043 LU low.
            // At another rate the response has to be the one at 48 kHz, so the gain is that of 48 kHz, not again a plain 1, -2, 1.
            const double gain = highpassA0 (48000.0), q = kHighpassQ, k = std::tan (M_PI * kHighpassHz / fs);
            highpass.set (gain, -2.0 * gain, gain, highpassA0 (fs), 2.0 * (k * k - 1.0), 1.0 - k / q + k * k);
        }
        reset();
    }

    void reset() noexcept
    {
        shelf.reset();
        highpass.reset();
    }

    inline double process (double x) noexcept { return highpass.process (shelf.process (x)); }

private:
    static constexpr double kHighpassHz = 38.13547087602444, kHighpassQ = 0.5003270373238773;

    static double highpassA0 (double fs) noexcept
    {
        const double k = std::tan (M_PI * kHighpassHz / fs);
        return 1.0 + k / kHighpassQ + k * k;
    }
};
} // namespace pdsp
