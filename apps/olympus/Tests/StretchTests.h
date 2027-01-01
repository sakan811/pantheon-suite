// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "SessionTypes.h"
#include "pantheon/dsp/Stretch.h"
#include "pantheon/dsp/Transients.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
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

// Sixteen plucks of six strings that ring over each other, every third one soft; `at` gets where each begins.
inline std::vector<float> pluckedGuitar (std::vector<int64_t>& at)
{
    constexpr double kStrings[] = { 82.41, 196.0, 110.0, 246.94, 146.83, 329.63 };
    std::vector<float> x ((std::size_t) (5 * 48000), 0.0f);
    uint32_t seed = 7;
    for (int k = 0; k < 16; ++k)
    {
        const int64_t start = 6000 + k * 13700 + (k % 4) * 700;
        at.push_back (start);
        const double level = k % 3 == 2 ? 0.05 : 0.2, hz = kStrings[k % 6];
        for (int64_t i = start; i < (int64_t) x.size(); ++i)
        {
            const double t = (double) (i - start) / kRate;
            double v = 0.0;
            for (int p = 1; p <= 24 && t < 3.0; ++p)
                v += std::sin (2.0 * 3.14159265358979323846 * hz * p * std::sqrt (1.0 + 0.0001 * p * p) * t) / p * std::exp (-t * (1.5 + 0.8 * p));
            seed = seed * 1664525u + 1013904223u;
            v += ((double) seed / 4294967296.0 - 0.5) * 2.0 * std::exp (-t * 300.0);   // the plectrum
            x[(std::size_t) i] += (float) (level * v);
        }
    }
    return x;
}

// The most dB that the highs rise in 5 ms within 40 ms of `near`, and where that is from there.
inline std::pair<double, int64_t> steepestRise (const std::vector<float>& x, int64_t near)
{
    const auto level = [&x] (int64_t end)   // of the 2 ms before `end`, of the difference of neighbours: the highs
    {
        double sum = 1.0e-9;
        for (int64_t i = std::max<int64_t> (1, end - 96); i < std::min (end, (int64_t) x.size()); ++i)
            sum += std::pow ((double) x[(std::size_t) i] - x[(std::size_t) i - 1], 2.0);
        return 10.0 * std::log10 (sum);
    };
    std::pair<double, int64_t> best { -100.0, 0 };
    for (int64_t d = -1920; d <= 1920; d += 12)
        if (const double rise = level (near + d + 240) - level (near + d); rise > best.first)
            best = { rise, d };
    return best;
}

