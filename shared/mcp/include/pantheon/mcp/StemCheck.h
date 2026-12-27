// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Finding.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <pantheon/dsp/Biquad.h>
#include <pantheon/dsp/Fft.h>
#include <pantheon/dsp/TruePeak.h>

// Measures one stem and finds what is wrong with it as a file: clipping, clicks, dropouts, a dead or inverted channel, hum, DC and the like; and,
// between the stems of a song, copies, inverted copies, delayed copies and files that do not fit together. Plain C++, no JUCE.
namespace pmcp
{
struct Audio
{
    std::vector<std::vector<float>> channels;
    double rate = 0.0;
    int bits = 0;           // of the file, 0: not known
    bool isFloat = false;

    size_t size() const { return channels.empty() ? 0 : channels[0].size(); }
    double seconds() const { return rate > 0.0 ? (double) size() / rate : 0.0; }
};

struct Level
{
    double peakDb = -200.0, truePeakDb = -200.0, rmsDb = -200.0, lufs = -200.0, correlation = 1.0; // -200: silence, or too short to have one
    double firstSound = -1.0, lastSound = -1.0;                                                     // seconds, over -60 dBFS; -1: never
};

inline double toDb (double gain) { return gain > 1e-10 ? 20.0 * std::log10 (gain) : -200.0; }

namespace stem
{
// the thresholds, in one place: `stemChecks()` tells them to the agent
inline constexpr double kSilentPeak = 1e-4;       // -80 dBFS
inline constexpr double kQuietPeak = 0.01;        // -40 dBFS
inline constexpr double kDcOffset = 0.005;        // -46 dBFS
inline constexpr double kEdgeSample = 0.02;       // -34 dBFS: a file that starts or ends there was cut inside a sound
inline constexpr double kFlatLevel = 0.05;        // -26 dBFS: under it, coarse steps look like flat tops
inline constexpr double kClickRatio = 15.0;       // times the sharpness of the 30 ms on each side
inline constexpr double kClickSize = 0.05;
inline constexpr double kDropoutMin = 0.001, kDropoutMax = 0.5; // seconds of exact silence
inline constexpr double kDropoutEdge = 0.003;     // the sample it breaks off at
inline constexpr double kCopyCorrelation = 0.99, kDelayedCorrelation = 0.95;
inline constexpr double kMaxDelay = 0.05;         // seconds

inline double rmsOf (const std::vector<float>& x, size_t from, size_t to)
{
    double sum = 0.0;
    to = std::min (to, x.size());
    for (size_t i = from; i < to; ++i)
        sum += (double) x[i] * x[i];
    return to > from ? std::sqrt (sum / (double) (to - from)) : 0.0;
}
inline double peakOf (const std::vector<float>& x)
{
    double p = 0.0;
    for (const float v : x)
        p = std::max (p, std::fabs ((double) v));
    return p;
}
} // namespace stem

// Integrated loudness (ITU-R BS.1770: K-weighting, 400 ms blocks, gated at -70 LUFS and 10 LU under the mean). A mono file counts on both sides, as it is played.
inline double integratedLufs (const Audio& a)
{
    const size_t hop = (size_t) std::llround (0.1 * a.rate);
    if (hop == 0 || a.size() < 4 * hop || a.channels.empty())
        return -200.0;
    std::vector<double> power (a.size() / hop, 0.0); // per 100 ms
    const size_t used = std::min<size_t> (a.channels.size(), 2);
    for (size_t c = 0; c < used; ++c)
    {
        pdsp::Biquad shelf, highpass;
        {
            const double k = std::tan (M_PI * 1681.974450955533 / a.rate), q = 0.7071752369554196, vh = std::pow (10.0, 3.999843853973347 / 20.0), vb = std::pow (vh, 0.4996667741545416);
            shelf.set (vh + vb * k / q + k * k, 2.0 * (k * k - vh), vh - vb * k / q + k * k, 1.0 + k / q + k * k, 2.0 * (k * k - 1.0), 1.0 - k / q + k * k);
        }
        {
            const double k = std::tan (M_PI * 38.13547087602444 / a.rate), q = 0.5003270373238773;
            highpass.set (1.0, -2.0, 1.0, 1.0 + k / q + k * k, 2.0 * (k * k - 1.0), 1.0 - k / q + k * k);
        }
        for (size_t i = 0; i < power.size() * hop; ++i)
        {
            const double y = highpass.process (shelf.process ((double) a.channels[c][i]));
            power[i / hop] += y * y * (used == 1 ? 2.0 : 1.0) / (double) hop;
        }
    }
    const auto gatedMean = [&power] (double overLufs)
    {
        double sum = 0.0;
        int n = 0;
        for (size_t i = 0; i + 4 <= power.size(); ++i)
        {
            const double p = 0.25 * (power[i] + power[i + 1] + power[i + 2] + power[i + 3]);
            if (p > 1e-14 && -0.691 + 10.0 * std::log10 (p) > overLufs) { sum += p; ++n; }
        }
        return n > 0 ? -0.691 + 10.0 * std::log10 (sum / n) : -200.0;
    };
    const double loose = gatedMean (-70.0);
    return loose <= -200.0 ? loose : gatedMean (std::max (-70.0, loose - 10.0));
}

inline Level measure (const Audio& a)
{
    Level l;
    double peak = 0.0, energy = 0.0;
    for (const auto& c : a.channels)
    {
        peak = std::max (peak, stem::peakOf (c));
        const double r = stem::rmsOf (c, 0, c.size());
        energy += r * r;
    }
    l.peakDb = toDb (peak);
    if (peak <= 0.0)
        return l;
    l.rmsDb = toDb (std::sqrt (energy / (double) a.channels.size()));
    l.lufs = integratedLufs (a);

    double truePeak = peak;
    for (const auto& c : a.channels)
    {
        pdsp::TruePeakReader reader;
        constexpr size_t block = 256;
        double before = 0.0;
        for (size_t at = 0; at < c.size() + block; at += block)
        {
            // Points between samples are read only near samples that come within 6 dB of the peak: elsewhere they cannot reach it, and reading all of them takes most of the time.
            double here = 0.0;
            for (size_t i = at; i < std::min (at + block, c.size()); ++i)
                here = std::max (here, std::fabs ((double) c[i]));
            const bool between = std::max (here, before) > 0.5 * peak;
            before = here;
            for (size_t i = at; i < at + block; ++i)
                truePeak = std::max (truePeak, reader.push (i < c.size() ? (double) c[i] : 0.0, between));
        }
    }
    l.truePeakDb = toDb (truePeak);

    for (const auto& c : a.channels)
    {
        const auto loud = [] (float v) { return std::fabs (v) > 0.001f; };
        const auto first = std::find_if (c.begin(), c.end(), loud);
        if (first == c.end())
            continue;
        const double from = (double) (first - c.begin()) / a.rate, to = (double) (c.rend() - std::find_if (c.rbegin(), c.rend(), loud)) / a.rate;
        l.firstSound = l.firstSound < 0.0 ? from : std::min (l.firstSound, from);
        l.lastSound = std::max (l.lastSound, to);
    }
    if (a.channels.size() >= 2)
    {
        double lr = 0.0, ll = 0.0, rr = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            const double x = a.channels[0][i], y = a.channels[1][i];
            lr += x * y; ll += x * x; rr += y * y;
        }
        l.correlation = ll > 0.0 && rr > 0.0 ? lr / std::sqrt (ll * rr) : 0.0;
    }
    return l;
}

