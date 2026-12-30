// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <pantheon/dsp/BandGrid.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace pdsp
{
// The tonal balances the suite compares a master with: per band of BandGrid a median and a +/- tolerance, in dB, the median's mean over the
// grid's anchor range at 0. Plain C++. One table, so that two modules judge the same sound against the same curve.
struct TonalTarget
{
    std::string name;
    std::array<float, BandGrid::kNum> medianDb {};
    std::array<float, BandGrid::kNum> halfWidthDb {};
};

using TonalAnchors = std::vector<std::pair<float, float>>; // (Hz, dB), ascending Hz, at least one

// Shifts a dB curve so that its mean over the grid's anchor range is 0.
inline void normaliseAnchor (std::array<float, BandGrid::kNum>& db)
{
    double sum = 0.0;
    int n = 0;
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::inAnchor (i))
        {
            sum += db[static_cast<size_t> (i)];
            ++n;
        }
    const float mean = static_cast<float> (sum / n);
    for (auto& v : db)
        v -= mean;
}

// The level at `hz`: straight lines between the anchors over log frequency, held beyond the ends.
inline float interpolateAnchors (const TonalAnchors& a, double hz)
{
    if (hz <= a.front().first)
        return a.front().second;
    for (size_t i = 1; i < a.size(); ++i)
        if (hz < a[i].first)
        {
            const double t = std::log (hz / a[i - 1].first) / std::log (static_cast<double> (a[i].first) / a[i - 1].first);
            return static_cast<float> (a[i - 1].second + t * (a[i].second - a[i - 1].second));
        }
    return a.back().second;
}

inline TonalTarget tonalTarget (std::string name, const TonalAnchors& median, const TonalAnchors& width)
{
    TonalTarget t;
    t.name = std::move (name);
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        const double f = BandGrid::centreHz (i);
        t.medianDb[static_cast<size_t> (i)] = interpolateAnchors (median, f);
        t.halfWidthDb[static_cast<size_t> (i)] = interpolateAnchors (width, f);
    }
    normaliseAnchor (t.medianDb);
    return t;
}

// Hand-authored approximations of typical mastered material (constant-Q band energy, so pink noise reads flat): starting points, not measured
// percentiles of a dataset.
inline std::vector<TonalTarget> makeTonalTargets()
{
    const TonalAnchors defaultWidth = { { 20, 4.0f },  { 30, 4.0f },  { 45, 3.5f },  { 60, 3.0f },  { 90, 2.5f },
                                        { 200, 2.0f }, { 500, 1.6f }, { 1000, 1.5f }, { 3000, 1.8f }, { 5000, 2.2f },
                                        { 8000, 2.8f }, { 12000, 3.5f }, { 16000, 4.5f }, { 20000, 6.0f } };
    std::vector<TonalTarget> v;
    v.push_back (tonalTarget ("Flat (pink)", { { 20, 0 }, { 20000, 0 } }, { { 20, 3 }, { 20000, 3 } }));
    v.push_back (tonalTarget ("Modern Pop / Streaming",
                              { { 20, -14 }, { 30, -7 }, { 45, -1.5f }, { 60, 1.5f }, { 90, 2.5f }, { 130, 2 }, { 200, 1 },
                                { 300, 0.3f }, { 500, 0 }, { 800, -0.5f }, { 1200, -1.2f }, { 2000, -2.2f }, { 3000, -3 },
                                { 5000, -4 }, { 8000, -5.5f }, { 12000, -8.5f }, { 16000, -12 }, { 20000, -20 } },
                              defaultWidth));
    v.push_back (tonalTarget ("Hip-Hop / Trap",
                              { { 20, -10 }, { 30, -2 }, { 45, 3.5f }, { 60, 5.5f }, { 90, 4 }, { 130, 2.5f }, { 200, 1 },
                                { 300, 0 }, { 500, -0.5f }, { 800, -1.2f }, { 1200, -1.8f }, { 2000, -2.5f }, { 3000, -3.2f },
                                { 5000, -4.2f }, { 8000, -5.5f }, { 12000, -8 }, { 16000, -11.5f }, { 20000, -19 } },
                              defaultWidth));
    v.push_back (tonalTarget ("EDM / Club",
                              { { 20, -12 }, { 30, -4 }, { 45, 2.5f }, { 60, 4.5f }, { 90, 3.5f }, { 130, 2 }, { 200, 0.8f },
                                { 300, -0.2f }, { 500, -0.8f }, { 800, -1 }, { 1200, -1 }, { 2000, -1.5f }, { 3000, -2 },
                                { 5000, -2.5f }, { 8000, -3.5f }, { 12000, -5.5f }, { 16000, -9 }, { 20000, -18 } },
                              defaultWidth));
    v.push_back (tonalTarget ("Rock",
                              { { 20, -16 }, { 30, -9 }, { 45, -3 }, { 60, 0 }, { 90, 1.5f }, { 130, 2 }, { 200, 1.5f },
                                { 300, 1 }, { 500, 0.3f }, { 800, 0 }, { 1200, -0.3f }, { 2000, -0.8f }, { 3000, -1.5f },
                                { 5000, -3 }, { 8000, -4.5f }, { 12000, -7.5f }, { 16000, -11.5f }, { 20000, -20 } },
                              defaultWidth));
    v.push_back (tonalTarget ("Acoustic / Jazz",
                              { { 20, -20 }, { 30, -14 }, { 45, -7 }, { 60, -3.5f }, { 90, -0.5f }, { 130, 1 }, { 200, 1.5f },
                                { 300, 1.2f }, { 500, 0.5f }, { 800, 0 }, { 1200, -0.8f }, { 2000, -1.8f }, { 3000, -2.8f },
                                { 5000, -4.5f }, { 8000, -6.5f }, { 12000, -9.5f }, { 16000, -14 }, { 20000, -22 } },
                              defaultWidth));
    v.push_back (tonalTarget ("Orchestral",
                              { { 20, -18 }, { 30, -11 }, { 45, -5 }, { 60, -2 }, { 90, 0.5f }, { 130, 1.5f }, { 200, 1.5f },
                                { 300, 1 }, { 500, 0.2f }, { 800, -0.5f }, { 1200, -1.5f }, { 2000, -2.8f }, { 3000, -3.8f },
                                { 5000, -5.5f }, { 8000, -8 }, { 12000, -12 }, { 16000, -17 }, { 20000, -26 } },
                              defaultWidth));
    return v;
}

// Their order and their number are permanent: a session may be saved with the index of one, or with one counted from the end of the list.
inline const std::vector<TonalTarget>& tonalTargets()
{
    static const std::vector<TonalTarget> list = makeTonalTargets();
    return list;
}
} // namespace pdsp
