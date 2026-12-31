// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Fft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pdsp
{
// A time map: anchors (sample positions) strictly increasing in both `in` and `out`, joined by straight lines.
// Output sample o is read from the input at unmapPosition (map, o). The first and last anchors are the ends.
struct WarpAnchor
{
    double in = 0.0, out = 0.0;
};

struct StretchSettings
{
    int fftSize = 2048; // at 48 kHz; a window has to hold more than one period of the lowest note
    int hop = 512;      // clamped to fftSize / 2 so every output sample is covered by at least two frames
};

namespace detail
{
inline constexpr double kPi = 3.14159265358979323846;

// A non-finite input sample reads as silence, so no NaN or Inf can reach the output.
inline float finiteOrZero (float x) noexcept
{
    return std::isfinite (x) ? x : 0.0f;
}

// Piecewise linear through the anchors; the end segments continue past the ends, so the edge frames still map.
template <bool Forward>
double mapAcross (const std::vector<WarpAnchor>& map, double x)
{
    if (map.size() < 2)
        return x;
    const auto key = [] (const WarpAnchor& a) { return Forward ? a.in : a.out; };
    const auto value = [] (const WarpAnchor& a) { return Forward ? a.out : a.in; };
    const auto next = std::upper_bound (map.begin(), map.end(), x, [&] (double v, const WarpAnchor& a) { return v < key (a); });
    const auto hi = std::clamp<std::ptrdiff_t> (next - map.begin(), 1, (std::ptrdiff_t) map.size() - 1);
    const WarpAnchor& a = map[(std::size_t) (hi - 1)];
    const WarpAnchor& b = map[(std::size_t) hi];
    if (key (b) <= key (a))
        return value (a);
    return value (a) + (x - key (a)) * (value (b) - value (a)) / (key (b) - key (a));
}

inline bool isIdentity (const std::vector<WarpAnchor>& map)
{
    return std::all_of (map.begin(), map.end(), [] (const WarpAnchor& a) { return a.out == a.in; });
}

// Anchors come from a caller: a non-finite or absurd one must not reach llround or size a buffer.
inline bool usableMap (const std::vector<WarpAnchor>& map)
{
    constexpr double kMost = 2147483647.0;
    return std::all_of (map.begin(), map.end(), [] (const WarpAnchor& a)
    {
        return a.in >= 0.0 && a.in <= kMost && a.out >= 0.0 && a.out <= kMost; // false for NaN too
    });
}

struct TransientIsland
{
    double in = 0.0;        // input position of the transient
    double centre = 0.0;    // its output position
    double halfWidth = 0.0; // frames within this distance of the centre do not rotate their phase
};

// Adds a unit-slope island around each transient, so the attack keeps its shape whatever the stretch.
// The island is shrunk to fit between its neighbours (strictly increasing in both directions) and dropped if
// less than one sample fits.
inline std::vector<WarpAnchor> withTransientIslands (const std::vector<WarpAnchor>& map, const std::vector<int64_t>& transients,
    double halfWidth, std::vector<TransientIsland>& islands)
{
    auto result = map;
    std::vector<int64_t> sorted (transients);
    std::sort (sorted.begin(), sorted.end());
    sorted.erase (std::unique (sorted.begin(), sorted.end()), sorted.end());
    for (const int64_t t : sorted)
    {
        const double T = (double) t;
        if (result.size() < 2 || T <= result.front().in || T >= result.back().in)
            continue;
        // An interior anchor on the transient itself (a warp point that moves this very attack) would leave the island no
        // room; the island takes its place, and only then. Its centre is where the caller's map puts the transient: the
        // islands before it have moved the neighbours in `result`, not this point.
        auto without = result;
        for (std::size_t i = without.size() - 2; i >= 1; --i)
            if (std::abs (without[i].in - T) <= 32.0)
                without.erase (without.begin() + (std::ptrdiff_t) i);
        const auto after = std::upper_bound (without.begin(), without.end(), T, [] (double v, const WarpAnchor& a) { return v < a.in; });
        const auto index = after - without.begin();
        const WarpAnchor a = without[(std::size_t) (index - 1)];
        const WarpAnchor b = *after;
        const double M = mapAcross<true> (map, T);
        const double h = std::min ({ halfWidth, T - a.in - 1.0, b.in - T - 1.0, M - a.out - 1.0, b.out - M - 1.0 });
        if (h < 1.0)
            continue;
        result = std::move (without);
        result.insert (result.begin() + index, { WarpAnchor { T - h, M - h }, WarpAnchor { T, M }, WarpAnchor { T + h, M + h } });
        islands.push_back ({ T, M, h });
    }
    return result;
}
}

inline std::vector<WarpAnchor> uniformMap (int64_t inLength, int64_t outLength)
{
    return { WarpAnchor { 0.0, 0.0 }, WarpAnchor { (double) inLength, (double) outLength } };
}

inline double mapPosition (const std::vector<WarpAnchor>& map, double in)
{
    return detail::mapAcross<true> (map, in);
}

inline double unmapPosition (const std::vector<WarpAnchor>& map, double out)
{
    return detail::mapAcross<false> (map, out);
}

// Phase vocoder with rotation phase locking and transient reset, whose frames are read up to a quarter of a frame from
// their place in the map, where the input continues the output best: the phases then need little turning, and the sound
// keeps its own wave. The frames at a transient are read exactly at their place. Offline: it allocates the output and
// the work buffers once per call, never per frame.
inline std::vector<std::vector<float>> timeStretch (const std::vector<const float*>& channels, int64_t inLength,
    const std::vector<WarpAnchor>& inputMap, const std::vector<int64_t>& transients, const StretchSettings& settings)
{
    const std::size_t numChannels = channels.size();
    const std::vector<WarpAnchor> base = inputMap.size() >= 2 ? inputMap : uniformMap (inLength, inLength);
    const int64_t outLength = detail::usableMap (base) ? (int64_t) std::llround (base.back().out) : 0;
    std::vector<std::vector<float>> out (numChannels, std::vector<float> ((std::size_t) outLength, 0.0f));
    if (numChannels == 0 || outLength == 0)
        return out;

    const auto sample = [&] (std::size_t c, int64_t n) -> double
    {
        return n >= 0 && n < inLength ? (double) detail::finiteOrZero (channels[c][n]) : 0.0;
    };

    // A map that is the identity needs no transform: the input is copied (bit-identical for finite samples).
    if (detail::isIdentity (base))
    {
        for (std::size_t c = 0; c < numChannels; ++c)
            for (int64_t n = 0; n < outLength; ++n)
                out[c][(std::size_t) n] = (float) sample (c, n);
        return out;
    }

    const int N = (settings.fftSize >= 64 && settings.fftSize <= 16384 && (settings.fftSize & (settings.fftSize - 1)) == 0) ? settings.fftSize : 2048;
    const int half = N / 2;
    const int bins = half + 1;
    const int hop = std::clamp (settings.hop, 1, half);

    std::vector<detail::TransientIsland> islands;
    const auto map = detail::withTransientIslands (base, transients, (double) half, islands);

    // The synthesis windows overlap-add to a sum that depends only on the output position modulo the hop;
    // it is computed once per residue and divided out.
    const auto window = hannWindow<double> (N);
    std::vector<double> norm ((std::size_t) hop, 0.0);
    for (int r = 0; r < hop; ++r)
        for (int64_t j = -(int64_t) half / hop - 2; j <= (int64_t) half / hop + 2; ++j)
        {
            const int64_t i = r + j * hop + half;
            if (i >= 0 && i < N)
                norm[(std::size_t) r] += window[(std::size_t) i] * window[(std::size_t) i];
        }

    const Fft<double> fft (N);
    std::vector<std::vector<std::complex<double>>> spec (numChannels, std::vector<std::complex<double>> ((std::size_t) N));
    std::vector<std::vector<std::complex<double>>> prev (numChannels, std::vector<std::complex<double>> ((std::size_t) N));
    std::vector<std::complex<double>> work ((std::size_t) N);
    // The last synthesised spectrum of each channel: the phase history is per channel, so which channel leads a bin may
    // change from frame to frame without a phase jump.
    std::vector<std::vector<std::complex<double>>> last (numChannels, std::vector<std::complex<double>> ((std::size_t) bins));
    std::vector<std::complex<double>> rotation ((std::size_t) bins);
    std::vector<double> mag ((std::size_t) bins, 0.0);
    std::vector<std::size_t> loudest ((std::size_t) bins, 0);
    std::vector<int> peakOf ((std::size_t) bins, -1);
    std::vector<int> peaks;
    peaks.reserve ((std::size_t) bins);

    // The windowed frame centred on `centre` (its middle sample is index half).
    const auto analyse = [&] (std::size_t c, int64_t centre, std::vector<std::complex<double>>& dest)
    {
        for (int i = 0; i < N; ++i)
            dest[(std::size_t) i] = std::complex<double> (sample (c, centre - half + i) * window[(std::size_t) i], 0.0);
        fft.transform (dest.data(), false);
    };

    const Fft<double> wide (2 * N);
    const int reach = N / 4, written = N - hop; // `written`: how much of a frame the frames before it have added to
    std::vector<std::complex<double>> before ((std::size_t) (2 * N)), read ((std::size_t) (2 * N)), match ((std::size_t) (2 * N));
    std::vector<double> energy ((std::size_t) (2 * reach + 1));

    // The input position at most `furthest` (up to `reach`) from `ta`, and from `from` to `to`, whose frame is most like what the output already holds around `ts` (their
    // normalised correlation, summed over the channels). Of equals, and over silence, the nearest to `ta`.
    const auto aligned = [&] (int64_t ts, int64_t ta, int64_t furthest, double from, double to) -> int64_t
    {
        std::fill (match.begin(), match.end(), std::complex<double>());
        std::fill (energy.begin(), energy.end(), 0.0);
        for (std::size_t c = 0; c < numChannels; ++c)
        {
            for (int i = 0; i < 2 * N; ++i)
            {
                const int64_t n = ts - half + i;
                before[(std::size_t) i] = i < written && n >= 0 && n < outLength ? (double) out[c][(std::size_t) n] : 0.0;
                read[(std::size_t) i] = i < written + 2 * reach ? sample (c, ta - half - reach + i) : 0.0;
            }
            double sum = 0.0;
            for (int i = 0; i < written; ++i)
                sum += std::norm (read[(std::size_t) i]);
            for (int d = 0; d <= 2 * reach; ++d)
            {
                energy[(std::size_t) d] += sum;
                sum += std::norm (read[(std::size_t) (d + written)]) - std::norm (read[(std::size_t) d]);
            }
            wide.transform (before.data(), false);
            wide.transform (read.data(), false);
            for (std::size_t i = 0; i < match.size(); ++i)
                match[i] += read[i] * std::conj (before[i]);
        }
        wide.transform (match.data(), true);

        const auto likeness = [&] (int d)
        {
            const double e = energy[(std::size_t) d];
            // a little less for a place further off, so that a steady sound does not wander
            return e > 1e-9 ? match[(std::size_t) d].real() / std::sqrt (e) * (1.0 - 0.05 * std::abs (d - reach) / reach) : 0.0;
        };
        int best = reach;
        for (int d = reach - (int) furthest; d <= reach + (int) furthest; ++d)
            if (const auto at = (double) (ta + d - reach); at >= from && at <= to && likeness (d) > likeness (best))
                best = d;
        return ta + best - reach;
    };

    // Frames whose window reaches the output, with one spare frame at each end.
    const int64_t kLo = -(int64_t) half / hop - 2;
    const int64_t kHi = (outLength + half) / hop + 2;
    bool first = true;
    int64_t offset = 0;         // how far from its place the last frame was read
    std::size_t nextIsland = 0; // the first island that does not end before this frame
    for (int64_t k = kLo; k <= kHi; ++k)
    {
        const int64_t ts = k * hop;
        // A frame near a transient takes its analysis phase unchanged, so the attack is not smeared by the phase
        // of the frames before it. The first frame has no earlier phase to continue.
        while (nextIsland < islands.size() && islands[nextIsland].centre + islands[nextIsland].halfWidth <= (double) ts)
            ++nextIsland; // the islands are in order
        const bool reset = first || (nextIsland < islands.size() && (double) ts > islands[nextIsland].centre - islands[nextIsland].halfWidth);
        first = false;

        const int64_t place = (int64_t) std::llround (unmapPosition (map, (double) ts));
        // A frame between two transients is not read across either, or an attack would be heard early or twice.
        const double from = nextIsland > 0 ? islands[nextIsland - 1].in + islands[nextIsland - 1].halfWidth : -1.0e18;
        const double to = nextIsland < islands.size() ? islands[nextIsland].in - islands[nextIsland].halfWidth : 1.0e18;
        // Where the map runs at the input's own speed the frames go back to their exact place, a quarter of a hop at a time.
        const double speed = (unmapPosition (map, (double) (ts + hop)) - unmapPosition (map, (double) (ts - hop))) / (2.0 * hop);
        const auto useful = (int64_t) std::min ((double) reach, 50.0 * hop * std::abs (speed - 1.0));
        const int64_t ta = reset ? place : aligned (ts, place, std::min<int64_t> (reach, std::max (useful, std::abs (offset) - std::max (1, hop / 4))), from, to);
        offset = ta - place;
        const bool settling = useful == 0 && offset == 0; // and there each phase turns back to the input's own, so that it ends as a copy
        for (std::size_t c = 0; c < numChannels; ++c)
        {
            analyse (c, ta, spec[c]);
            analyse (c, ta - hop, prev[c]);
        }

        // Peaks come from the sum of the magnitudes, so a silent mono sum (out of phase channels) still has them.
        // The loudest channel of a bin leads its phase, and the one rotation turns every channel.
        for (int b = 0; b < bins; ++b)
        {
            double total = 0.0, best = -1.0;
            std::size_t bestChannel = 0;
            for (std::size_t c = 0; c < numChannels; ++c)
            {
                const double a = std::abs (spec[c][(std::size_t) b]);
                total += a;
                if (a > best)
                {
                    best = a;
                    bestChannel = c;
                }
            }
            mag[(std::size_t) b] = total;
            loudest[(std::size_t) b] = bestChannel;
        }

        peaks.clear();
        for (int b = 0; b < bins; ++b)
        {
            if (mag[(std::size_t) b] <= 0.0)
                continue;
            bool isPeak = true;
            for (int j = std::max (0, b - 2); j <= std::min (bins - 1, b + 2) && isPeak; ++j)
                isPeak = mag[(std::size_t) j] <= mag[(std::size_t) b];
            if (isPeak)
                peaks.push_back (b);
        }

        // Every bin belongs to its nearest peak; the peaks are sorted, so the owner only moves forward.
        std::size_t owner = 0;
        for (int b = 0; b < bins; ++b)
        {
            if (peaks.empty())
            {
                peakOf[(std::size_t) b] = -1;
                continue;
            }
            while (owner + 1 < peaks.size() && std::abs (peaks[owner + 1] - b) < std::abs (peaks[owner] - b))
                ++owner;
            peakOf[(std::size_t) b] = peaks[owner];
        }

        // A peak's rotation is the phase its leading channel had in the last synthesis frame, less the analysis phase
        // one hop before this frame: the output then advances by exactly what the input advances over one hop.
        for (const int p : peaks)
        {
            const auto bin = (std::size_t) p;
            std::complex<double> turn (1.0, 0.0);
            if (! reset)
            {
                const std::size_t c = loudest[bin];
                const std::complex<double> z = last[c][bin] * std::conj (prev[c][bin]);
                const double size = std::abs (z);
                if (size > 0.0)
                    turn = z / size;
                if (settling)
                {
                    // A tone bends by 10 cents meanwhile, whatever its pitch: a low one takes a second or two.
                    constexpr double kBend = 0.0058;
                    const double step = std::min (detail::kPi / 8.0, kBend * 2.0 * detail::kPi * std::max (1, p) * hop / N);
                    const double angle = std::arg (turn);
                    turn = std::polar (1.0, angle - std::clamp (angle, -step, step));
                }
            }
            rotation[bin] = turn;
        }

        for (std::size_t c = 0; c < numChannels; ++c)
        {
            for (int b = 0; b < bins; ++b)
            {
                const int p = peakOf[(std::size_t) b];
                work[(std::size_t) b] = p >= 0 ? spec[c][(std::size_t) b] * rotation[(std::size_t) p] : spec[c][(std::size_t) b];
                last[c][(std::size_t) b] = work[(std::size_t) b];
            }
            for (int b = 1; b < half; ++b)
                work[(std::size_t) (N - b)] = std::conj (work[(std::size_t) b]);
            fft.transform (work.data(), true);
            for (int i = 0; i < N; ++i)
            {
                const int64_t n = ts - half + i;
                if (n >= 0 && n < outLength)
                    out[c][(std::size_t) n] += (float) (work[(std::size_t) i].real() * window[(std::size_t) i] / N);
            }
        }
    }

    for (std::size_t c = 0; c < numChannels; ++c)
        for (int64_t n = 0; n < outLength; ++n)
        {
            const double g = norm[(std::size_t) (n % hop)];
            out[c][(std::size_t) n] = g > 1e-12 ? (float) (out[c][(std::size_t) n] / g) : 0.0f;
        }
    return out;
}

// Windowed sinc resampling: output n is the input at position n * factor. Cutoff min(1, 1 / factor) so a
// faster read does not alias. At least 32 taps; the kernel is normalised to unity gain at DC.
inline std::vector<std::vector<float>> resampleByFactor (const std::vector<const float*>& channels, int64_t inLength,
    double factor, int64_t outLength)
{
    std::vector<std::vector<float>> out (channels.size(), std::vector<float> ((std::size_t) std::max<int64_t> (0, outLength), 0.0f));
    if (channels.empty() || outLength <= 0 || inLength <= 0 || ! (factor >= 1.0 / 64.0 && factor <= 64.0))
        return out;

    const double cutoff = std::min (1.0, 1.0 / factor);
    const int half = std::max (16, (int) std::ceil (16.0 / cutoff));
    std::vector<double> weights ((std::size_t) (2 * half));
    for (int64_t n = 0; n < outLength; ++n)
    {
        const double pos = (double) n * factor;
        const int64_t first = (int64_t) std::floor (pos) - half + 1;
        double sum = 0.0;
        for (int k = 0; k < 2 * half; ++k)
        {
            const double x = pos - (double) (first + k);
            const double a = x / half;
            const double blackman = 0.42 + 0.5 * std::cos (detail::kPi * a) + 0.08 * std::cos (2.0 * detail::kPi * a);
            const double t = cutoff * x;
            const double sinc = std::abs (t) < 1e-12 ? 1.0 : std::sin (detail::kPi * t) / (detail::kPi * t);
            weights[(std::size_t) k] = cutoff * sinc * blackman;
            sum += weights[(std::size_t) k];
        }
        for (std::size_t c = 0; c < channels.size(); ++c)
        {
            double acc = 0.0;
            for (int k = 0; k < 2 * half; ++k)
            {
                const int64_t idx = first + k;
                if (idx >= 0 && idx < inLength)
                    acc += weights[(std::size_t) k] * (double) detail::finiteOrZero (channels[c][idx]);
            }
            out[c][(std::size_t) n] = sum != 0.0 ? (float) (acc / sum) : 0.0f;
        }
    }
    return out;
}

// Pitch shift by `semitones` at the length of the map: stretch to outLength * f, then read it at f.
// Zero semitones is the plain stretch.
inline std::vector<std::vector<float>> stretchAndShift (const std::vector<const float*>& channels, int64_t inLength,
    const std::vector<WarpAnchor>& map, const std::vector<int64_t>& transients, double semitones, const StretchSettings& settings)
{
    const std::vector<WarpAnchor> base = map.size() >= 2 ? map : uniformMap (inLength, inLength);
    if (semitones == 0.0)
        return timeStretch (channels, inLength, base, transients, settings);

    // Four octaves either way is as far as this goes: anything else (or no number) gives empty channels.
    if (! (std::abs (semitones) <= 48.0) || ! detail::usableMap (base))
        return std::vector<std::vector<float>> (channels.size());
    const int64_t outLength = (int64_t) std::llround (base.back().out);
    const double factor = std::pow (2.0, semitones / 12.0);
    std::vector<WarpAnchor> scaled (base);
    for (auto& a : scaled)
        a.out *= factor;
    const auto stretched = timeStretch (channels, inLength, scaled, transients, settings);
    if (stretched.empty())
        return {};

    std::vector<const float*> pointers;
    for (const auto& ch : stretched)
        pointers.push_back (ch.data());
    return resampleByFactor (pointers, (int64_t) stretched[0].size(), factor, outLength);
}
}