namespace stem
{
// Flat tops: runs of equal samples at the top of the wave, entered or left by a step a round top does not have.
inline void findClipping (const std::vector<float>& x, int channel, const Audio& a, double peak, std::vector<Finding>& out)
{
    if (a.bits > 0 && a.bits <= 8)
        return; // its steps are so coarse that every top is flat
    struct Run { size_t from, length; double level; };
    std::vector<Run> runs;
    for (size_t i = 1; i + 1 < x.size();)
    {
        const double level = std::fabs ((double) x[i]);
        size_t end = i + 1;
        while (end < x.size() && std::fabs (x[end] - x[i]) <= 2e-6f)
            ++end;
        if (level >= kFlatLevel && end - i >= 3 && end < x.size())
        {
            const double sign = x[i] > 0.0f ? 1.0 : -1.0, in = level - sign * x[i - 1], away = level - sign * x[end];
            if (in > 0.0 && away > 0.0 && std::max (in, away) >= 5e-4)
                runs.push_back ({ i, end - i, level });
        }
        i = end;
    }
    double top = 0.0;
    for (const auto& r : runs)
        top = std::max (top, r.level);
    if (top < 0.98 * peak)
        return;
    Finding f;
    f.kind = "clipping";
    f.count = 0;
    size_t flat = 0, longest = 0;
    for (const auto& r : runs)
        if (r.level >= 0.99 * top)
        {
            ++f.count;
            flat += r.length;
            longest = std::max (longest, r.length);
            addPlace (f, { (double) r.from / a.rate, (double) (r.from + r.length) / a.rate, -1.0, channel });
        }
    if (f.count == 0 || (size_t) f.count * 2 < runs.size())
        return; // flat steps at every level: a sample-and-hold sound, not a ceiling
    size_t sounding = 0;
    for (const float v : x)
        sounding += std::fabs (v) > 0.05 * peak ? 1u : 0u;
    f.value = (double) longest;
    f.unit = "samples, the longest flat top";
    if (flat * 4 > sounding)
    {
        f.kind = "flat_waveform";
        f.severity = top >= 0.98 ? Severity::warning : Severity::note; // at full scale it was hardly meant
        f.suspected = true;
        f.text = "More than a quarter of the sound sits flat at its top: a square wave, or a sound clipped beyond repair.";
    }
    else if (top >= 0.98)
    {
        f.severity = Severity::error;
        f.text = "The tops are cut flat at full scale: it was recorded or bounced too hot. Turning it down does not bring them back.";
    }
    else
    {
        f.severity = Severity::warning;
        f.suspected = true;
        f.text = "The tops are cut flat below full scale: it was clipped earlier and turned down after, or a clipper is meant.";
    }
    out.push_back (std::move (f));
}

struct Gap { size_t from, to; };
inline std::vector<Gap> findDropouts (const std::vector<float>& x, int channel, const Audio& a, std::vector<Finding>& out)
{
    std::vector<Gap> gaps;
    const auto shortest = (size_t) (kDropoutMin * a.rate), most = (size_t) (kDropoutMax * a.rate), side = (size_t) (0.005 * a.rate);
    Finding f;
    f.kind = "dropout";
    f.count = 0;
    f.severity = Severity::warning;
    f.suspected = true;
    for (size_t i = 0; i < x.size();)
    {
        if (std::fabs (x[i]) > 1e-7f) { ++i; continue; }
        size_t end = i;
        while (end < x.size() && std::fabs (x[end]) <= 1e-7f)
            ++end;
        const size_t length = end - i;
        if (length >= std::max<size_t> (shortest, 2) && length <= most && i >= side && end + side <= x.size() && std::fabs (x[i - 1]) > kDropoutEdge
            && rmsOf (x, i - side, i) > kDropoutEdge && rmsOf (x, end, end + side) > kDropoutEdge)
        {
            gaps.push_back ({ i, end });
            ++f.count;
            f.value = std::max (f.value, 1000.0 * (double) length / a.rate);
            addPlace (f, { (double) i / a.rate, (double) end / a.rate, -1.0, channel });
        }
        i = end;
    }
    if (f.count > 0)
    {
        f.unit = "ms, the longest";
        f.text = "The sound breaks off to exact silence and comes back: a dropout of the recording, or a hard gate or chop that is meant.";
        out.push_back (std::move (f));
    }
    return gaps;
}

// One step or spike that is far sharper than what is on both sides of it. A drum's attack is not one: what follows it is sharp too.
inline void findClicks (const std::vector<float>& x, int channel, const Audio& a, const std::vector<Gap>& gaps, std::vector<Finding>& out)
{
    const size_t n = x.size(), window = (size_t) (0.03 * a.rate), skip = 4;
    if (n < 2 * window + 16)
        return;
    std::vector<double> sum (n + 1, 0.0); // of the squared second difference
    const auto bend = [&x] (size_t i) { return i >= 2 ? (double) x[i] - 2.0 * x[i - 1] + x[i - 2] : 0.0; };
    for (size_t i = 0; i < n; ++i)
        sum[i + 1] = sum[i] + bend (i) * bend (i);
    const auto rms = [&sum, n] (size_t from, size_t to) { to = std::min (to, n); return to > from ? std::sqrt (std::max (0.0, sum[to] - sum[from]) / (double) (to - from)) : 0.0; };
    std::vector<size_t> at;
    double worst = 0.0;
    for (size_t i = window + skip; i + window + skip < n; ++i)
    {
        const double b = std::fabs (bend (i));
        if (b < kClickSize)
            continue;
        const double around = std::max ({ rms (i - window - skip, i - skip), rms (i + skip + 1, i + skip + 1 + window), 1e-4 });
        if (b < kClickRatio * around)
            continue;
        const auto margin = (size_t) (0.002 * a.rate);
        if (std::any_of (gaps.begin(), gaps.end(), [&] (const Gap& g) { return i + margin >= g.from && i <= g.to + margin; }))
            continue; // told as a dropout already
        if (! at.empty() && i - at.back() < (size_t) (0.005 * a.rate))
            continue;
        at.push_back (i);
        worst = std::max (worst, b);
    }
    // the edges of a low saw or pulse wave come at an even distance
    size_t even = 0;
    for (size_t i = 2; i < at.size(); ++i)
    {
        const double p = (double) (at[i] - at[i - 1]), q = (double) (at[i - 1] - at[i - 2]);
        even += std::fabs (p - q) < 0.05 * q ? 1u : 0u;
    }
    if (at.empty() || (at.size() >= 8 && even * 2 > at.size()))
        return;
    Finding f;
    f.kind = "click";
    f.severity = Severity::warning;
    f.suspected = true;
    f.count = (int) at.size();
    for (const auto i : at)
        addPlace (f, { (double) i / a.rate, -1.0, -1.0, channel });
    f.value = std::round (100.0 * worst) / 100.0;
    f.unit = "full scale, the sharpest jump";
    f.text = "A jump of one or two samples in a smooth stretch: an edit without a crossfade, a digital click, or a very short percussive sound.";
    out.push_back (std::move (f));
}

// The power of a sine at `hz` in one second from `from`, seen through a Hann window (2 Hz to its first zero).
inline double tonePower (const std::vector<float>& x, size_t from, size_t length, double rate, double hz)
{
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < length; ++i)
    {
        const double w = 1.0 - std::cos (2.0 * M_PI * (double) i / (double) length), p = 2.0 * M_PI * hz * (double) i / rate;
        re += w * x[from + i] * std::cos (p);
        im += w * x[from + i] * std::sin (p);
    }
    const double n = (double) length;
    return 2.0 * (re * re + im * im) / (n * n);
}

