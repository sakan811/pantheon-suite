// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the DSP tests share: making bands, running an engine or a fill over a signal, and measuring what comes out.

#pragma once

#include "Check.h"
#include "DSP/Engine.h"
#include <pantheon/dsp/SpectrumAnalyzer.h>
#include "TestSignals.h"
#include <chrono>
#include <limits>
#include <random>

using namespace hep;
using namespace test;

inline double db (double lin) { return 20.0 * std::log10 (std::max (lin, 1.0e-12)); }

// Hann-windowed single-frequency DFT; returns the amplitude of a stationary sinusoid.
inline double amplitudeAt (const std::vector<float>& x, int start, int len, double f)
{
    double re = 0, im = 0, wsum = 0;
    for (int i = 0; i < len; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * M_PI * i / (len - 1));
        const double ph = 2.0 * M_PI * f * (start + i) / fs;
        re += w * x[(size_t) (start + i)] * std::cos (ph);
        im -= w * x[(size_t) (start + i)] * std::sin (ph);
        wsum += w;
    }
    return 2.0 * std::sqrt (re * re + im * im) / wsum;
}

// Amplitude over the second half of a one-second signal, where every filter has settled.
inline double settledAmplitude (const std::vector<float>& x, double f) { return amplitudeAt (x, 24000, 16000, f); }

inline BandParams saturateBand (double lo, double hi, double drive)
{
    BandParams b;
    b.on = true;
    b.mode = BandMode::saturate;
    b.lo = lo;
    b.hi = hi;
    b.drive = drive;
    return b;
}

inline BandParams fillBand (const FundamentalEngine::Params& fill)
{
    BandParams b;
    b.on = true;
    b.mode = BandMode::fill;
    b.lo = fill.lo;
    b.hi = fill.hi;
    b.fill = fill;
    return b;
}

// One full-range saturate band at 0 dB drive: the plugin's "nothing to hear" baseline.
inline EngineParams cleanParams()
{
    EngineParams e;
    e.bands[0] = saturateBand (20.0, 20000.0, 1.0);
    e.osMode = 2;
    return e;
}

struct Stereo { std::vector<float> l, r; };

// An engine plus its parameters, fed in `block`-sized pieces.
struct Rig
{
    Engine eng;
    EngineParams p = cleanParams();

    explicit Rig (int os = 2) { eng.prepare (fs, 512); p.osMode = os; }

    Stereo run (const std::vector<float>& left, const std::vector<float>* rightIn = nullptr, int block = 480)
    {
        const auto& right = rightIn ? *rightIn : left;
        Stereo out { std::vector<float> (left.size()), std::vector<float> (left.size()) };
        juce::AudioBuffer<float> buf (2, block);

        for (size_t pos = 0; pos < left.size(); pos += (size_t) block)
        {
            const int n = (int) std::min ((size_t) block, left.size() - pos);
            std::copy_n (left.begin() + (long) pos, n, buf.getWritePointer (0));
            std::copy_n (right.begin() + (long) pos, n, buf.getWritePointer (1));
            juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), 2, n);
            eng.process (view, p);
            std::copy_n (buf.getReadPointer (0), n, out.l.begin() + (long) pos);
            std::copy_n (buf.getReadPointer (1), n, out.r.begin() + (long) pos);
        }
        return out;
    }

    std::vector<float> runMono (const std::vector<float>& in, int block = 480) { return run (in, nullptr, block).l; }
};

inline std::vector<float> noise (int n, unsigned seed, float amp = 0.3f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> u (-amp, amp);
    std::vector<float> x ((size_t) n);
    for (auto& v : x) v = u (rng);
    return x;
}

inline FundamentalEngine::Params extendParams()
{
    FundamentalEngine::Params p;
    p.extGain = 1.0;
    const double weightsDb[4] = { -6.0, -9.0, -15.0, -22.0 };
    for (int i = 0; i < 4; ++i)
        p.harmonic[i] = std::pow (10.0, weightsDb[i] / 20.0);
    return p;
}

