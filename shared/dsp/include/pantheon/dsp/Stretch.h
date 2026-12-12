// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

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
    int fftSize = 2048; // "high"; the fast setting is 1024 with a hop of 256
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

inline std::vector<double> hannWindow (int size)
{
    std::vector<double> w ((std::size_t) size);
    for (int i = 0; i < size; ++i)
        w[(std::size_t) i] = 0.5 - 0.5 * std::cos (2.0 * kPi * i / size);
    return w;
}

// Radix-2 complex FFT. Twiddles and the bit-reversal table are made once, so a frame allocates nothing.
// The inverse is not scaled: it returns N times the inverse transform.
class Fft
{
public:
    explicit Fft (int size)
        : n (size), rev ((std::size_t) size), twiddle ((std::size_t) size / 2)
    {
        int bits = 0;
        while ((1 << bits) < n)
            ++bits;
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b))
                    r |= 1 << (bits - 1 - b);
            rev[(std::size_t) i] = r;
        }
        for (int k = 0; k < n / 2; ++k)
            twiddle[(std::size_t) k] = std::polar (1.0, -2.0 * kPi * k / n);
    }

    void forward (std::complex<double>* x) const noexcept { transform (x, false); }
    void inverse (std::complex<double>* x) const noexcept { transform (x, true); }

private:
    void transform (std::complex<double>* x, bool inv) const noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            const int r = rev[(std::size_t) i];
            if (r > i)
                std::swap (x[i], x[r]);
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len / 2;
            const int step = n / len;
            for (int start = 0; start < n; start += len)
                for (int j = 0; j < half; ++j)
                {
                    std::complex<double> w = twiddle[(std::size_t) (j * step)];
                    if (inv)
                        w = std::conj (w);
                    const std::complex<double> a = x[start + j];
                    const std::complex<double> b = x[start + j + half] * w;
                    x[start + j] = a + b;
                    x[start + j + half] = a - b;
                }
        }
    }

    int n;
    std::vector<int> rev;
    std::vector<std::complex<double>> twiddle;
};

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
    double centre = 0.0;    // output position of the transient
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
        islands.push_back ({ M, h });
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

// Phase vocoder with rotation phase locking and transient reset. Offline: it allocates the output and the
// work buffers once per call, never per frame.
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
    const auto window = detail::hannWindow (N);
    std::vector<double> norm ((std::size_t) hop, 0.0);
    for (int r = 0; r < hop; ++r)
        for (int64_t j = -(int64_t) half / hop - 2; j <= (int64_t) half / hop + 2; ++j)
        {
            const int64_t i = r + j * hop + half;
            if (i >= 0 && i < N)
                norm[(std::size_t) r] += window[(std::size_t) i] * window[(std::size_t) i];
        }

    detail::Fft fft (N);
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
        fft.forward (dest.data());
    };

    // Frames whose window reaches the output, with one spare frame at each end.
    const int64_t kLo = -(int64_t) half / hop - 2;
    const int64_t kHi = (outLength + half) / hop + 2;
    bool first = true;
    for (int64_t k = kLo; k <= kHi; ++k)
    {
        const int64_t ts = k * hop;
        const int64_t ta = (int64_t) std::llround (unmapPosition (map, (double) ts));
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

        // A frame near a transient takes its analysis phase unchanged, so the attack is not smeared by the phase
        // of the frames before it. The first frame has no earlier phase to continue.
        bool reset = first;
        for (const auto& isl : islands)
            if (std::abs ((double) ts - isl.centre) < isl.halfWidth)
                reset = true;
        first = false;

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
            fft.inverse (work.data());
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