// Mains hum, looked for where nothing plays: the quietest seconds, when they are well under the loud ones.
inline void findHum (const std::vector<float>& x, int channel, const Audio& a, std::vector<Finding>& out)
{
    const size_t second = (size_t) a.rate;
    std::vector<std::pair<double, size_t>> windows;
    double loudest = 0.0;
    for (size_t at = 0; at + second <= x.size(); at += second)
    {
        const double r = rmsOf (x, at, at + second);
        loudest = std::max (loudest, r);
        size_t zeros = 0;
        for (size_t i = at; i < at + second; ++i)
            zeros += std::fabs (x[i]) <= 1e-7f ? 1u : 0u;
        if (r > 1e-5 && zeros * 100 < second)
            windows.push_back ({ r, at });
    }
    std::sort (windows.begin(), windows.end());
    for (const double mains : { 50.0, 60.0 })
    {
        int seen = 0;
        double level = 0.0;
        size_t where = 0;
        for (size_t w = 0; w < std::min<size_t> (3, windows.size()); ++w)
        {
            const auto [r, at] = windows[w];
            if (r > 0.1 * loudest)
                break;
            const double total = r * r, base = tonePower (x, at, second, a.rate, mains);
            double tones = base;
            int partials = base > 0.02 * total ? 1u : 0u;
            bool centred = base > 1.5 * tonePower (x, at, second, a.rate, mains - 1.0) && base > 1.5 * tonePower (x, at, second, a.rate, mains + 1.0);
            for (int k = 2; k <= 5; ++k)
            {
                const double p = tonePower (x, at, second, a.rate, mains * k);
                tones += p;
                if (p > 0.02 * total)
                {
                    ++partials;
                    centred = centred || p > 1.5 * tonePower (x, at, second, a.rate, mains * k - 1.0);
                }
            }
            if (centred && tones > 0.5 * total && (partials >= 2 || base > 0.8 * total))
            {
                if (seen++ == 0) where = at;
                level = std::max (level, std::sqrt (tones));
            }
        }
        if (seen >= 2)
        {
            Finding f;
            f.kind = "hum";
            f.severity = Severity::warning;
            f.suspected = true;
            f.value = std::round (10.0 * toDb (level)) / 10.0;
            f.unit = "dBFS";
            f.text = std::to_string ((int) mains) + " Hz mains hum in the quiet passages.";
            addPlace (f, { (double) where / a.rate, (double) (where + second) / a.rate, -1.0, channel });
            out.push_back (std::move (f));
            return;
        }
    }
}
} // namespace stem