inline std::vector<float> runFund (const std::vector<float>& in, const FundamentalEngine::Params& p)
{
    FundamentalEngine fe;
    fe.prepare (fs);
    std::vector<float> out (in.size());
    for (size_t pos = 0; pos < in.size(); pos += 480)
    {
        const int n = (int) std::min<size_t> (480, in.size() - pos);
        const float* inp[1] = { in.data() + pos };
        float* outp[1] = { out.data() + pos };
        fe.process (inp, outp, 1, n, p);
    }
    return out;
}

// Magnitude of the engine's 4th-order Butterworth bass-range filter at f.
inline double rangeGain (double f, const FundamentalEngine::Params& p)
{
    const double hi = effectiveRange (BandMode::fill, p.lo, p.hi).hi;
    return 1.0 / std::sqrt (1.0 + std::pow (p.lo / f, 8.0)) / std::sqrt (1.0 + std::pow (f / hi, 8.0));
}

// Energy of x over [start, start + len) that is not on a multiple of f0 (up to the 5th), in dB re everything in the window. len must hold
// whole periods of f0, or the fitted sines are not orthogonal and the window leaks into its own residual.
inline double offHarmonicDb (const std::vector<float>& x, int start, int len, double f0)
{
    std::vector<double> rest (x.begin() + start, x.begin() + start + len);
    double total = 0.0;
    for (double v : rest) total += v * v;
    for (int k = 1; k <= 5; ++k)
    {
        double c = 0, s = 0;
        for (int i = 0; i < len; ++i)
        {
            const double ph = 2.0 * M_PI * k * f0 * (start + i) / fs;
            c += rest[(size_t) i] * std::cos (ph);
            s += rest[(size_t) i] * std::sin (ph);
        }
        c *= 2.0 / len;
        s *= 2.0 / len;
        for (int i = 0; i < len; ++i)
            rest[(size_t) i] -= c * std::cos (2.0 * M_PI * k * f0 * (start + i) / fs) + s * std::sin (2.0 * M_PI * k * f0 * (start + i) / fs);
    }
    double left = 0.0;
    for (double v : rest) left += v * v;
    return 10.0 * std::log10 (std::max (left, 1.0e-30) / std::max (total, 1.0e-30));
}

// A window of whole periods of f0 that starts at `startSec`.
inline int wholePeriods (double f0, double seconds) { return (int) std::floor (f0 * seconds) / f0 * fs; }

// Energy at the frequencies that are not multiples of either tone, in dB re the energy at those that are, over a window of whole 10 Hz periods.
inline double intermodDb (const std::vector<float>& x, int start, double f1, double f2)
{
    constexpr int len = 48000;
    double wanted = 0.0, other = 0.0;
    for (int k = 1; k <= 60; ++k)
    {
        const double f = 10.0 * k;
        double c = 0, s = 0;
        for (int i = 0; i < len; ++i)
        {
            c += x[(size_t) (start + i)] * std::cos (2.0 * M_PI * f * (start + i) / fs);
            s += x[(size_t) (start + i)] * std::sin (2.0 * M_PI * f * (start + i) / fs);
        }
        const double e = (c * c + s * s) * 4.0 / ((double) len * len);
        const bool onTone = std::fabs (std::remainder (f, f1)) < 1.0e-6 || std::fabs (std::remainder (f, f2)) < 1.0e-6;
        (onTone ? wanted : other) += e;
    }
    return 10.0 * std::log10 (std::max (other, 1.0e-30) / std::max (wanted, 1.0e-30));
}

inline double rmsOf (const std::vector<float>& x, int from, int to)
{
    double s = 0;
    for (int i = from; i < to; ++i) s += (double) x[(size_t) i] * x[(size_t) i];
    return std::sqrt (s / (to - from));
}

inline std::vector<float> runFundAt (const std::vector<float>& in, const FundamentalEngine::Params& p, double rate)
{
    FundamentalEngine fe;
    fe.prepare (rate);
    std::vector<float> out (in.size());
    for (size_t pos = 0; pos < in.size(); pos += 480)
    {
        const int n = (int) std::min<size_t> (480, in.size() - pos);
        const float* inp[1] = { in.data() + pos };
        float* outp[1] = { out.data() + pos };
        fe.process (inp, outp, 1, n, p);
    }
    return out;
}
