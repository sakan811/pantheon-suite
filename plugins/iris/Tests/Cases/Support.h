// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the DSP tests share: running an engine over a signal, setting a band, measuring a gain, comparing two outputs.

#pragma once

#include "Check.h"
#include "DSP/Engine.h"
#include "DSP/Masking.h"
#include "DSP/Peers.h"
#include "DSP/ReferenceMatch.h"
#include "DSP/ResonanceFinder.h"
#include "TestSignals.h"

#include <limits>
#include <chrono>
#include <functional>

using namespace iris;
using namespace test;

struct Stereo
{
    std::vector<float> l, r;
};

// Runs a fresh or existing engine over a signal in blocks of `block` samples.
inline Stereo run (Engine& e, const EngineParams& p, const std::vector<float>& inL, const std::vector<float>& inR, int block = 512)
{
    Stereo out { inL, inR };
    const int total = (int) inL.size();
    juce::AudioBuffer<float> buffer (2, block);
    for (int start = 0; start < total; start += block)
    {
        const int n = std::min (block, total - start);
        buffer.setSize (2, n, false, false, true);
        for (int i = 0; i < n; ++i)
        {
            buffer.setSample (0, i, inL[(size_t) (start + i)]);
            buffer.setSample (1, i, inR[(size_t) (start + i)]);
        }
        e.process (buffer, p);
        for (int i = 0; i < n; ++i)
        {
            out.l[(size_t) (start + i)] = buffer.getSample (0, i);
            out.r[(size_t) (start + i)] = buffer.getSample (1, i);
        }
    }
    return out;
}

inline Stereo runMono (Engine& e, const EngineParams& p, const std::vector<float>& in, int block = 512)
{
    Stereo out { in, in };
    juce::AudioBuffer<float> buffer (1, block);
    for (int start = 0; start < (int) in.size(); start += block)
    {
        const int n = std::min (block, (int) in.size() - start);
        buffer.setSize (1, n, false, false, true);
        for (int i = 0; i < n; ++i)
            buffer.setSample (0, i, in[(size_t) (start + i)]);
        e.process (buffer, p);
        for (int i = 0; i < n; ++i)
            out.l[(size_t) (start + i)] = buffer.getSample (0, i);
    }
    return out;
}

inline Stereo runBoth (const EngineParams& p, const std::vector<float>& inL, const std::vector<float>& inR, int block = 512)
{
    Engine e;
    e.prepare (fs, block, p.phase);
    return run (e, p, inL, inR, block);
}

inline Stereo runSame (const EngineParams& p, const std::vector<float>& in)
{
    return runBoth (p, in, in);
}

inline void setBand (EngineParams& p, int i, BandType type, double freq, double gainDb = 0.0, double q = 1.0, Placement place = Placement::stereo, int slope = 1)
{
    auto& b = p.bands[(size_t) i];
    b.on = true;
    b.type = type;
    b.freq = freq;
    b.gainDb = gainDb;
    b.q = q;
    b.place = place;
    b.slope = slope;
}

constexpr int oneSecond = 48000;

// Steady-state gain of a band arrangement for a sine at `freq`, in dB (measured over the last second).
inline double gainAt (const EngineParams& p, double freq, double amp = 0.1)
{
    const int n = oneSecond + 12000;
    const auto in = sine (freq, amp, n);
    const auto out = runSame (p, in);
    return toDb (amplitudeAt (out.l, freq, 12000, oneSecond) / amplitudeAt (in, freq, 12000, oneSecond));
}

inline bool identical (const Stereo& a, const Stereo& b)
{
    return a.l == b.l && a.r == b.r;
}

inline bool allFinite (const Stereo& s, double limit = 1000.0)
{
    for (const auto* ch : { &s.l, &s.r })
        for (float v : *ch)
            if (! std::isfinite (v) || std::fabs (v) > limit)
                return false;
    return true;
}