// A fault that is in both sides is told once, with the places of both.
inline std::vector<Finding> joined (const std::vector<Finding>& found)
{
    std::vector<Finding> out;
    for (const auto& f : found)
    {
        const auto same = std::find_if (out.begin(), out.end(), [&f] (const Finding& o) { return o.kind == f.kind; });
        if (same == out.end()) { out.push_back (f); continue; }
        same->count += f.count;
        if (std::fabs (f.value) > std::fabs (same->value)) same->value = f.value;
        same->places.insert (same->places.end(), f.places.begin(), f.places.end());
        std::stable_sort (same->places.begin(), same->places.end(), [] (const Place& a, const Place& b) { return a.seconds < b.seconds; });
        if (same->places.size() > kPlacesListed) same->places.resize (kPlacesListed);
    }
    return out;
}

// Everything that is wrong with one stem on its own. Not-a-number samples are counted and replaced in `a` by the sample before, so that everything
// after can be measured and the hole is not told again as a click.
inline std::vector<Finding> checkStem (Audio& a)
{
    using namespace stem;
    std::vector<Finding> out;
    const auto simple = [&out] (const char* kind, Severity s, bool suspected, std::string text, double value = 0.0, const char* unit = "")
    { Finding f; f.kind = kind; f.severity = s; f.suspected = suspected; f.text = std::move (text); f.value = value; f.unit = unit; out.push_back (std::move (f)); };
    const auto round1 = [] (double v) { return std::round (10.0 * v) / 10.0; };
    if (a.size() == 0)
    {
        simple ("empty", Severity::error, false, "The file holds no audio at all.");
        return out;
    }
    {
        Finding f;
        f.kind = "not_a_number";
        f.severity = Severity::error;
        f.count = 0;
        f.text = "Samples that are not numbers (NaN or infinity): a plugin or a converter broke. They were passed over here; other programs may go silent.";
        for (size_t c = 0; c < a.channels.size(); ++c)
            for (size_t i = 0; i < a.channels[c].size(); ++i)
                if (! std::isfinite (a.channels[c][i]))
                {
                    a.channels[c][i] = i > 0 ? a.channels[c][i - 1] : 0.0f;
                    ++f.count;
                    addPlace (f, { (double) i / a.rate, -1.0, -1.0, (int) c });
                }
        if (f.count > 0)
            out.push_back (std::move (f));
    }
    std::vector<double> peaks;
    for (const auto& c : a.channels)
        peaks.push_back (peakOf (c));
    const double peak = *std::max_element (peaks.begin(), peaks.end());
    if (peak < kSilentPeak)
    {
        simple ("silent", Severity::error, false, "Nothing in the file is louder than -80 dBFS: an empty export, a muted track or the wrong file.", round1 (toDb (peak)), "dBFS peak");
        return out;
    }
    if (peak < kQuietPeak)
        simple ("very_quiet", Severity::warning, false, "The loudest sample is under -40 dBFS: a wrong gain, or only noise.", round1 (toDb (peak)), "dBFS peak");
    if (peak > 1.0)
        simple ("over_full_scale", Severity::warning, false, "Samples over full scale. This float file holds them, but they are cut off as soon as it is saved with 16 or 24 bits or played: turn it down first.", round1 (toDb (peak)), "dBFS peak");

    const bool copies = a.channels.size() == 2 && a.channels[0] == a.channels[1];
    for (size_t c = 0; c < (copies ? 1 : a.channels.size()); ++c)
    {
        const auto& x = a.channels[c];
        const int channel = a.channels.size() > 1 && ! copies ? (int) c : -1;
        if (peaks[c] < kSilentPeak)
            continue;
        findClipping (x, channel, a, peaks[c], out);
        double mean = 0.0;
        for (const float v : x)
            mean += v;
        mean /= (double) x.size();
        if (std::fabs (mean) >= kDcOffset)
        {
            simple ("dc_offset", Severity::warning, false, "The wave does not swing around zero: it wastes headroom and clicks at every cut. A high-pass at 20 Hz takes it out.", std::round (10000.0 * mean) / 10000.0, "full scale");
            addPlace (out.back(), { -1.0, -1.0, -1.0, channel });
        }
        findClicks (x, channel, a, findDropouts (x, channel, a, out), out);
        if (std::fabs (x.front()) > kEdgeSample)
        {
            simple ("starts_mid_sound", Severity::warning, false, "The first sample is already loud: the start was cut off, and it clicks. Fade it in or export it again from earlier.", round1 (toDb (std::fabs (x.front()))), "dBFS");
            addPlace (out.back(), { 0.0, -1.0, -1.0, channel });
        }
        if (std::fabs (x.back()) > kEdgeSample)
        {
            simple ("ends_mid_sound", Severity::warning, false, "The last sample is still loud: the end was cut off, and it clicks. Fade it out or export it again with its tail.", round1 (toDb (std::fabs (x.back()))), "dBFS");
            addPlace (out.back(), { a.seconds(), -1.0, -1.0, channel });
        }
        findHum (x, channel, a, out);
    }
    if (a.channels.size() == 2)
    {
        const double left = rmsOf (a.channels[0], 0, a.size()), right = rmsOf (a.channels[1], 0, a.size()), apart = toDb (left) - toDb (right);
        if (std::min (peaks[0], peaks[1]) < kSilentPeak && peak > 0.003)
        {
            simple ("dead_channel", Severity::error, false, std::string (peaks[0] < peaks[1] ? "The left" : "The right") + " channel is silent and the other is not: a mono recording on a stereo track, or a broken cable or export.");
            addPlace (out.back(), { -1.0, -1.0, -1.0, peaks[0] < peaks[1] ? 0 : 1 });
        }
        else if (copies)
            simple ("dual_mono", Severity::note, false, "Left and right are the same, sample for sample: a mono sound in a stereo file.");
        else
        {
            double lr = 0.0;
            for (size_t i = 0; i < a.size(); ++i)
                lr += (double) a.channels[0][i] * a.channels[1][i];
            const double correlation = lr / std::max (1e-20, left * right * (double) a.size()), shown = std::round (100.0 * correlation) / 100.0;
            if (correlation < -0.9)
                simple ("inverted_channel", Severity::error, false, "One channel is the other upside down: in mono the sound disappears. Flip the polarity of one side.", shown, "correlation");
            else if (correlation < -0.3)
                simple ("out_of_phase", Severity::warning, true, "Left and right work against each other: in mono much of the sound is lost. Very wide effects do this too.", shown, "correlation");
            if (std::fabs (apart) > 6.0)
                simple ("unbalanced", Severity::note, true, std::string (apart > 0.0 ? "The left" : "The right") + " channel is much louder: panned on purpose, or a wrong gain.", round1 (std::fabs (apart)), "dB");
        }
    }
    return joined (out);
}

