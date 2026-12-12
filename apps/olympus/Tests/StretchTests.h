// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "pantheon/dsp/Stretch.h"
#include "pantheon/dsp/Transients.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// Checks for the offline time-stretch, pitch shift and transient detection (shared/dsp, pdsp). 48 kHz throughout.
namespace stretchtest
{
constexpr double kRate = 48000.0;

inline std::vector<float> sine (int64_t n, double hz, double amp = 1.0)
{
    std::vector<float> x ((std::size_t) n);
    for (int64_t i = 0; i < n; ++i)
        x[(std::size_t) i] = (float) (amp * std::sin (2.0 * 3.14159265358979323846 * hz * (double) i / kRate));
    return x;
}

// Frequency from positive-going zero crossings in [a, b), interpolated between samples.
inline double measuredHz (const std::vector<float>& y, int64_t a, int64_t b)
{
    std::vector<double> times;
    for (int64_t i = a; i + 1 < b; ++i)
        if (y[(std::size_t) i] <= 0.0f && y[(std::size_t) i + 1] > 0.0f)
            times.push_back ((double) i + (-y[(std::size_t) i]) / ((double) y[(std::size_t) i + 1] - y[(std::size_t) i]));
    if (times.size() < 2)
        return 0.0;
    const double period = (times.back() - times.front()) / (double) (times.size() - 1);
    return kRate / period;
}

inline double peakIn (const std::vector<float>& y, int64_t a, int64_t b)
{
    double m = 0.0;
    for (int64_t i = a; i < b; ++i)
        m = std::max (m, (double) std::abs (y[(std::size_t) i]));
    return m;
}

inline double centsBetween (double a, double b)
{
    return 1200.0 * std::log2 (a / b);
}

inline bool finiteAll (const std::vector<float>& y)
{
    for (const float v : y)
        if (! std::isfinite (v))
            return false;
    return true;
}

inline bool sameBytes (const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0);
}

// Eight clicks (single-sample impulses), spacing at least 0.2 s.
inline const std::vector<int64_t>& clickPositions()
{
    static const std::vector<int64_t> p { 4800, 14400, 26400, 40800, 52800, 67200, 78000, 88000 };
    return p;
}

inline std::vector<float> clickTrain (int64_t n)
{
    std::vector<float> x ((std::size_t) n, 0.0f);
    for (const int64_t p : clickPositions())
        x[(std::size_t) p] = 1.0f;
    return x;
}

inline int64_t peakIndex (const std::vector<float>& y, int64_t a, int64_t b)
{
    int64_t best = a;
    for (int64_t i = a; i < b; ++i)
        if (std::abs (y[(std::size_t) i]) > std::abs (y[(std::size_t) best]))
            best = i;
    return best;
}
}

