// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What every file in cases/ shares: the TEST, CHECK and CHECK_NEAR macros, the test signals and the helpers that more than one topic uses.
#pragma once

#include <themis/Audition.h>
#include <themis/DeliveryTargets.h>
#include <themis/Compressor.h>
#include <themis/Engine.h>
#include <themis/Biquad.h>
#include <themis/ClipMeter.h>
#include <themis/EqFit.h>
#include <themis/EqMove.h>
#include <themis/EventLog.h>
#include <themis/FrameHistory.h>
#include <themis/Fundamental.h>
#include <themis/HistoryChecks.h>
#include <themis/Limiter.h>
#include <themis/Listen.h>
#include <themis/BandCrestMeter.h>
#include <themis/LowCrestMeter.h>
#include <themis/Loudness.h>
#include <themis/LoudnessMonitor.h>
#include <themis/MasterAdvisor.h>
#include <themis/Harshness.h>
#include <themis/PhaseCancellation.h>
#include <themis/Resonance.h>
#include <themis/StereoScope.h>
#include <themis/StereoTools.h>
#include <themis/TargetCurve.h>
#include <themis/TonalAnalyzer.h>
#include <themis/Translation.h>

#include "../plugin/Source/UsageNotes.h"
#include "../plugin/Source/PlanCopy.h"

#include <ctime>
#include <functional>
#include <cstdio>
#include <random>

using namespace themis;

inline int g_failures = 0, g_checks = 0;
inline int g_registered = 0; // every TEST of every file, so main() can tell when a file is missing from its table

#define CHECK(cond)                                                                       \
    do                                                                                    \
    {                                                                                     \
        ++g_checks;                                                                       \
        if (!(cond))                                                                      \
        {                                                                                 \
            ++g_failures;                                                                 \
            std::printf ("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                                 \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                              \
    do                                                                                                     \
    {                                                                                                      \
        ++g_checks;                                                                                        \
        const double va = (a), vb = (b), vt = (tol);                                                       \
        if (!(std::abs (va - vb) <= vt))                                                                   \
        {                                                                                                  \
            ++g_failures;                                                                                  \
            std::printf ("  FAIL %s:%d  %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #a, va, vb, vt); \
        }                                                                                                  \
    } while (0)

struct TestCase { const char* name; void (*fn)(); };
// One list per source file (`static` on purpose): within a file the tests register in the order they are written, across files that
// order is not defined, so test_main.cpp's table gives it.
[[maybe_unused]] static std::vector<TestCase>& tests() { static std::vector<TestCase> t; return t; }

#define TEST(name)                          \
    static void name();                     \
    struct Reg_##name                       \
    {                                       \
        Reg_##name() { tests().push_back ({ #name, name }); ++g_registered; } \
    } reg_##name;                           \
    static void name()

// Once per file: the function through which main() reaches the file's tests.
#define TEST_FILE(topic) const std::vector<TestCase>& topic##Tests() { return tests(); }

// ---- helpers ---------------------------------------------------------------------------------
inline std::vector<float> sine (double fs, double hz, double ampDb, double seconds, double phase = 0.0)
{
    std::vector<float> v (static_cast<size_t> (fs * seconds));
    const double a = std::pow (10.0, ampDb / 20.0);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = static_cast<float> (a * std::sin (2.0 * kPi * hz * static_cast<double> (i) / fs + phase));
    return v;
}

inline double rmsDb (const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0;
    for (size_t i = from; i < to; ++i)
        s += static_cast<double> (v[i]) * v[i];
    return 10.0 * std::log10 (s / static_cast<double> (to - from) + 1e-20);
}

inline std::vector<float> whiteNoise (size_t n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    std::vector<float> v (n);
    for (auto& x : v)
        x = d (rng) * amp;
    return v;
}

// Paul Kellet's refined pink filter (+/-0.05 dB from 10 Hz to Nyquist).
inline std::vector<float> pinkNoise (size_t n, unsigned seed, float amp = 0.25f)
{
    auto w = whiteNoise (n, seed, 1.0f);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& x : w)
    {
        const double white = x;
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double pink = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362;
        b6 = white * 0.115926;
        x = static_cast<float> (pink * 0.11 * amp);
    }
    return w;
}

// Brute-force 8x oversampled true peak using a long windowed sinc (independent of pdsp::TruePeakReader).
inline float referenceTruePeak (const std::vector<float>& x)
{
    constexpr int up = 8, halfLen = 32;
    float peak = 0;
    for (size_t i = static_cast<size_t> (halfLen); i + static_cast<size_t> (halfLen) < x.size(); ++i)
        for (int p = 0; p < up; ++p)
        {
            double acc = 0;
            const double frac = static_cast<double> (p) / up;
            for (int k = -halfLen + 1; k <= halfLen; ++k)
            {
                // signal value at time i + frac, interpolated from neighbours x[i + k]
                const double t = frac - k;
                const double sinc = std::abs (t) < 1e-9 ? 1.0 : std::sin (kPi * t) / (kPi * t);
                const double win = 0.5 + 0.5 * std::cos (kPi * t / (halfLen + 1));
                acc += x[static_cast<size_t> (static_cast<long> (i) + k)] * sinc * win;
            }
            peak = std::max (peak, static_cast<float> (std::abs (acc)));
        }
    return peak;
}

// Whole-signal average (no smoothing window) of a stereo signal, fed in 4096-sample blocks.
inline void analyseWhole (TonalAnalyzer& a, const std::vector<float>& l, const std::vector<float>& r, double fs)
{
    a.prepare (fs);
    a.setAveragingSeconds (0.0f);
    for (size_t pos = 0; pos < l.size(); pos += 4096)
        a.process (l.data() + pos, r.data() + pos, static_cast<int> (std::min<size_t> (4096, l.size() - pos)));
}

// A programme that measures clean everywhere: mono-safe, no clips, at the delivery loudness.
inline MasterInputs cleanMaster()
{
    MasterInputs in;
    in.analysedSeconds = 120.0;
    in.haveLoudness = true;
    in.integratedLufs = -14.0f;
    in.clip.have = true;
    in.clip.truePeakDb = -1.5f;
    in.clip.samplePeakDb = -1.8f;
    in.translation.haveFold = true;
    in.haveCrest = true;
    in.lowCrestDb = 8.0f;
    return in;
}

inline const Advice* find (const MasterAdvice& a, Topic t)
{
    for (const auto& i : a.items)
        if (i.topic == t)
            return &i;
    return nullptr;
}

// The item about `t` for these inputs. Valid until the next call (the advice lives in a static).
inline const Advice* pick (const MasterInputs& in, Topic t)
{
    static MasterAdvice last;
    last = advise (in);
    return find (last, t);
}