// What the stems of one song do to each other. Add each one, then ask `between`.
class StemSet
{
public:
    void add (const Audio& a)
    {
        Entry e;
        e.rate = a.rate;
        e.seconds = a.seconds();
        const size_t n = a.size();
        std::vector<float> mono (n, 0.0f);
        for (const auto& c : a.channels)
            for (size_t i = 0; i < n; ++i)
                mono[i] += c[i];
        if (! a.channels.empty() && stem::rmsOf (mono, 0, n) < 0.05 * stem::rmsOf (a.channels[0], 0, n))
            mono = a.channels[0]; // the two sides cancel each other
        // two stems are compared at about 8 kHz: enough for hats, little enough for a whole song of stems
        const size_t factor = std::max<size_t> (1, (size_t) std::llround (a.rate / 8000.0));
        e.smallRate = a.rate / (double) factor;
        e.small.resize (n / factor);
        for (size_t i = 0; i < e.small.size(); ++i)
        {
            float s = 0.0f;
            for (size_t j = 0; j < factor; ++j)
                s += mono[i * factor + j];
            e.small[i] = s / (float) factor;
        }
        const size_t frame = (size_t) (0.1 * e.smallRate);
        for (size_t at = 0; frame > 0 && at + frame <= e.small.size(); at += frame)
            e.envelope.push_back (stem::rmsOf (e.small, at, at + frame));
        entries.push_back (std::move (e));
    }