// How like the source the output is: 25 ms pieces of it, each against the best place in the source within 25 ms of its own; the median.
inline double likeness (const std::vector<float>& source, const std::vector<float>& out, double ratio)
{
    constexpr int kPiece = 1200;
    std::vector<double> all;
    for (int64_t a = 12000; a + kPiece < (int64_t) out.size() - 12000; a += 6000)
    {
        double best = 0.0;
        for (int64_t b = (int64_t) (a / ratio) - kPiece; b <= (int64_t) (a / ratio) + kPiece; ++b)
        {
            double xy = 0.0, xx = 1.0e-12, yy = 1.0e-12;
            for (int i = 0; i < kPiece; ++i)
            {
                const double u = source[(std::size_t) (b + i)], v = out[(std::size_t) (a + i)];
                xy += u * v;
                xx += u * u;
                yy += v * v;
            }
            best = std::max (best, xy / std::sqrt (xx * yy));
        }
        all.push_back (best);
    }
    std::sort (all.begin(), all.end());
    return all[all.size() / 2];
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

    // 11. A plucked guitar, slowed and quickened as a clip is: every attack, a soft one over ringing notes too, rises as steeply as it did and
    //     lands in its place, and the wave between the attacks is one that the guitar played.
    {
        std::vector<int64_t> at;
        const auto guitar = pluckedGuitar (at);
        juce::AudioBuffer<float> source (1, (int) guitar.size());
        source.copyFrom (0, 0, guitar.data(), (int) guitar.size());
        for (const bool fast : { false, true })
            for (const double r : { 0.8, 1.25 })
            {
                const auto out = olympus::renderStretched (source, olympus::stretchMap ((juce::int64) guitar.size(), r, {}), 0.0, fast, kRate);
                const std::vector<float> y (out->getReadPointer (0), out->getReadPointer (0) + out->getNumSamples());
                double softest = 100.0, late = 0.0;
                for (const int64_t t : at)
                {
                    const auto was = steepestRise (guitar, t), is = steepestRise (y, (int64_t) std::llround ((double) t * r));
                    softest = std::min (softest, is.first - was.first);
                    late = std::max (late, std::abs ((double) is.second - (double) was.second));
                }
                const auto alike = likeness (guitar, y, r);
                const char* setting = fast ? "fast" : "high";
                const double most = 1.0, least = 0.975;
                test::check (softest > -most && late <= 480.0, test::fmt ("a plucked guitar at %.2f, %s: the softest of %d attacks rises %.1f dB less than it did (limit %.1f), the furthest is %.0f samples off (limit 480)", r, setting, (int) at.size(), -softest, most, late));
                test::check (alike > least, test::fmt ("and its wave is the guitar's own: likeness %.3f (at least %.3f)", alike, least));
            }
    }

    // 12. A held chord, whose partials beat, has hardly an attack to protect after its start: each one can dip it.
    {
        std::vector<float> chord ((std::size_t) (4 * 48000), 0.0f);
        for (const double hz : { 110.0, 164.8, 220.7, 277.2, 329.1 })
            for (int p = 1; p <= 5; ++p)
            {
                const auto part = sine ((int64_t) chord.size(), hz * p, 0.08 / p);
                for (std::size_t i = 0; i < chord.size(); ++i)
                    chord[i] += part[i];
            }
        const auto late = [] (const std::vector<int64_t>& f) { return (int) std::count_if (f.begin(), f.end(), [] (int64_t p) { return p > 4800; }); };
        const int loose = late (pdsp::detectTransients ({ chord.data() }, (int64_t) chord.size(), kRate, 0.8));
        const int kept = late (pdsp::attacksToProtect ({ chord.data() }, (int64_t) chord.size(), kRate));
        test::check (loose > 5 && kept * 4 <= loose, test::fmt ("a held chord: %d onsets at the sensitivity that finds soft plucks, %d of them protected (at most a quarter)", loose, kept));
    }

    // 13. Two seconds after a stretched part, one that is not stretched is the source itself again, whatever the sound.
    {
        double worst = -200.0;
        for (const double r : { 0.8, 1.25 })
            for (uint32_t k = 1; k <= 4; ++k)
            {
                std::vector<float> noise ((std::size_t) (5 * 48000));
                uint32_t seed = 99 * k;
                double low = 0.0;
                for (auto& v : noise)
                {
                    seed = seed * 1664525u + 1013904223u;
                    low += 0.1 * (((double) seed / 4294967296.0 - 0.5) - low);
                    v = (float) low;
                }
                const double turn = 48000.0, moved = turn * r - turn, end = (double) noise.size();
                const auto out = pdsp::timeStretch ({ noise.data() }, (int64_t) noise.size(), { { 0.0, 0.0 }, { turn, turn * r }, { end, end + moved } }, {}, settings)[0];
                double wrong = 1.0e-20, all = 1.0e-20;
                for (int64_t i = 3 * 48000; i < (int64_t) noise.size() - 4800; ++i)
                {
                    const double x = noise[(std::size_t) i];
                    wrong += std::pow (out[(std::size_t) (i + (int64_t) std::llround (moved))] - x, 2.0);
                    all += x * x;
                }
                worst = std::max (worst, 10.0 * std::log10 (wrong / all));
            }
        test::check (worst < -60.0, test::fmt ("two seconds after a stretched part, one at its own speed is the source again: %.0f dB apart at most (limit -60)", worst));
    }

    // 14. Nor does a low note break up in a stretched part, or bend on the way back to the source: every period of a bass' lowest string and of
    //     55 Hz, in both settings, at 48 and 96 kHz. A window that holds less than one period loses it.
    for (const double rate : { 48000.0, 96000.0 })
        for (const bool fast : { false, true })
            for (const double hz : { 41.2, 55.0 })
            {
                double worst = 0.0;
                for (const double r : { 0.8, 1.25 })
                    for (int k = 0; k < 12; ++k)
                    {
                        const double turn = rate + 703.0 * k, end = 3.0 * rate;
                        const auto low = sine ((int64_t) end, hz * 48000.0 / rate, 0.5);
                        const auto out = pdsp::timeStretch ({ low.data() }, (int64_t) end, { { 0.0, 0.0 }, { turn, turn * r }, { end, end + turn * r - turn } }, {}, olympus::stretchSettings (fast, rate))[0];
                        double last = -1.0;
                        for (std::size_t i = (std::size_t) (rate * 0.2); i + (std::size_t) (rate * 0.1) < out.size(); ++i)
                            if (out[i - 1] < 0.0f && out[i] >= 0.0f)
                            {
                                const double at = (double) i - out[i] / ((double) out[i] - out[i - 1]);
                                if (last > 0.0)
                                    worst = std::max (worst, std::abs (1200.0 * std::log2 (rate / (at - last) / hz)));
                                last = at;
                            }
                    }
                const double limit = fast ? 40.0 : 25.0;
                test::check (worst < limit, test::fmt ("a %.0f Hz note, stretched and then at its own speed, %s at %.0f kHz: no period is more than %.1f cents off (limit %.0f)", hz, fast ? "fast" : "high", rate / 1000.0, worst, limit));
            }

    // 15. The windows hold that period at every rate, and what the fast setting's fewer frames cost: noise, whose frames do not continue each
    //     other, pulses in level with them.
    {
        double shortest = 1.0;
        for (const double rate : { 44100.0, 48000.0, 72000.0, 88200.0, 96000.0, 144000.0, 176400.0, 192000.0, 384000.0 })
            for (const bool fast : { false, true })
                shortest = std::min (shortest, olympus::stretchSettings (fast, rate).fftSize / rate);
        test::check (shortest >= 0.03, test::fmt ("the shortest window of either setting at nine sample rates is %.1f ms (at least 30)", shortest * 1000.0));

        std::vector<float> noise ((std::size_t) (10 * 48000));
        unsigned state = 7;
        for (auto& v : noise)
        {
            state = state * 1664525u + 1013904223u;
            v = (float) ((double) state / 4294967296.0 - 0.5);
        }
        for (const bool fast : { false, true })
        {
            const auto chosen = olympus::stretchSettings (fast, kRate);
            double deepest = 0.0;
            for (const double r : { 0.8, 1.25 })
            {
                const auto y = pdsp::timeStretch ({ noise.data() }, (int64_t) noise.size(), pdsp::uniformMap ((int64_t) noise.size(), (int64_t) std::llround ((double) noise.size() * r)), {}, chosen)[0];
                double power[8] {};
                for (std::size_t i = 4800; i + 4800 < y.size(); ++i)
                    power[(i % (std::size_t) chosen.hop) * 8 / (std::size_t) chosen.hop] += (double) y[i] * y[i];
                deepest = std::max (deepest, 10.0 * std::log10 (*std::max_element (power, power + 8) / *std::min_element (power, power + 8)));
            }
            const double limit = fast ? 1.5 : 0.5;
            test::check (deepest < limit, test::fmt ("noise at 0.80 and 1.25, %s: its level pulses by %.2f dB with the frames (limit %.1f)", fast ? "fast" : "high", deepest, limit));
        }
    }

    std::printf ("[92] Offline stretch: ratios 0.5 to 2.0 keep 1 kHz within 5 cents and 1 dB; clicks stay within 1 ms; ratio 1.0 and 0 semitones are byte-identical; +12 and -7 semitones within 5 cents at unchanged length; stereo channels stay identical or inverted; NaN and Inf give finite output; a plucked guitar keeps its attacks and its wave; a held chord has few attacks; an unstretched part keeps its place; transients find the 8 clicks, also over a tone, and none in steady sound; a wide stereo pair keeps pitch and level; sounding regions with pads and minimum silence\n");
}
