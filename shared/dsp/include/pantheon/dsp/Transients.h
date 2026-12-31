// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// Finds transients and silences in a buffer.

#include "Stretch.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace pdsp
{
struct Region
{
    int64_t start = 0, end = 0; // samples, end exclusive
};

namespace detail
{
// The mono sum of the channels (their average, so a stereo pair does not read twice as loud), non-finite samples as 0.
inline std::vector<float> monoAverage (const std::vector<const float*>& channels, int64_t length)
{
    std::vector<float> mono ((std::size_t) std::max<int64_t> (0, length), 0.0f);
    for (const float* ch : channels)
        for (int64_t i = 0; i < length; ++i)
            mono[(std::size_t) i] += finiteOrZero (ch[i]) / (float) channels.size();
    return mono;
}
}

// Onsets as the positive spectral flux of a log-magnitude spectrogram (1024 points, hop 256), above an adaptive
// threshold (local median times a factor set by the sensitivity), at least 50 ms apart. Each onset is then moved to
// the first sample of its attack, where |x| first exceeds 10 % of the peak in its frame.
inline std::vector<int64_t> detectTransients (const std::vector<const float*>& channels, int64_t length, double sampleRate,
    double sensitivity = 0.5)
{
    std::vector<int64_t> found;
    if (channels.empty() || length <= 0 || ! (sampleRate > 0.0))
        return found;

    constexpr int kFft = 1024;
    constexpr int kHop = 256;
    constexpr int kBins = kFft / 2 + 1;
    constexpr int kMedianFrames = 20; // each side, about 0.1 s at 48 kHz
    constexpr double kCompression = 100.0;
    constexpr double kMinFlux = 1e-3;  // silence has no flux at all; quiet noise is not an onset

    const double s = std::clamp (sensitivity, 0.0, 1.0);
    const double factor = 1.0 + 4.0 * (1.0 - s); // the less sensitive, the further above the median an onset must rise
    // A rise must also be this share of the frame's own level: the ripple of a steady tone stands far above a median
    // of almost nothing, but is nothing beside the tone.
    const double share = 0.02 + 0.1 * (1.0 - s);
    const auto mono = detail::monoAverage (channels, length);
    const auto window = hannWindow<double> (kFft);
    const Fft<double> fft (kFft);

    const int64_t frames = length / kHop + 1; // frame t is centred on sample t * kHop
    std::vector<double> flux ((std::size_t) frames, 0.0), total ((std::size_t) frames, 0.0);
    std::vector<double> previous ((std::size_t) kBins, 0.0), current ((std::size_t) kBins, 0.0);
    std::vector<std::complex<double>> buffer ((std::size_t) kFft);
    for (int64_t t = 0; t < frames; ++t)
    {
        const int64_t centre = t * kHop;
        for (int i = 0; i < kFft; ++i)
        {
            const int64_t n = centre - kFft / 2 + i;
            const double v = (n >= 0 && n < length) ? (double) mono[(std::size_t) n] : 0.0;
            buffer[(std::size_t) i] = std::complex<double> (v * window[(std::size_t) i], 0.0);
        }
        fft.transform (buffer.data(), false);
        double f = 0.0;
        for (int b = 0; b < kBins; ++b)
        {
            current[(std::size_t) b] = std::log1p (kCompression * std::abs (buffer[(std::size_t) b]) / kFft);
            f += std::max (0.0, current[(std::size_t) b] - previous[(std::size_t) b]);
            total[(std::size_t) t] += current[(std::size_t) b];
        }
        flux[(std::size_t) t] = f;
        previous.swap (current);
    }

    // Candidates: local maxima above the adaptive threshold, strongest first, then kept if 50 ms from every kept one.
    std::vector<int64_t> candidates;
    std::vector<double> scratch;
    for (int64_t t = 0; t < frames; ++t)
    {
        const double v = flux[(std::size_t) t];
        // A window that runs past the end sees the sound cut off, which splatters like an onset.
        if (v <= kMinFlux || (t * kHop + kFft / 2 > length && t > 0))
            continue;
        if (t > 0 && v < flux[(std::size_t) (t - 1)])
            continue;
        if (t + 1 < frames && v <= flux[(std::size_t) (t + 1)])
            continue;
        scratch.clear();
        for (int64_t u = std::max<int64_t> (0, t - kMedianFrames); u <= std::min (frames - 1, t + kMedianFrames); ++u)
            scratch.push_back (flux[(std::size_t) u]);
        std::nth_element (scratch.begin(), scratch.begin() + (std::ptrdiff_t) scratch.size() / 2, scratch.end());
        const double threshold = scratch[scratch.size() / 2] * factor;
        if (v > threshold && v > share * total[(std::size_t) t])
            candidates.push_back (t);
    }
    std::stable_sort (candidates.begin(), candidates.end(), [&] (int64_t a, int64_t b) { return flux[(std::size_t) a] > flux[(std::size_t) b]; });

    const int64_t minGap = (int64_t) std::llround (0.05 * sampleRate);
    std::vector<int64_t> kept;
    for (const int64_t t : candidates)
    {
        const int64_t centre = t * kHop;
        const bool clear = std::all_of (kept.begin(), kept.end(), [&] (int64_t k) { return std::abs (k - centre) >= minGap; });
        if (clear)
            kept.push_back (centre);
    }

    // Refine: the first sample that rises a tenth of the way from the level before the frame to the frame's peak, so
    // sound already playing does not pull the onset back to the start of the frame.
    for (const int64_t centre : kept)
    {
        const int64_t lo = std::max<int64_t> (0, centre - kFft / 2);
        const int64_t hi = std::min (length, centre + kFft / 2);
        const auto level = [&] (int64_t n)
        {
            double m = 0.0;
            for (const float* ch : channels)
                m = std::max (m, (double) std::abs (detail::finiteOrZero (ch[n])));
            return m;
        };
        double before = 0.0, peak = 0.0;
        for (int64_t n = std::max<int64_t> (0, lo - kFft); n < lo; ++n)
            before = std::max (before, level (n));
        for (int64_t n = lo; n < hi; ++n)
            peak = std::max (peak, level (n));
        if (peak <= 0.0)
            continue;
        const double threshold = peak > before ? before + 0.1 * (peak - before) : 0.1 * peak;
        for (int64_t n = lo; n < hi; ++n)
            if (level (n) > threshold)
            {
                found.push_back (n);
                break;
            }
    }
    std::sort (found.begin(), found.end());
    found.erase (std::unique (found.begin(), found.end()), found.end());
    return found;
}

// The attacks a stretch protects: those of the default sensitivity, and the softer ones with which a tenth of the
// spectrum rises by 6 dB. An attack missed is smeared, and one found in a held chord, whose partials only beat, dips it.
inline std::vector<int64_t> attacksToProtect (const std::vector<const float*>& channels, int64_t length, double sampleRate)
{
    constexpr int kSize = 1024;
    constexpr double kRise = 2.0, kShare = 0.1, kFloor = 1e-6;
    const auto sure = detectTransients (channels, length, sampleRate);
    auto found = detectTransients (channels, length, sampleRate, 0.8);
    if (found.empty())
        return found;

    const auto mono = detail::monoAverage (channels, length);
    const auto window = hannWindow<double> (kSize);
    const Fft<double> fft (kSize);
    std::vector<std::complex<double>> before ((std::size_t) kSize), after ((std::size_t) kSize);
    const auto fill = [&] (std::vector<std::complex<double>>& dest, int64_t from)
    {
        for (int i = 0; i < kSize; ++i)
        {
            const int64_t n = from + i;
            dest[(std::size_t) i] = n >= 0 && n < length ? mono[(std::size_t) n] * window[(std::size_t) i] : 0.0;
        }
        fft.transform (dest.data(), false);
    };
    const auto beating = [&] (int64_t t)
    {
        if (std::binary_search (sure.begin(), sure.end(), t))
            return false;
        fill (before, t - kSize);
        fill (after, t);
        int rising = 0;
        for (std::size_t b = 1; b < (std::size_t) kSize / 2; ++b)
            rising += std::abs (after[b]) > kRise * std::abs (before[b]) + kFloor ? 1 : 0;
        return rising < kShare * kSize / 2;
    };
    found.erase (std::remove_if (found.begin(), found.end(), beating), found.end());
    return found;
}

// Sounding regions: a 10 ms window sounds when its peak over all channels reaches thresholdDb. Silent gaps shorter
// than minSilenceMs are not cut; each region is padded and clamped to the input, and overlaps are merged.
inline std::vector<Region> soundingRegions (const std::vector<const float*>& channels, int64_t length, double sampleRate,
    double thresholdDb, double minSilenceMs, double padBeforeMs, double padAfterMs)
{
    std::vector<Region> regions;
    if (channels.empty() || length <= 0 || ! (sampleRate > 0.0))
        return regions;

    const int64_t win = std::max<int64_t> (1, (int64_t) std::llround (0.010 * sampleRate));
    const double threshold = std::pow (10.0, thresholdDb / 20.0);
    const int64_t windows = (length + win - 1) / win;

    std::vector<Region> runs;
    int64_t runStart = -1;
    for (int64_t w = 0; w < windows; ++w)
    {
        const int64_t lo = w * win;
        const int64_t hi = std::min (length, lo + win);
        double peak = 0.0;
        for (const float* ch : channels)
            for (int64_t n = lo; n < hi; ++n)
                peak = std::max (peak, (double) std::abs (detail::finiteOrZero (ch[n])));
        const bool sounding = peak > 0.0 && peak >= threshold;
        if (sounding && runStart < 0)
            runStart = lo;
        else if (! sounding && runStart >= 0)
        {
            runs.push_back ({ runStart, lo });
            runStart = -1;
        }
    }
    if (runStart >= 0)
        runs.push_back ({ runStart, length });

    const int64_t minSilence = (int64_t) std::llround (std::max (0.0, minSilenceMs) * sampleRate / 1000.0);
    std::vector<Region> merged;
    for (const Region& r : runs)
    {
        if (! merged.empty() && r.start - merged.back().end < minSilence)
            merged.back().end = r.end;
        else
            merged.push_back (r);
    }

    const int64_t before = (int64_t) std::llround (std::max (0.0, padBeforeMs) * sampleRate / 1000.0);
    const int64_t after = (int64_t) std::llround (std::max (0.0, padAfterMs) * sampleRate / 1000.0);
    for (const Region& m : merged)
    {
        const Region padded { std::max<int64_t> (0, m.start - before), std::min (length, m.end + after) };
        if (! regions.empty() && padded.start <= regions.back().end)
            regions.back().end = std::max (regions.back().end, padded.end);
        else
            regions.push_back (padded);
    }
    return regions;
}
}