    struct Result
    {
        Finding finding;
        int first = -1, second = -1; // -1: about one stem, or all of them
    };
    std::vector<Result> between() const
    {
        std::vector<Result> out;
        fit (out);
        for (size_t i = 0; i < entries.size(); ++i)
            for (size_t j = i + 1; j < entries.size(); ++j)
                compare ((int) i, (int) j, out);
        return out;
    }

private:
    struct Entry
    {
        double rate = 0.0, seconds = 0.0, smallRate = 0.0;
        std::vector<float> small;
        std::vector<double> envelope;
    };
    std::vector<Entry> entries;

    void fit (std::vector<Result>& out) const
    {
        if (entries.size() < 2)
            return;
        std::map<long long, int> rates, lengths; // how many stems have each
        for (const auto& e : entries)
        {
            ++rates[std::llround (e.rate)];
            ++lengths[std::llround (e.seconds * 20.0)]; // 50 ms
        }
        const auto most = [] (const std::map<long long, int>& m) { return std::max_element (m.begin(), m.end(), [] (const auto& x, const auto& y) { return x.second < y.second; })->first; };
        const auto rate = most (rates), length = most (lengths);
        for (size_t i = 0; i < entries.size(); ++i)
        {
            Finding f;
            if (std::llround (entries[i].rate) != rate)
            {
                f.kind = "sample_rate_differs";
                f.severity = Severity::error;
                f.value = entries[i].rate;
                f.unit = "Hz";
                f.text = "This stem has another sample rate than the rest (" + std::to_string (rate) + " Hz): placed without conversion it plays at the wrong speed and pitch.";
                out.push_back ({ f, (int) i, -1 });
            }
            if (std::llabs (std::llround (entries[i].seconds * 20.0) - length) > 1)
            {
                f = {};
                f.kind = "length_differs";
                f.severity = Severity::note;
                f.suspected = true;
                f.value = std::round (1000.0 * entries[i].seconds) / 1000.0;
                f.unit = "seconds";
                f.text = "This stem is not as long as most of the others (" + std::to_string ((double) length / 20.0).substr (0, 6) + " s): if they were exported to start together, check that it does.";
                out.push_back ({ f, (int) i, -1 });
            }
        }
    }