// [92] Offline time-stretch (Stretch.h) and transient detection and sounding regions (Transients.h).
inline void stretchChecks()
{
    using namespace stretchtest;
    const pdsp::StretchSettings settings; // 2048 / 512, the high setting
    const int64_t n = 96000; // 2 s at 48 kHz

    // 1. Ratios: exact length, pitch unchanged, level unchanged.
    {
        const auto x = sine (n, 1000.0);
        const float* ptrs[] = { x.data() };
        for (const double r : { 0.5, 0.8, 1.25, 2.0 })
        {
            const int64_t target = (int64_t) std::llround (n * r);
            const auto out = pdsp::timeStretch ({ ptrs[0] }, n, pdsp::uniformMap (n, target), {}, settings)[0];
            const double hz = measuredHz (out, target / 4, 3 * target / 4);
            const double level = 20.0 * std::log10 (peakIn (out, target / 4, 3 * target / 4));
            test::check ((int64_t) out.size() == target, test::fmt ("ratio %.2f: output has %d samples, the target is %d", r, (int) out.size(), (int) target));
            test::check (std::abs (centsBetween (hz, 1000.0)) < 5.0, test::fmt ("ratio %.2f: 1 kHz measures %.3f Hz (%.2f cents off)", r, hz, centsBetween (hz, 1000.0)));
            test::check (std::abs (level) < 1.0, test::fmt ("ratio %.2f: peak level %.3f dB (within 1 dB)", r, level));
        }
    }

    // 2. Clicks keep their place: each output click lands within 48 samples (1 ms) of ratio * input position.
    {
        const auto x = clickTrain (n);
        const float* ptrs[] = { x.data() };
        for (const double r : { 0.75, 1.5 })
        {
            const int64_t target = (int64_t) std::llround (n * r);
            const auto out = pdsp::timeStretch ({ ptrs[0] }, n, pdsp::uniformMap (n, target), clickPositions(), settings)[0];
            double worst = 0.0;
            bool allFound = true;
            for (const int64_t p : clickPositions())
            {
                const double expected = r * (double) p;
                const int64_t lo = (int64_t) expected - 200, hi = (int64_t) expected + 200;
                const int64_t at = peakIndex (out, std::max<int64_t> (0, lo), std::min (target, hi));
                allFound = allFound && std::abs (out[(std::size_t) at]) > 0.5f;
                worst = std::max (worst, std::abs ((double) at - expected));
            }
            test::check (allFound, test::fmt ("clicks at ratio %.2f: all 8 are present in the output", r));
            test::check (worst <= 48.0, test::fmt ("clicks at ratio %.2f: worst click is %.1f samples from ratio * position (limit 48)", r, worst));
        }
    }

    // 3. Identity: ratio 1.0 and 0 semitones return the input byte for byte.
    {
        const auto x = sine (n, 1000.0);
        const float* ptrs[] = { x.data() };
        const auto same = pdsp::timeStretch ({ ptrs[0] }, n, pdsp::uniformMap (n, n), {}, settings)[0];
        const auto shifted = pdsp::stretchAndShift ({ ptrs[0] }, n, pdsp::uniformMap (n, n), {}, 0.0, settings)[0];
        test::check (sameBytes (same, x), "ratio 1.0: the output is the input, byte for byte");
        test::check (sameBytes (shifted, x), "0 semitones: the output is the input, byte for byte");
    }

    // 4. Pitch: length unchanged, +12 and -7 semitones at 2000 Hz and 666.97 Hz within 5 cents.
    {
        const auto x = sine (n, 1000.0);
        const float* ptrs[] = { x.data() };
        for (const double st : { 12.0, -7.0 })
        {
            const auto out = pdsp::stretchAndShift ({ ptrs[0] }, n, pdsp::uniformMap (n, n), {}, st, settings)[0];
            const double expected = 1000.0 * std::pow (2.0, st / 12.0);
            const double hz = measuredHz (out, n / 4, 3 * n / 4);
            test::check ((int64_t) out.size() == n, test::fmt ("%+.0f semitones: length is %d, unchanged", st, (int) out.size()));
            test::check (std::abs (centsBetween (hz, expected)) < 5.0, test::fmt ("%+.0f semitones: %.3f Hz, expected %.3f Hz (%.2f cents off)", st, hz, expected, centsBetween (hz, expected)));
        }
    }

    // 5. Stereo: identical channels stay identical; right = -left stays so within 1e-5 (the rotation is shared).
    {
        const auto left = sine (n, 1000.0);
        const auto minus = [&] { std::vector<float> r (left); for (auto& v : r) v = -v; return r; }();
        const float* same[] = { left.data(), left.data() };
        const float* inverted[] = { left.data(), minus.data() };
        const auto a = pdsp::timeStretch ({ same[0], same[1] }, n, pdsp::uniformMap (n, 120000), {}, settings);
        test::check (sameBytes (a[0], a[1]), "identical channels stay identical after a stretch");
        const auto b = pdsp::timeStretch ({ inverted[0], inverted[1] }, n, pdsp::uniformMap (n, 120000), {}, settings);
        double worst = 0.0;
        for (std::size_t i = 0; i < b[0].size(); ++i)
            worst = std::max (worst, (double) std::abs (b[0][i] + b[1][i]));
        test::check (finiteAll (b[0]) && finiteAll (b[1]) && worst <= 1e-5, test::fmt ("right = -left stays inverted: worst |L + R| = %.2e (limit 1e-5)", worst));
    }

    // 6. NaN and Inf in the input give a finite output.
    {
        auto x = sine (n, 1000.0);
        x[20000] = std::nanf ("");
        x[30000] = std::numeric_limits<float>::infinity();
        const float* ptrs[] = { x.data() };
        const auto stretched = pdsp::timeStretch ({ ptrs[0] }, n, pdsp::uniformMap (n, 76800), {}, settings)[0];
        const auto shifted = pdsp::stretchAndShift ({ ptrs[0] }, n, pdsp::uniformMap (n, n), {}, 3.0, settings)[0];
        test::check (finiteAll (stretched) && peakIn (stretched, 0, 76800) > 0.5, "a NaN and an Inf in the input: the stretched output is finite and carries the tone");
        test::check (finiteAll (shifted) && peakIn (shifted, 0, n) > 0.5, "a NaN and an Inf in the input: the pitch-shifted output is finite and carries the tone");
    }

    // 7. Transients: the click train gives exactly its 8 clicks (within 1 ms); silence gives none.
    {
        const auto x = clickTrain (n);
        const float* ptrs[] = { x.data() };
        const auto found = pdsp::detectTransients ({ ptrs[0] }, n, kRate);
        bool matched = found.size() == clickPositions().size();
        for (std::size_t i = 0; matched && i < found.size(); ++i)
            matched = std::abs (found[i] - clickPositions()[i]) <= 48;
        test::check (matched, test::fmt ("click train: %d transients found, expected the 8 click positions (within 48 samples)", (int) found.size()));
        const std::vector<float> silent ((std::size_t) n, 0.0f);
        const float* silentPtrs[] = { silent.data() };
        test::check (pdsp::detectTransients ({ silentPtrs[0] }, n, kRate).empty(), "silence: no transients");
    }

    // 8. Sounding regions: tone, 1 s silence, tone gives two regions with 50 ms pads; a 50 ms gap with a 200 ms
    //    minimum silence is not cut, but cut at 20 ms.
    {
        std::vector<float> x ((std::size_t) n, 0.0f);
        const auto tone = sine (24000, 1000.0, 0.5);
        std::copy (tone.begin(), tone.end(), x.begin());
        std::copy (tone.begin(), tone.end(), x.begin() + 72000);
        const float* ptrs[] = { x.data() };
        const auto regions = pdsp::soundingRegions ({ ptrs[0] }, n, kRate, -40.0, 200.0, 50.0, 50.0);
        test::check (regions.size() == 2 && regions[0].start == 0 && regions[0].end == 26400
                         && regions[1].start == 69600 && regions[1].end == 96000,
                     test::fmt ("tone, silence, tone: %d regions (expected [0, 26400) and [69600, 96000))", (int) regions.size()));

        std::vector<float> gap ((std::size_t) 50400, 0.0f);
        std::copy (tone.begin(), tone.end(), gap.begin());
        std::copy (tone.begin(), tone.end(), gap.begin() + 26400);
        const float* gapPtrs[] = { gap.data() };
        test::check (pdsp::soundingRegions ({ gapPtrs[0] }, 50400, kRate, -40.0, 200.0, 0.0, 0.0).size() == 1,
                     "a 50 ms gap with a 200 ms minimum silence gives one region");
        test::check (pdsp::soundingRegions ({ gapPtrs[0] }, 50400, kRate, -40.0, 20.0, 0.0, 0.0).size() == 2,
                     "a 50 ms gap with a 20 ms minimum silence is cut: two regions");
        const std::vector<float> silent ((std::size_t) n, 0.0f);
        const float* silentPtrs[] = { silent.data() };
        test::check (pdsp::soundingRegions ({ silentPtrs[0] }, n, kRate, -40.0, 200.0, 50.0, 50.0).empty(), "all silence: no regions");
    }

    // 8b. A warp anchor on each click (what conforming to a grid asks for): the click lands where its anchor says.
    {
        const auto x = clickTrain (n);
        std::vector<pdsp::WarpAnchor> map { { 0.0, 0.0 } };
        for (std::size_t i = 0; i < clickPositions().size(); ++i)
        {
            const double p = (double) clickPositions()[i];
            map.push_back ({ p, p + (i % 2 == 0 ? 1500.0 : -1200.0) });
        }
        map.push_back ({ (double) n, (double) n });
        const auto out = pdsp::timeStretch ({ x.data() }, n, map, clickPositions(), settings)[0];
        double worst = 0.0;
        for (std::size_t i = 1; i + 1 < map.size(); ++i)
        {
            const auto expected = (int64_t) map[i].out;
            const int64_t at = peakIndex (out, expected - 1000, std::min (n, expected + 1000));
            worst = std::max (worst, std::abs ((double) (at - expected)));
        }
        test::check (worst <= 48.0, test::fmt ("a warp anchor on each click: worst click is %.0f samples from its anchor (limit 48)", worst));
    }

    // 8c. Numbers that are no map and no pitch give empty channels, never a huge buffer.
    {
        const std::vector<float> x ((std::size_t) 100, 0.5f);
        const double nan = std::nan (""), inf = std::numeric_limits<double>::infinity();
        const auto empty = [] (const std::vector<std::vector<float>>& y) { return y.size() == 1 && y[0].empty(); };
        test::check (empty (pdsp::timeStretch ({ x.data() }, 100, { { 0.0, 0.0 }, { 100.0, nan } }, {}, settings))
                         && empty (pdsp::timeStretch ({ x.data() }, 100, { { 0.0, 0.0 }, { 100.0, 1e18 } }, {}, settings))
                         && empty (pdsp::stretchAndShift ({ x.data() }, 100, pdsp::uniformMap (100, 100), {}, inf, settings))
                         && empty (pdsp::stretchAndShift ({ x.data() }, 100, pdsp::uniformMap (100, 100), {}, 400.0, settings)),
                     "a NaN or huge map end and a wild pitch give empty channels");
    }

    // 9. Channels of near-equal level and different phase, the louder one changing: each keeps its pitch and level.
    {
        const double pi = 3.14159265358979323846;
        std::vector<float> l ((std::size_t) n), r ((std::size_t) n);
        for (int64_t i = 0; i < n; ++i)
        {
            const double t = (double) i / kRate, wobble = 0.01 * std::sin (2.0 * pi * 7.0 * t);
            l[(std::size_t) i] = (float) ((0.5 + wobble) * std::sin (2.0 * pi * 1000.0 * t));
            r[(std::size_t) i] = (float) ((0.5 - wobble) * std::sin (2.0 * pi * 1000.0 * t + 1.2));
        }
        const auto out = pdsp::timeStretch ({ l.data(), r.data() }, n, pdsp::uniformMap (n, 120000), {}, settings);
        for (int c = 0; c < 2; ++c)
        {
            double low = 10.0, high = 0.0;
            for (int64_t a = 30000; a + 480 <= 90000; a += 480)
            {
                const double p = peakIn (out[(std::size_t) c], a, a + 480);
                low = std::min (low, p);
                high = std::max (high, p);
            }
            const double hz = measuredHz (out[(std::size_t) c], 30000, 90000);
            test::check (std::abs (centsBetween (hz, 1000.0)) < 5.0 && low > 0.45 && high < 0.55,
                         test::fmt ("channel %d of a wide pair: %.3f Hz, 10 ms peaks %.3f to %.3f (0.45 to 0.55)", c, hz, low, high));
        }
    }

    // 10. An onset over sound already playing is found where it starts, and steady sound has no onsets.
    {
        auto x = sine (n, 220.0, 0.2);
        for (const int64_t p : clickPositions())
            x[(std::size_t) p] = 1.0f;
        const float* ptrs[] = { x.data() };
        const auto found = pdsp::detectTransients ({ ptrs[0] }, n, kRate);
        for (const int64_t p : clickPositions())
        {
            int64_t nearest = 1000000;
            for (const int64_t f : found)
                nearest = std::min (nearest, std::abs (f - p));
            test::check (nearest <= 48, test::fmt ("click at %d over a tone: found %d samples away (limit 48)", (int) p, (int) nearest));
        }

        const auto tone = sine (n, 1000.0, 0.5);
        std::vector<float> noise ((std::size_t) n);
        uint32_t seed = 12345;
        for (auto& v : noise)
        {
            seed = seed * 1664525u + 1013904223u;
            v = (float) ((double) seed / 4294967296.0 - 0.5) * 0.2f;
        }
        // The start of the sound is an onset; nothing after the first 100 ms is.
        const auto late = [] (const std::vector<int64_t>& f) { return (int) std::count_if (f.begin(), f.end(), [] (int64_t p) { return p > 4800; }); };
        const int inTone = late (pdsp::detectTransients ({ tone.data() }, n, kRate));
        const int inNoise = late (pdsp::detectTransients ({ noise.data() }, n, kRate));
        test::check (inTone == 0 && inNoise == 0, test::fmt ("steady sound: %d onsets in a tone, %d in noise (expected none)", inTone, inNoise));
    }

    std::printf ("[92] Offline stretch: ratios 0.5 to 2.0 keep 1 kHz within 5 cents and 1 dB; clicks stay within 1 ms; ratio 1.0 and 0 semitones are byte-identical; +12 and -7 semitones within 5 cents at unchanged length; stereo channels stay identical or inverted; NaN and Inf give finite output; transients find the 8 clicks, also over a tone, and none in steady sound; a wide stereo pair keeps pitch and level; sounding regions with pads and minimum silence\n");
}
