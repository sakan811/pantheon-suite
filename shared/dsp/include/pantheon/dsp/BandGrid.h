// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <cmath>

namespace pdsp
{
// The grid on which the suite compares the long-term tonal balance of two sounds, or of a sound and a target: 1/6-octave bands from 20 Hz upward
// (61 bands, 20 Hz to about 20.5 kHz). Plain C++. What a module measures on it, and how it judges that, is its own.
struct BandGrid
{
    static constexpr int kPerOctave = 6;
    static constexpr int kNum = 61;
    static constexpr double kF0 = 20.0;

    // The level of a curve is its mean over this range: with that taken out, 0 dB, two curves are compared by their shape.
    static constexpr double kAnchorLoHz = 200.0;
    static constexpr double kAnchorHiHz = 5000.0;

    static double centreHz (int i) noexcept { return kF0 * std::pow (2.0, static_cast<double> (i) / kPerOctave); }
    static double lowEdgeHz (int i) noexcept { return centreHz (i) * std::pow (2.0, -0.5 / kPerOctave); }
    static double highEdgeHz (int i) noexcept { return centreHz (i) * std::pow (2.0, 0.5 / kPerOctave); }
    static bool inAnchor (int i) noexcept { return centreHz (i) >= kAnchorLoHz && centreHz (i) <= kAnchorHiHz; }
};
} // namespace pdsp