    void compare (int first, int second, std::vector<Result>& out) const
    {
        const auto& a = entries[(size_t) first];
        const auto& b = entries[(size_t) second];
        if (std::fabs (a.rate - b.rate) > 0.5)
            return;
        // the levels have to move together before the waves are compared
        const size_t frames = std::min (a.envelope.size(), b.envelope.size());
        double ab = 0.0, aa = 0.0, bb = 0.0, loud = 0.0;
        size_t centre = 0;
        for (size_t i = 0; i < frames; ++i)
        {
            const double p = a.envelope[i] * b.envelope[i];
            ab += p; aa += a.envelope[i] * a.envelope[i]; bb += b.envelope[i] * b.envelope[i];
            if (p > loud) { loud = p; centre = i; }
        }
        if (aa < 1e-8 || bb < 1e-8 || ab / std::sqrt (aa * bb) < 0.8)
            return;
        // ten seconds around the loudest place they share
        const size_t frame = (size_t) (0.1 * a.smallRate), length = std::min ({ (size_t) (10.0 * a.smallRate), a.small.size(), b.small.size() }), reach = (size_t) (stem::kMaxDelay * a.smallRate);
        const size_t middle = centre * frame, from = std::min (middle > length / 2 ? middle - length / 2 : 0, std::min (a.small.size(), b.small.size()) - length);
        size_t size = 2;
        while (size < length + 2 * reach)
            size *= 2;
        std::vector<std::complex<double>> x (size), y (size);
        double ea = 0.0, eb = 0.0;
        for (size_t i = 0; i < length; ++i)
        {
            x[i] = a.small[from + i];
            y[i] = b.small[from + i];
            ea += (double) a.small[from + i] * a.small[from + i];
            eb += (double) b.small[from + i] * b.small[from + i];
        }
        pdsp::Fft<double> fft ((int) size);
        fft.transform (x.data(), false);
        fft.transform (y.data(), false);
        for (size_t i = 0; i < size; ++i)
            x[i] = std::conj (x[i]) * y[i];
        fft.transform (x.data(), true);
        const double scale = 1.0 / ((double) size * std::sqrt (std::max (1e-20, ea * eb)));
        const double now = x[0].real() * scale;
        double best = 0.0;
        long long lag = 0;
        for (long long d = -(long long) reach; d <= (long long) reach; ++d)
        {
            const double c = x[(size_t) (d < 0 ? (long long) size + d : d)].real() * scale;
            if (std::fabs (c) > std::fabs (best)) { best = c; lag = d; }
        }
        Finding f;
        f.severity = Severity::warning;
        if (std::fabs (now) >= stem::kCopyCorrelation)
        {
            f.kind = now > 0.0 ? "same_sound" : "inverted_copy";
            f.severity = now > 0.0 ? Severity::warning : Severity::error;
            f.value = std::round (1000.0 * now) / 1000.0;
            f.unit = "correlation";
            f.text = now > 0.0 ? "Two stems hold the same sound (the level may differ): one was exported twice, or under the wrong name."
                               : "Two stems hold the same sound, one upside down: played together they cancel.";
        }
        else if (std::fabs (best) >= stem::kDelayedCorrelation && std::llabs (lag) >= 2)
        {
            f.kind = "delayed_copy";
            f.suspected = true;
            f.value = std::round (10000.0 * (double) lag / a.smallRate) / 10.0;
            f.unit = "ms the second one is late";
            f.text = std::string ("Two stems hold the same sound at slightly different times") + (best < 0.0 ? ", one upside down" : "") + ": together they sound hollow. Two microphones, or a latency that was not made up for.";
        }
        else
            return;
        addPlace (f, { (double) from / a.smallRate, (double) (from + length) / a.smallRate });
        out.push_back ({ std::move (f), first, second });
    }
};

// What was looked for, said with every answer: "nothing found" is worth no more than this list.
inline std::vector<std::string> stemChecks()
{
    return { "samples that are not numbers", "silence (peak under -80 dBFS) and a very low level (under -40 dBFS)", "samples over full scale", "tops cut flat for 3 samples or more (over -26 dBFS)", "DC offset of 0.005 or more",
             "clicks (15 times sharper than the 30 ms on each side)", "dropouts (1 to 500 ms of exact silence, broken off mid-wave)", "a start or end cut off inside a sound", "50 and 60 Hz hum, in stems with at least two quiet seconds",
             "a dead, inverted, copied or much louder channel", "between stems: sample rate, length, copies, inverted copies and copies up to 50 ms late" };
}
inline const char* stemNotChecked()
{
    return "Not looked for: noise and hiss, reverb and bleed, distortion without flat tops, wrong notes, bad takes, codec artefacts, timing against the song. Nobody has listened.";
}
} // namespace pmcp
