// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Analyze.h"

#include <pantheon/dsp/KWeighting.h>
#include <pantheon/dsp/MusicBands.h>
#include <pantheon/dsp/Transients.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

// Listening for somebody who cannot hear: sound turned into a few numbers and the words a musician would use for them. Analyze.h answers
// "how does the whole song measure"; this file answers the questions a person settles by ear: how the song moves over time
// (arrangement), what key and chords it is in (harmony), what a single note sounds like (sound), what a plugin does to what passes through
// it (processor), and what changed between two versions once they are equally loud (compare). It knows nothing about the session or the
// server: ListenTools.h brings the audio here. Every number is rounded, because the reader pays for each digit.
namespace olympus::listen
{
using Audio = juce::AudioBuffer<float>;
constexpr double kSilenceDb = -120.0;

inline double toDb (double power) { return power > 1e-12 ? 10.0 * std::log10 (power) : kSilenceDb; }
inline double r1 (double v) { return std::isfinite (v) ? std::round (v * 10.0) / 10.0 + 0.0 : 0.0; }   // + 0.0: never -0
inline double r2 (double v) { return std::isfinite (v) ? std::round (v * 100.0) / 100.0 + 0.0 : 0.0; }
inline double r0 (double v) { return std::isfinite (v) ? std::round (v) + 0.0 : 0.0; }
inline float finite (float x) { return std::isfinite (x) ? x : 0.0f; }
// (juce::String (v, 0) would write every decimal there is)
inline juce::String num (double v, int places = 1) { return places <= 0 ? juce::String (std::llround (v)) : juce::String (v, places); }
inline juce::String signedDb (double v) { return (v >= 0.0 ? "+" : "") + num (v) + " dB"; }

inline juce::var object (std::initializer_list<std::pair<const char*, juce::var>> items)
{
    auto* o = new juce::DynamicObject();
    for (const auto& [k, v] : items) o->setProperty (k, v);
    return juce::var (o);
}
// The same answer with its numbers cut to what can be heard: two decimals, three below one.
inline juce::var shortNumbers (const juce::var& v)
{
    if (v.isDouble())
    {
        const double d = (double) v, places = std::abs (d) < 1.0 ? 1000.0 : 100.0;
        return std::isfinite (d) ? juce::var (std::round (d * places) / places) : v;
    }
    if (const auto* a = v.getArray())
    {
        juce::Array<juce::var> out;
        for (const auto& x : *a) out.add (shortNumbers (x));
        return out;
    }
    if (const auto* o = v.getDynamicObject())
    {
        auto* out = new juce::DynamicObject();
        for (const auto& p : o->getProperties()) out->setProperty (p.name, shortNumbers (p.value));
        return juce::var (out);
    }
    return v;
}
inline juce::var list (const juce::StringArray& s)
{
    juce::Array<juce::var> a;
    for (const auto& x : s) a.add (x);
    return a;
}

inline std::vector<float> monoOf (const Audio& a)
{
    std::vector<float> m ((size_t) a.getNumSamples(), 0.0f);
    const int chans = a.getNumChannels();
    for (int c = 0; c < chans; ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            m[(size_t) i] += finite (a.getSample (c, i)) / (float) chans;
    return m;
}

// A Hann-windowed power spectrum: power (centre sample) gives |X|^2 per bin, scaled so a full-scale sine reads 0.5 at its peak bin.
class Spectrum
{
public:
    explicit Spectrum (int orderToUse) : order (orderToUse), size (1 << orderToUse), fft (orderToUse), work ((size_t) size * 2), window ((size_t) size), bins ((size_t) size / 2 + 1)
    {
        for (int i = 0; i < size; ++i)
            window[(size_t) i] = 0.5f - 0.5f * (float) std::cos (juce::MathConstants<double>::twoPi * i / size);
    }

    const std::vector<double>& power (const float* x, juce::int64 length, juce::int64 start)
    {
        for (int i = 0; i < size; ++i)
        {
            const juce::int64 t = start + i;
            work[(size_t) i] = t >= 0 && t < length ? x[t] * window[(size_t) i] : 0.0f;
        }
        std::fill (work.begin() + size, work.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (work.data(), true);
        const double scale = 4.0 / (double) size;   // the Hann window's mean is one half, and a real sine is split over two bins
        for (int b = 0; b <= size / 2; ++b)
        {
            const double m = work[(size_t) b] * scale;
            bins[(size_t) b] = 0.5 * m * m;
        }
        return bins;
    }

    int order, size;

private:
    juce::dsp::FFT fft;
    std::vector<float> work, window;
    std::vector<double> bins;
};

// ---------------------------------------------------------------------------------------------------------------------------------------
// Arrangement: what each bar holds, where the song changes, and what a listener would notice.
// ---------------------------------------------------------------------------------------------------------------------------------------
using Bands = std::array<double, pdsp::bands::kCount>;

struct BarFeatures
{
    double lufs = kSilenceDb;
    Bands bandDb {};        // the level of each musical band
    double onsets = 0.0;    // attacks that start in the bar
    double widthDb = kSilenceDb;   // side against mid
};

// Loudness of each stretch between two edges, ungated: a quiet bar must read quiet.
inline std::vector<double> loudnessPerBar (const Audio& a, double rate, const std::vector<juce::int64>& edges)
{
    std::vector<double> sums (edges.size() > 1 ? edges.size() - 1 : 0, 0.0);
    for (int c = 0; c < a.getNumChannels(); ++c)
    {
        pdsp::KWeighting k;
        k.prepare (rate);
        const float* x = a.getReadPointer (c);
        size_t bar = 0;
        for (juce::int64 i = 0; i < a.getNumSamples() && ! sums.empty(); ++i)
        {
            while (bar + 1 < sums.size() && i >= edges[bar + 1]) ++bar;
            const double y = k.process ((double) finite (x[i]));
            if (i >= edges[bar] && i < edges[bar + 1]) sums[bar] += y * y;
        }
    }
    for (size_t b = 0; b < sums.size(); ++b)
    {
        const double p = sums[b] / (double) std::max<juce::int64> (1, edges[b + 1] - edges[b]);
        sums[b] = p > 1e-12 ? -0.691 + 10.0 * std::log10 (p) : kSilenceDb;
    }
    return sums;
}

inline std::vector<BarFeatures> barFeatures (const Audio& a, double rate, const std::vector<juce::int64>& edges)
{
    std::vector<BarFeatures> out (edges.size() > 1 ? edges.size() - 1 : 0);
    if (out.empty() || a.getNumSamples() == 0) return out;
    const auto loud = loudnessPerBar (a, rate, edges);
    const auto mono = monoOf (a);
    const juce::int64 n = (juce::int64) mono.size();
    const auto barAt = [&] (juce::int64 s) { return (size_t) (std::upper_bound (edges.begin(), edges.end(), s) - edges.begin()) - 1; };

    std::vector<Bands> power (out.size(), Bands {});
    std::vector<int> frames (out.size(), 0);
    Spectrum spec (12);
    for (juce::int64 s = 0; s < n; s += spec.size / 2)
    {
        if (s < edges.front() || s >= edges.back()) continue;
        const size_t bar = barAt (s);
        const auto& p = spec.power (mono.data(), n, s - spec.size / 2);
        for (int b = 1; b < spec.size / 2; ++b)
        {
            const double hz = b * rate / spec.size;
            if (hz >= 20.0 && hz < 20000.0) power[bar][(size_t) pdsp::bands::bandAt (hz)] += p[(size_t) b];
        }
        ++frames[bar];
    }

    std::vector<double> mid (out.size(), 0.0), side (out.size(), 0.0);
    if (a.getNumChannels() > 1)
        for (juce::int64 i = std::max<juce::int64> (0, edges.front()); i < std::min (n, edges.back()); ++i)
        {
            const size_t bar = barAt (i);
            const double l = finite (a.getSample (0, (int) i)), r = finite (a.getSample (1, (int) i));
            mid[bar] += (l + r) * (l + r);
            side[bar] += (l - r) * (l - r);
        }

    std::vector<const float*> chans { mono.data() };
    for (const auto t : pdsp::detectTransients (chans, n, rate))
        if (t >= edges.front() && t < edges.back()) out[barAt (t)].onsets += 1.0;

    for (size_t b = 0; b < out.size(); ++b)
    {
        out[b].lufs = loud[b];
        for (size_t k = 0; k < out[b].bandDb.size(); ++k)
            out[b].bandDb[k] = toDb (power[b][k] / (1.5 * std::max (1, frames[b])));   // 1.5: the Hann window's noise bandwidth
        out[b].widthDb = mid[b] > 0.0 ? toDb (side[b] / mid[b]) : kSilenceDb;
    }
    return out;
}

struct TrackBars
{
    juce::String name;
    std::vector<double> lufs;   // per bar
    std::vector<bool> playing;  // set by markPlaying
};

// A track plays in a bar when it is within 30 dB of its own loudest bar: a reverb tail or a noise floor is not an entrance.
inline void markPlaying (TrackBars& t)
{
    const double top = t.lufs.empty() ? kSilenceDb : *std::max_element (t.lufs.begin(), t.lufs.end());
    t.playing.assign (t.lufs.size(), false);
    for (size_t b = 0; b < t.lufs.size(); ++b)
        t.playing[b] = t.lufs[b] > -65.0 && t.lufs[b] > top - 30.0;
}

struct Section { int first = 0, last = 0; juce::String name; };   // bars from 0, last included

// The bars where the song changes: the four bars before are compared with the four after, in loudness, balance and who plays. A bar that is itself
// like the one before it is no edge, however different its neighbourhoods are, so two changes four bars apart do not hide each other.
inline std::vector<int> findChanges (const std::vector<BarFeatures>& bars, const std::vector<TrackBars>& tracks)
{
    const int n = (int) bars.size();
    const auto differs = [&] (int b, int k)
    {
        const auto meanOf = [&] (int from, auto&& value) { double s = 0.0; for (int i = 0; i < k; ++i) s += value (from + i); return s / k; };
        const auto step = [&] (auto&& value) { return std::abs (meanOf (b, value) - meanOf (b - k, value)); };
        const double loud = std::min (20.0, step ([&] (int i) { return std::max (-60.0, bars[(size_t) i].lufs); }));
        double balance = 0.0, players = 0.0;
        for (size_t c = 0; c < bars[0].bandDb.size(); ++c)
            balance += std::min (20.0, step ([&] (int i) { return std::max (-60.0, bars[(size_t) i].bandDb[c]); }));
        for (const auto& t : tracks) players += step ([&] (int i) { return t.playing[(size_t) i] ? 1.0 : 0.0; });
        return 0.5 * loud + 0.5 * balance / (double) bars[0].bandDb.size() + 2.5 * players;
    };
    std::vector<double> novelty ((size_t) n, 0.0);
    for (int b = 1; b < n; ++b)
    {
        // near the ends only a bar or two are left to compare, and one chord is not another section: those count for less
        const int k = std::min ({ 4, b, n - b });
        novelty[(size_t) b] = std::sqrt (k / 4.0) * differs (b, k) * (0.3 + 0.7 * std::min (1.0, differs (b, 1) / 1.5));
    }
    std::vector<int> found;
    for (int b = 1; b < n; ++b)
    {
        if (novelty[(size_t) b] < 1.8) continue;
        bool peak = true;
        for (int o = std::max (1, b - 3); o <= std::min (n - 1, b + 3) && peak; ++o)
            peak = o == b || novelty[(size_t) o] < novelty[(size_t) b] || (o > b && novelty[(size_t) o] <= novelty[(size_t) b]);
        if (peak) found.push_back (b);
    }
    return found;
}

inline juce::String barsText (int first, int last) { return first == last ? juce::String (first + 1) : juce::String (first + 1) + "-" + juce::String (last + 1); }

inline juce::String playingText (const std::vector<bool>& p)
{
    juce::StringArray runs;
    for (int b = 0; b < (int) p.size(); ++b)
        if (p[(size_t) b])
        {
            int e = b;
            while (e + 1 < (int) p.size() && p[(size_t) e + 1]) ++e;
            runs.add (barsText (b, e));
            b = e;
        }
    return runs.isEmpty() ? juce::String ("never") : runs.joinIntoString (", ");
}

inline juce::var arrangement (const std::vector<BarFeatures>& bars, std::vector<TrackBars> tracks, const std::vector<Section>& named,
                              const std::function<double (int)>& barSeconds)
{
    for (auto& t : tracks) markPlaying (t);
    const int n = (int) bars.size();
    const auto changes = findChanges (bars, tracks);
    std::vector<Section> sections = named;
    if (sections.empty())
        for (int from = 0; from < n;)
        {
            int to = n;
            for (const int c : changes) if (c > from) { to = c; break; }
            sections.push_back ({ from, to - 1, {} });
            from = to;
        }

    struct Summary { double lufs = kSilenceDb, onsets = 0.0, width = kSilenceDb, bright = 0.0; Bands bands {}; juce::StringArray playing; };
    std::vector<Summary> sums;
    for (const auto& s : sections)
    {
        Summary m;
        const double count = s.last - s.first + 1;
        double power = 0.0, w = 0.0;
        Bands bp {};
        for (int b = s.first; b <= s.last; ++b)
        {
            const auto& f = bars[(size_t) b];
            power += std::pow (10.0, f.lufs / 10.0) / count;
            w += std::pow (10.0, f.widthDb / 10.0) / count;
            m.onsets += f.onsets / count;
            for (size_t k = 0; k < bp.size(); ++k) bp[k] += std::pow (10.0, f.bandDb[k] / 10.0) / count;
        }
        m.lufs = toDb (power);
        m.width = toDb (w);
        double all = 0.0;
        for (const double p : bp) all += p;
        for (size_t k = 0; k < bp.size(); ++k) m.bands[k] = all > 1e-12 ? toDb (bp[k] / all) : kSilenceDb;
        m.bright = all > 1e-12 ? toDb ((bp[4] + bp[5]) / all) : kSilenceDb;
        for (const auto& t : tracks)
        {
            int on = 0;
            for (int b = s.first; b <= s.last; ++b) on += t.playing[(size_t) b] ? 1 : 0;
            if (on * 2 >= (int) count) m.playing.add (t.name);
        }
        sums.push_back (m);
    }

    juce::Array<juce::var> rows;
    double loudest = kSilenceDb, quietest = 0.0;
    size_t loudestAt = 0;
    for (size_t i = 0; i < sections.size(); ++i)
    {
        const auto& s = sections[i];
        const auto& m = sums[i];
        if (m.lufs > loudest) { loudest = m.lufs; loudestAt = i; }
        if (m.lufs > -60.0) quietest = std::min (quietest, m.lufs);
        auto row = object ({ { "bars", barsText (s.first, s.last) }, { "length_bars", s.last - s.first + 1 }, { "start_seconds", r1 (barSeconds (s.first)) },
                             { "loudness_lufs", r1 (m.lufs) }, { "attacks_per_bar", r1 (m.onsets) }, { "side_vs_mid_db", r1 (m.width) }, { "playing", list (m.playing) } });
        if (s.name.isNotEmpty()) row.getDynamicObject()->setProperty ("name", s.name);
        juce::Array<juce::var> share;
        for (const double d : m.bands) share.add (r0 (std::max (-60.0, d)));
        row.getDynamicObject()->setProperty ("band_share_db", share);
        if (i > 0)
        {
            const auto& p = sums[i - 1];
            juce::StringArray what;
            const bool sounds = m.lufs > -60.0 && p.lufs > -60.0;
            if (! sounds) what.add (m.lufs > -60.0 ? "the sound starts" : "silence");
            else if (std::abs (m.lufs - p.lufs) >= 0.7) what.add (num (std::abs (m.lufs - p.lufs)) + (m.lufs > p.lufs ? " dB louder" : " dB quieter"));
            for (const auto& name : m.playing) if (! p.playing.contains (name)) what.add (name + " enters");
            for (const auto& name : p.playing) if (! m.playing.contains (name)) what.add (name + " drops out");
            if (sounds)
            {
                if (std::abs (m.bright - p.bright) >= 2.0) what.add (m.bright > p.bright ? "brighter" : "darker");
                if (m.onsets > p.onsets * 1.4 + 0.5) what.add ("busier");
                else if (p.onsets > m.onsets * 1.4 + 0.5) what.add ("sparser");
                if (std::abs (m.width - p.width) >= 3.0 && std::max (m.width, p.width) > -30.0) what.add (m.width > p.width ? "wider" : "narrower");
            }
            row.getDynamicObject()->setProperty ("change", what.isEmpty() ? juce::String ("nearly the same as the section before") : what.joinIntoString (", "));
        }
        rows.add (row);
    }

    juce::Array<juce::var> trackRows;
    for (const auto& t : tracks)
    {
        juce::String map;
        for (int b = 0; b < n; ++b)
        {
            if (b > 0 && b % 4 == 0) map << " ";
            map << (t.playing[(size_t) b] ? "#" : ".");
        }
        auto row = object ({ { "name", t.name }, { "plays_bars", playingText (t.playing) } });
        if (n <= 256) row.getDynamicObject()->setProperty ("map", map);
        trackRows.add (row);
    }

    juce::StringArray notes;
    const double contrast = loudest > -60.0 ? loudest - quietest : 0.0;
    if (loudest <= -60.0) notes.add ("The song is silent.");
    else
    {
        if (sections.size() == 1 && n >= 8)
            notes.add ("Nothing changes over " + juce::String (n) + " bars: no part enters or leaves and the level stays put. Try taking parts away in some bars, so that there is something to return to.");
        else if (sections.size() > 1 && contrast < 2.0)
            notes.add ("The loudest and quietest sections are only " + num (contrast) + " dB apart, so no section stands out as the high point. Contrast usually comes from fewer parts before it, not from more level in it.");
        if (sections.size() > 1 && contrast >= 2.0)
            notes.add ("The high point is bars " + barsText (sections[loudestAt].first, sections[loudestAt].last) + " (" + num (loudest) + " LUFS), "
                       + juce::String ((int) r0 (100.0 * sections[loudestAt].first / n)) + " % of the way in.");
        for (size_t i = 0; i < sections.size(); ++i)
            if (sections.size() > 1 && sections[i].last - sections[i].first + 1 > 16)
                notes.add ("Bars " + barsText (sections[i].first, sections[i].last) + " run " + juce::String (sections[i].last - sections[i].first + 1) + " bars without a change a listener would notice.");
        juce::StringArray always;
        for (const auto& t : tracks)
            if (std::all_of (t.playing.begin(), t.playing.end(), [] (bool b) { return b; })) always.add (t.name);
        if (n >= 16 && always.size() >= 2 && always.size() * 2 > (int) tracks.size())
            notes.add (always.joinIntoString (", ") + " play in every bar and never rest.");
        juce::StringArray never;
        for (const auto& t : tracks)
            if (std::none_of (t.playing.begin(), t.playing.end(), [] (bool b) { return b; })) never.add (t.name);
        if (! never.isEmpty()) notes.add (never.joinIntoString (", ") + " never sounds.");
        Bands best;
        best.fill (kSilenceDb);
        for (const auto& m : sums) for (size_t k = 0; k < best.size(); ++k) best[k] = std::max (best[k], m.bands[k]);
        for (const size_t k : { (size_t) 1, (size_t) 4, (size_t) 5 })
            if (best[k] < -35.0) notes.add ("No section has anything to speak of in the " + juce::String (pdsp::bands::kBands[k].name) + " band ("
                                            + num (pdsp::bands::kBands[k].loHz, 0) + "-" + num (pdsp::bands::kBands[k].hiHz, 0) + " Hz): a part or a sound is missing there, which EQ cannot supply.");
    }

    juce::Array<juce::var> bandNames, changeBars;
    for (const auto& b : pdsp::bands::kBands) bandNames.add (juce::String (b.name));
    for (const int c : changes) changeBars.add (c + 1);
    return object ({ { "bars", n }, { "seconds", r1 (barSeconds (n)) }, { "sections_from", named.empty() ? "detected changes" : "markers" },
                     { "sections", rows }, { "band_order", bandNames }, { "changes_at_bars", changeBars }, { "loudness_contrast_db", r1 (contrast) },
                     { "tracks", trackRows }, { "notes", list (notes) } });
}

// The tempo of a recording from how its attacks repeat, 70 to 180 bpm; 0 when nothing repeats. `strength` is 0..1.
inline double estimateTempo (const Audio& a, double rate, double& strength)
{
    strength = 0.0;
    const auto mono = monoOf (a);
    constexpr int hop = 256;
    Spectrum spec (10);
    std::vector<double> flux, last ((size_t) spec.size / 2 + 1, 0.0);
    const juce::int64 n = std::min<juce::int64> ((juce::int64) mono.size(), (juce::int64) (rate * 120.0));
    for (juce::int64 s = 0; s < n; s += hop)
    {
        const auto& p = spec.power (mono.data(), n, s - spec.size / 2);
        double f = 0.0;
        for (size_t b = 1; b < last.size(); ++b)
        {
            const double m = std::log1p (1000.0 * std::sqrt (p[b]));
            f += std::max (0.0, m - last[b]);
            last[b] = m;
        }
        flux.push_back (f);
    }
    const double frameRate = rate / hop;
    if (flux.size() < (size_t) (frameRate * 4.0)) return 0.0;
    double mean = 0.0;
    for (const double f : flux) mean += f / (double) flux.size();
    for (double& f : flux) f -= mean;
    const auto corr = [&] (double lag)
    {
        const int lo = (int) lag;
        const double frac = lag - lo;
        double s = 0.0;
        const size_t end = flux.size() - (size_t) lo - 1;
        for (size_t i = 0; i < end; ++i) s += flux[i] * (flux[i + (size_t) lo] * (1.0 - frac) + flux[i + (size_t) lo + 1] * frac);
        return s / (double) end;
    };
    const double zero = corr (0.0);
    if (! (zero > 1e-9)) return 0.0;
    double best = 0.0, bpmBest = 0.0;
    const double lagLimit = (double) flux.size() / 2.0;
    const auto score = [&] (double bpm)
    {
        const double lag = 60.0 / bpm * frameRate;
        double s = 0.0, weight = 0.0;
        for (const int m : { 1, 2, 4 })   // a beat, a half bar and a bar all repeat; the longer ones make the answer finer
            if (lag * m < lagLimit) { s += corr (lag * m); weight += 1.0; }
        const double prefer = std::exp (-0.5 * std::pow (std::log2 (bpm / 115.0) / 0.9, 2.0));   // of 70 and 140, the one people count
        return weight > 0.0 ? s / weight / zero * prefer : 0.0;
    };
    for (double bpm = 70.0; bpm <= 180.0; bpm += 0.5)
        if (const double s = score (bpm); s > best) { best = s; bpmBest = bpm; }
    if (best < 0.08) return 0.0;
    const double centre = bpmBest;
    for (double bpm = centre - 0.6; bpm <= centre + 0.6; bpm += 0.05)
        if (const double s = score (bpm); s > best) { best = s; bpmBest = bpm; }
    strength = std::min (1.0, best);
    return bpmBest;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Harmony: key and chords from the weight of the twelve pitch classes, which come from notes when there are notes and from the spectrum
// when there is only sound.
// ---------------------------------------------------------------------------------------------------------------------------------------
using Pitches = std::array<double, 12>;
struct Slice { Pitches weight {}; int bass = -1; };   // one stretch of the song and its lowest pitch class

inline const char* pitchClass (int p, bool flats)
{
    static const char* sharp[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static const char* flat[] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
    return (flats ? flat : sharp)[((p % 12) + 12) % 12];
}

struct Key { int tonic = -1; bool minor = false; double fit = 0.0; };
inline bool usesFlats (const Key& k)
{
    const int major = k.minor ? (k.tonic + 3) % 12 : k.tonic;
    return major == 5 || major == 10 || major == 3 || major == 8 || major == 1;
}
inline juce::String keyName (const Key& k) { return k.tonic < 0 ? juce::String ("none") : juce::String (pitchClass (k.tonic, usesFlats (k))) + (k.minor ? " minor" : " major"); }
inline bool inKey (const Key& k, int pitch)
{
    static constexpr int major[] = { 0, 2, 4, 5, 7, 9, 11 }, minorScale[] = { 0, 2, 3, 5, 7, 8, 10 };
    const int d = ((pitch - k.tonic) % 12 + 12) % 12;
    for (const int s : k.minor ? minorScale : major) if (s == d) return true;
    return false;
}

// The 24 keys, best first: the correlation of the weights with the Krumhansl-Kessler profiles.
inline std::vector<Key> rankKeys (const Pitches& w)
{
    static constexpr double major[] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static constexpr double minorKey[] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    std::vector<Key> keys;
    double mean = 0.0;
    for (const double x : w) mean += x / 12.0;
    for (const bool m : { false, true })
        for (int t = 0; t < 12; ++t)
        {
            const double* prof = m ? minorKey : major;
            double pm = 0.0, sxy = 0.0, sxx = 0.0, syy = 0.0;
            for (int i = 0; i < 12; ++i) pm += prof[i] / 12.0;
            for (int i = 0; i < 12; ++i)
            {
                const double x = w[(size_t) ((t + i) % 12)] - mean, y = prof[i] - pm;
                sxy += x * y; sxx += x * x; syy += y * y;
            }
            keys.push_back ({ t, m, sxx > 0.0 ? sxy / std::sqrt (sxx * syy) : 0.0 });
        }
    std::stable_sort (keys.begin(), keys.end(), [] (const Key& a, const Key& b) { return a.fit > b.fit; });
    return keys;
}

struct Chord { int root = -1; const char* suffix = ""; bool minorish = false, diminished = false; int bass = -1; };

inline Chord findChord (const Slice& s)
{
    struct Shape { const char* suffix; std::vector<int> tones; bool minorish, diminished; };
    static const std::vector<Shape> shapes {
        { "", { 0, 4, 7 }, false, false }, { "m", { 0, 3, 7 }, true, false }, { "5", { 0, 7 }, false, false }, { "dim", { 0, 3, 6 }, true, true }, { "aug", { 0, 4, 8 }, false, false },
        { "sus4", { 0, 5, 7 }, false, false }, { "sus2", { 0, 2, 7 }, false, false }, { "7", { 0, 4, 7, 10 }, false, false }, { "maj7", { 0, 4, 7, 11 }, false, false },
        { "m7", { 0, 3, 7, 10 }, true, false }, { "m7b5", { 0, 3, 6, 10 }, true, true }, { "add9", { 0, 2, 4, 7 }, false, false }, { "m9", { 0, 2, 3, 7, 10 }, true, false } };
    double norm = 0.0;
    int sounding = 0;
    const double top = *std::max_element (s.weight.begin(), s.weight.end());
    for (const double w : s.weight) { norm += w * w; if (w > 0.1 * top) ++sounding; }
    if (! (norm > 0.0) || sounding < 2) return {};
    double best = 0.0;
    Chord out;
    for (const auto& shape : shapes)
        for (int root = 0; root < 12; ++root)
        {
            double dot = 0.0;
            for (const int t : shape.tones) dot += s.weight[(size_t) ((root + t) % 12)];
            const double score = dot / std::sqrt (norm * (double) shape.tones.size()) + (s.bass == root ? 0.08 : 0.0) - 0.015 * (double) shape.tones.size();
            // a bare fifth is one only when neither third is there
            if (shape.tones.size() == 2 && std::max (s.weight[(size_t) ((root + 3) % 12)], s.weight[(size_t) ((root + 4) % 12)]) > 0.2 * s.weight[(size_t) root]) continue;
            if (score > best + 1e-9) { best = score; out = { root, shape.suffix, shape.minorish, shape.diminished, s.bass }; }
        }
    return best > 0.72 ? out : Chord {};
}

inline juce::String chordName (const Chord& c, bool flats)
{
    if (c.root < 0) return "-";
    juce::String s = juce::String (pitchClass (c.root, flats)) + c.suffix;
    if (c.bass >= 0 && c.bass != c.root) s << "/" << pitchClass (c.bass, flats);
    return s;
}

// The chord's place in the key: I, vi, V, bVII. Upper case for a major third, lower for a minor one.
inline juce::String degree (const Chord& c, const Key& k)
{
    if (c.root < 0 || k.tonic < 0) return "-";
    static const char* inMajor[] = { "I", "bII", "II", "bIII", "III", "IV", "#IV", "V", "bVI", "VI", "bVII", "VII" };
    static const char* inMinor[] = { "I", "bII", "II", "III", "#III", "IV", "#IV", "V", "VI", "#VI", "VII", "#VII" };
    juce::String s = (k.minor ? inMinor : inMajor)[((c.root - k.tonic) % 12 + 12) % 12];
    if (c.minorish) s = s.replace ("V", "v").replace ("I", "i");
    return c.diminished ? s + "dim" : s;
}

// Pitch classes from sound, for each stretch between two edges. Only spectral peaks count, a peak's level is compressed so a loud note does not
// hide a quiet one, and a peak that is the third or fifth harmonic of a stronger one below is taken down: it is colour, not a note of the chord.
inline std::vector<Slice> pitchesFromAudio (const Audio& a, double rate, const std::vector<juce::int64>& edges)
{
    std::vector<Slice> out (edges.size() > 1 ? edges.size() - 1 : 0);
    const auto mono = monoOf (a);
    const juce::int64 n = (juce::int64) mono.size();
    const int order = (int) std::ceil (std::log2 (rate * 0.3));   // bins about 3 Hz apart: two semitones are told apart from 55 Hz up
    Spectrum spec (order);
    const auto pitchOf = [] (double hz) { return 69.0 + 12.0 * std::log2 (hz / 440.0); };
    for (size_t e = 0; e < out.size(); ++e)
    {
        std::array<double, 128> notes {};
        const juce::int64 hop = std::max<juce::int64> (spec.size / 4, (edges[e + 1] - edges[e]) / 16);
        for (juce::int64 s = edges[e]; s < edges[e + 1]; s += hop)
        {
            const auto& p = spec.power (mono.data(), n, s - spec.size / 2 + hop / 2);
            const double top = *std::max_element (p.begin() + 1, p.end());
            if (top < 1e-9) continue;
            const int lo = std::max (2, (int) (50.0 * spec.size / rate)), hi = std::min (spec.size / 2 - 2, (int) (2100.0 * spec.size / rate));
            for (int b = lo; b < hi; ++b)
            {
                const double c = p[(size_t) b];
                if (c < 1e-4 * top || c < p[(size_t) b - 1] || c <= p[(size_t) b + 1] || c < p[(size_t) b - 2] || c < p[(size_t) b + 2]) continue;
                const double la = std::log (p[(size_t) b - 1] + 1e-20), lb = std::log (c), lc = std::log (p[(size_t) b + 1] + 1e-20);
                const double hz = (b + 0.5 * (la - lc) / (la - 2.0 * lb + lc)) * rate / spec.size;
                const double pitch = pitchOf (hz);
                const int note = (int) std::lround (pitch);
                if (note < 0 || note > 127 || std::abs (pitch - note) > 0.4) continue;
                notes[(size_t) note] += std::sqrt (c);
            }
        }
        const double top = *std::max_element (notes.begin(), notes.end());
        if (! (top > 0.0)) continue;
        auto kept = notes;
        for (int p = 0; p < 128; ++p)
            for (const int above : { 19, 28 })
                if (p + above < 128) kept[(size_t) (p + above)] = std::max (0.0, kept[(size_t) (p + above)] - 0.5 * notes[(size_t) p]);
        for (int p = 0; p < 128; ++p)
        {
            if (kept[(size_t) p] < 0.03 * top) continue;
            if (out[e].bass < 0 && kept[(size_t) p] > 0.1 * top) out[e].bass = p % 12;
            out[e].weight[(size_t) (p % 12)] += std::sqrt (kept[(size_t) p] / top);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Sound: one note, described.
// ---------------------------------------------------------------------------------------------------------------------------------------

// The pitch of a stretch of mono sound by its repeat (the normalised square difference), or 0. `clarity` is 1 for a pure repeat.
inline double findPitch (const float* x, int n, double rate, double loHz, double hiHz, double& clarity)
{
    clarity = 0.0;
    const int minLag = std::max (2, (int) (rate / hiHz)), maxLag = std::min (n / 2, (int) (rate / loHz) + 2);
    if (maxLag <= minLag + 2) return 0.0;
    std::vector<double> nsdf ((size_t) maxLag + 1, 0.0);
    double top = 0.0;
    for (int lag = minLag - 1; lag <= maxLag; ++lag)
    {
        double ac = 0.0, e = 0.0;
        for (int i = 0; i + lag < n; ++i) { ac += (double) x[i] * x[i + lag]; e += (double) x[i] * x[i] + (double) x[i + lag] * x[i + lag]; }
        nsdf[(size_t) lag] = e > 1e-12 ? 2.0 * ac / e : 0.0;
    }
    for (int lag = minLag; lag < maxLag; ++lag)
        if (nsdf[(size_t) lag] >= nsdf[(size_t) lag - 1] && nsdf[(size_t) lag] > nsdf[(size_t) lag + 1]) top = std::max (top, nsdf[(size_t) lag]);
    if (top < 0.3) return 0.0;
    for (int lag = minLag; lag < maxLag; ++lag)   // the first peak that is nearly the best: later ones are the octaves below
    {
        const double a = nsdf[(size_t) lag - 1], b = nsdf[(size_t) lag], c = nsdf[(size_t) lag + 1];
        if (b < a || b <= c || b < 0.9 * top) continue;
        clarity = b;
        const double d = a - 2.0 * b + c;
        return rate / (lag + (std::abs (d) > 1e-12 ? 0.5 * (a - c) / d : 0.0));
    }
    return 0.0;
}

struct Wobble { double hz = 0.0, depth = 0.0; };   // a slow regular movement: rate and half its peak-to-peak swing

inline Wobble findWobble (std::vector<double> v, double perSecond)
{
    if (v.size() < (size_t) (perSecond * 0.5)) return {};
    // the straight line is taken out: a decay is not a movement
    const double n = (double) v.size();
    double sx = 0.0, sy = 0.0, sxy = 0.0, sxx = 0.0;
    for (size_t i = 0; i < v.size(); ++i) { sx += (double) i; sy += v[i]; sxy += (double) i * v[i]; sxx += (double) i * (double) i; }
    const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx), base = (sy - slope * sx) / n;
    double total = 0.0;
    for (size_t i = 0; i < v.size(); ++i) { v[i] -= base + slope * (double) i; total += v[i] * v[i] / n; }
    Wobble best;
    double bestPower = 0.0;
    for (double hz = std::max (0.3, 1.5 * perSecond / n); hz <= std::min (12.0, perSecond / 4.0); hz *= 1.03)
    {
        double re = 0.0, im = 0.0;
        for (size_t i = 0; i < v.size(); ++i)
        {
            const double w = juce::MathConstants<double>::twoPi * hz * (double) i / perSecond;
            re += v[i] * std::cos (w); im += v[i] * std::sin (w);
        }
        const double p = 2.0 * (re * re + im * im) / (n * n);
        if (p > bestPower) { bestPower = p; best = { hz, std::sqrt (2.0 * p) }; }
    }
    return total > 1e-12 && bestPower > 0.4 * total ? best : Wobble {};
}

// `expectedHz` is the note that was played (0: unknown), `gate` how long it was held, in seconds (0: the whole file is one sound).
inline juce::var describeSound (const Audio& a, double rate, double expectedHz, double gate)
{
    const auto mono = monoOf (a);
    const int n = (int) mono.size();
    float peak = 0.0f;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = 0; i < a.getNumSamples(); ++i) peak = std::max (peak, std::abs (finite (a.getSample (c, i))));
    if (peak < 1e-5f || n < 256) return object ({ { "silent", true }, { "in_words", "No sound came out." } });

    // the envelope: the loudest sample of either channel in each 5 ms, held over the longest period a note can have so a low note does not ripple
    const int step = std::max (1, (int) (rate * 0.005));
    std::vector<double> env;
    for (int s = 0; s < n; s += step)
    {
        float m = 0.0f;
        for (int c = 0; c < a.getNumChannels(); ++c)
            for (int i = s; i < std::min (n, s + step); ++i) m = std::max (m, std::abs (finite (a.getSample (c, i))));
        env.push_back (m);
    }
    const double lowest = expectedHz > 0.0 ? expectedHz : 50.0;
    const int hold = juce::jlimit (1, 5, (int) std::ceil (0.75 / lowest / 0.005));
    std::vector<double> held (env.size());
    for (size_t i = 0; i < env.size(); ++i)
        held[i] = *std::max_element (env.begin() + (std::ptrdiff_t) i, env.begin() + (std::ptrdiff_t) std::min (env.size(), i + (size_t) hold));
    const auto at = [&] (double seconds) { return held[(size_t) juce::jlimit (0, (int) held.size() - 1, (int) (seconds / 0.005))]; };
    const auto level = [&] (double v) { return 20.0 * std::log10 (std::max (v, 1e-6) / peak); };

    size_t start = 0;
    while (start + 1 < env.size() && level (env[start]) < -40.0) ++start;
    const double onset = (double) start * 0.005;
    const double end = gate > 0.0 ? gate : (double) env.size() * 0.005;
    size_t full = start;
    const double topOfNote = *std::max_element (env.begin(), env.begin() + (std::ptrdiff_t) juce::jlimit ((int) start + 1, (int) env.size(), (int) (end / 0.005) + 1));
    while (full + 1 < env.size() && env[full] < 0.9 * topOfNote) ++full;
    double attackMs = (double) (full - start) * 5.0;
    if (full == start)   // faster than the grid: read on the samples
    {
        int i0 = -1, i1 = -1;
        for (int i = (int) start * step; i < std::min (n, ((int) start + 1) * step) && i1 < 0; ++i)
        {
            const float v = std::abs (mono[(size_t) i]);
            if (i0 < 0 && v > 0.01f * peak) i0 = i;
            if (v > 0.8f * peak) i1 = i;
        }
        attackMs = i0 >= 0 && i1 >= 0 ? 1000.0 * (i1 - i0) / rate : 5.0;
    }
    const double fullAt = (double) full * 0.005;
    const double middle = level (at (fullAt + (end - fullAt) * 0.5)), late = level (at (std::max (fullAt, end - 0.05)));
    double fallMs = -1.0, releaseMs = -1.0;
    for (size_t i = full; i < held.size() && (double) i * 0.005 < end; ++i) if (held[i] < 0.1 * topOfNote) { fallMs = ((double) i * 0.005 - fullAt) * 1000.0; break; }
    if (gate > 0.0)
    {
        const double from = at (std::max (0.0, end - 0.01));
        for (size_t i = (size_t) (end / 0.005); i < held.size(); ++i) if (held[i] < 0.01 * from) { releaseMs = ((double) i * 0.005 - end) * 1000.0; break; }
    }
    const bool fallsAway = late < -20.0;

    // the body: from just after the attack, while there is level
    const double bodyFrom = std::min (fullAt + 0.03, onset + 0.6 * (end - onset));   // from the onset: a recording may start with silence
    double bodyTo = bodyFrom;
    while (bodyTo + 0.005 < end && level (at (bodyTo)) > -30.0) bodyTo += 0.005;
    const int b0 = juce::jlimit (0, n - 1, (int) (bodyFrom * rate)), b1 = juce::jlimit (b0 + 1, n, (int) (bodyTo * rate));

    // pitch: the middle of the body, then followed through it
    double clarity = 0.0, hz = 0.0;
    const int want = juce::jlimit (512, 16384, (int) (rate * std::max (0.05, expectedHz > 0.0 ? 6.0 / expectedHz : 0.12)));
    const int pitchLen = std::min (want, b1 - b0);
    if (pitchLen > 256)
        hz = findPitch (mono.data() + b0 + (b1 - b0 - pitchLen) / 4, pitchLen, rate, expectedHz > 0.0 ? std::max (20.0, expectedHz / 4.5) : 40.0,
                        expectedHz > 0.0 ? std::min (6000.0, expectedHz * 4.5) : 2000.0, clarity);
    const bool pitched = hz > 0.0 && clarity > 0.8;
    std::vector<double> cents;
    if (pitched)
        for (int s = b0; s + (int) (rate * 0.03) + (int) (3.0 * rate / hz) < b1; s += 2 * step)
        {
            double cl = 0.0;
            const double h = findPitch (mono.data() + s, (int) (rate * 0.03) + (int) (3.0 * rate / hz), rate, hz * 0.94, hz * 1.06, cl);
            cents.push_back (h > 0.0 ? 1200.0 * std::log2 (h / hz) : (cents.empty() ? 0.0 : cents.back()));
        }
    if (! cents.empty())   // the note is where its vibrato swings around, not where one moment of it was
    {
        double mean = 0.0;
        for (const double c : cents) mean += c / (double) cents.size();
        hz *= std::pow (2.0, mean / 1200.0);
    }
    std::vector<double> loud;
    const int rmsLen = std::max (step, (int) (rate * 2.0 / (pitched ? hz : 50.0)));
    double running = 0.0;
    for (int i = b0; i < b1; ++i)
    {
        running += (double) mono[(size_t) i] * mono[(size_t) i];
        if (i - rmsLen >= b0) running -= (double) mono[(size_t) (i - rmsLen)] * mono[(size_t) (i - rmsLen)];
        if (i - b0 >= rmsLen && (i - b0) % (2 * step) == 0) loud.push_back (toDb (running / rmsLen));
    }
    const auto vibrato = findWobble (cents, 1.0 / (2.0 * step / rate));
    const auto tremolo = findWobble (loud, 1.0 / (2.0 * step / rate));

    // brightness: the centre of gravity of the spectrum, at the attack, in the body and at the end of the note
    Spectrum brief (11);
    const auto centroid = [&] (double seconds)
    {
        const auto& p = brief.power (mono.data(), n, (juce::int64) (seconds * rate));
        double s = 0.0, w = 0.0;
        for (size_t b = 1; b < p.size(); ++b) { s += p[b] * (double) b * rate / brief.size; w += p[b]; }
        return w > 1e-14 ? s / w : 0.0;
    };
    const double brightAttack = centroid (onset), brightBody = centroid (bodyFrom + 0.3 * (bodyTo - bodyFrom)), brightEnd = centroid (std::max (bodyFrom, bodyTo - (double) brief.size / rate));

    // harmonics and noise, over as long a stretch of the body as there is
    const int order = juce::jlimit (12, 15, (int) std::floor (std::log2 (std::max (4096, b1 - b0))));
    Spectrum fine (order);
    const auto& p = fine.power (mono.data(), n, b0 + std::max (0, (b1 - b0 - fine.size) / 3));
    double total = 0.0, tonal = 0.0, odd = 0.0, even = 0.0;
    for (const double x : p) total += x;
    juce::Array<juce::var> harmonics;
    if (pitched)
    {
        double first = 0.0;
        const double sway = 1.0 + std::min (0.03, vibrato.depth / 1200.0 * 0.7);
        for (int h = 1; h * hz < rate * 0.48 && h <= 64; ++h)
        {
            const double c = h * hz * fine.size / rate;
            const double reach = std::min (0.45 * hz * fine.size / rate, 3.0 + c * (sway - 1.0) + 0.003 * c);
            double e = 0.0;
            for (int b = std::max (1, (int) std::floor (c - reach)); b <= std::min ((int) p.size() - 1, (int) std::ceil (c + reach)); ++b) e += p[(size_t) b];
            tonal += e;
            if (h == 1) first = e;
            else (h % 2 == 0 ? even : odd) += e;
            if (h <= 10) harmonics.add (r0 (std::max (-90.0, toDb (e) - toDb (first))));
        }
    }
    const double noise = total > 0.0 ? juce::jlimit (0.0, 100.0, 100.0 * (1.0 - tonal / total)) : 0.0;

    double mid = 0.0, side = 0.0, ll = 0.0, rr = 0.0, lr = 0.0;
    if (a.getNumChannels() > 1)
        for (int i = 0; i < n; ++i)
        {
            const double l = finite (a.getSample (0, i)), r = finite (a.getSample (1, i));
            mid += (l + r) * (l + r); side += (l - r) * (l - r); ll += l * l; rr += r * r; lr += l * r;
        }
    const double width = mid + side > 0.0 ? toDb (side / std::max (mid, 1e-12)) : kSilenceDb;
    const double correlation = ll > 0.0 && rr > 0.0 ? lr / std::sqrt (ll * rr) : 1.0;
    std::array<double, pdsp::bands::kCount> bands {};
    for (size_t b = 1; b < p.size(); ++b)
        if (const double f = (double) b * rate / fine.size; f >= 20.0 && f < 20000.0) bands[(size_t) pdsp::bands::bandAt (f)] += p[b];
    auto share = object ({});
    for (size_t k = 0; k < bands.size(); ++k) share.getDynamicObject()->setProperty (pdsp::bands::kBands[k].name, r0 (std::max (-60.0, toDb (bands[k] / std::max (total, 1e-12)))));

    juce::StringArray words;
    words.add (attackMs < 8.0 ? "a hard, immediate attack" : attackMs < 40.0 ? "a quick attack" : attackMs < 150.0 ? "a soft attack" : "a slow swell (" + num (attackMs, 0) + " ms to full level)");
    if (fallMs >= 0.0 && fallMs < 250.0) words.add ("short: gone in " + num (fallMs, 0) + " ms");
    else if (fallsAway) words.add ("dies away while the note is held, like a pluck or a struck string");
    else if (late > -3.0) words.add ("holds its level for as long as the note does");
    else words.add ("settles " + num (-late) + " dB below its peak and holds");
    if (gate > 0.0 && releaseMs > 600.0) words.add ("rings on for " + num (releaseMs / 1000.0) + " s after the note ends");
    if (pitched)
    {
        const double over = toDb ((odd + even) / std::max (tonal - odd - even, 1e-12));
        if (over < -25.0) words.add ("almost a pure sine");
        else if (over > 3.0) words.add ("rich in overtones, more than fundamental");
        if (over > -20.0 && odd > even * 30.0) words.add ("odd harmonics only: hollow, like a square wave or a clarinet");
        if (noise > 25.0) words.add ("breathy or noisy under the tone");
    }
    else words.add ("no clear pitch: noise or percussion");
    const double ref = std::max (pitched ? hz : 100.0, 50.0);
    words.add (brightBody < 300.0 ? "dark" : brightBody < 1000.0 ? "warm" : brightBody < 2800.0 ? "bright" : "very bright");
    if (brightAttack > 1.6 * brightEnd && brightAttack - brightEnd > ref) words.add ("starts bright and closes down");
    else if (brightEnd > 1.6 * brightAttack && brightEnd - brightAttack > ref) words.add ("opens up as it is held");
    if (vibrato.hz > 0.0 && vibrato.depth > 4.0) words.add ("the pitch sways " + num (vibrato.depth, 0) + " cents either way, " + num (vibrato.hz) + " times a second");
    if (tremolo.hz > 0.0 && tremolo.depth > 0.6) words.add ("the level pulses " + num (tremolo.depth) + " dB either way, " + num (tremolo.hz) + " times a second");
    words.add (a.getNumChannels() < 2 || width < -40.0 ? "mono" : width < -14.0 ? "narrow" : width < -4.0 ? "wide" : "very wide");
    if (correlation < -0.1) words.add ("partly out of phase: it will thin out in mono");

    auto out = object ({ { "in_words", words.joinIntoString ("; ") },
                         { "envelope", object ({ { "attack_ms", r1 (attackMs) }, { "level_mid_note_db", r1 (middle) }, { "level_end_of_note_db", r1 (late) },
                                                 { "fall_20db_ms", fallMs >= 0.0 ? juce::var (r0 (fallMs)) : juce::var() }, { "release_40db_ms", releaseMs >= 0.0 ? juce::var (r0 (releaseMs)) : juce::var() } }) },
                         { "brightness_hz", object ({ { "attack", r0 (brightAttack) }, { "body", r0 (brightBody) }, { "end", r0 (brightEnd) } }) },
                         { "band_share_db", share }, { "noise_percent", pitched ? juce::var (r1 (noise)) : juce::var() },
                         { "stereo", object ({ { "side_vs_mid_db", r1 (std::max (-90.0, width)) }, { "correlation", r2 (correlation) } }) },
                         { "peak_dbfs", r1 (20.0 * std::log10 (peak)) } });
    auto* o = out.getDynamicObject();
    if (pitched)
    {
        auto pitch = object ({ { "hz", r1 (hz) }, { "clarity", r2 (clarity) } });
        const double midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
        const int nearest = (int) std::lround (midi);
        pitch.getDynamicObject()->setProperty ("note", juce::String (pitchClass (nearest, false)) + juce::String (nearest / 12 - 1));
        pitch.getDynamicObject()->setProperty ("cents_off_that_note", r1 (100.0 * (midi - nearest)));
        if (expectedHz > 0.0)
        {
            const double off = 12.0 * std::log2 (hz / expectedHz);
            pitch.getDynamicObject()->setProperty ("semitones_from_played_note", r2 (off));
        }
        o->setProperty ("pitch", pitch);
        o->setProperty ("harmonics_db", harmonics);   // the first ten, against the fundamental
    }
    else o->setProperty ("pitch", juce::var());
    if (vibrato.hz > 0.0 && vibrato.depth > 1.0) o->setProperty ("vibrato", object ({ { "rate_hz", r1 (vibrato.hz) }, { "depth_cents", r1 (vibrato.depth) } }));
    if (tremolo.hz > 0.0 && tremolo.depth > 0.2) o->setProperty ("tremolo", object ({ { "rate_hz", r1 (tremolo.hz) }, { "depth_db", r1 (tremolo.depth) } }));
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Processor: what a plugin, or a chain, does to test signals. `reset` puts it back to rest; `run` processes a stereo buffer in place and
// takes the reported latency out.
// ---------------------------------------------------------------------------------------------------------------------------------------
struct Processor
{
    std::function<void()> reset;
    std::function<void (Audio&)> run;
    double rate = 48000.0;
    int latency = 0;
};

// Noise with equal power in every octave (the Voss-McCartney sum of held random numbers), the same every time.
inline void fillPink (Audio& a, int channel, float rms, int seed)
{
    juce::Random random (seed);
    std::array<double, 16> rows {};
    double sum = 0.0, power = 0.0;
    float* d = a.getWritePointer (channel);
    for (int i = 0; i < a.getNumSamples(); ++i)
    {
        int k = 0;
        for (int bits = i + 1; (bits & 1) == 0 && k < 15; bits >>= 1) ++k;
        const double next = random.nextDouble() * 2.0 - 1.0;
        sum += next - rows[(size_t) k];
        rows[(size_t) k] = next;
        d[i] = (float) (sum + random.nextDouble() * 2.0 - 1.0);
        power += (double) d[i] * d[i];
    }
    juce::FloatVectorOperations::multiply (d, rms / (float) std::sqrt (power / std::max (1, a.getNumSamples())), a.getNumSamples());
}

inline juce::var measureProcessor (const Processor& proc, double levelDb = -18.0)
{
    const double rate = proc.rate;
    const auto seconds = [&] (double s) { return (int) std::llround (s * rate); };
    const float amp = (float) std::pow (10.0, levelDb / 20.0);
    juce::StringArray words;
    auto out = object ({});
    auto* o = out.getDynamicObject();
    o->setProperty ("latency_samples", proc.latency);
    o->setProperty ("latency_ms", r1 (1000.0 * proc.latency / rate));

    // 1. noise, different left and right: tone, level, width. The first second lets a compressor or a reverb settle.
    Audio in (2, seconds (4.0)), wet;
    fillPink (in, 0, amp, 11);
    fillPink (in, 1, amp, 29);
    wet.makeCopyOf (in);
    proc.reset();
    proc.run (wet);
    static constexpr double centres[] = { 25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000 };
    std::array<double, 15> pin {}, pout {};
    Spectrum spec (13);
    for (const bool after : { false, true })
        for (int c = 0; c < 2; ++c)
            for (int s = seconds (1.0); s + spec.size < in.getNumSamples(); s += spec.size / 2)
            {
                const auto& p = spec.power ((after ? wet : in).getReadPointer (c), in.getNumSamples(), s);
                for (int b = 1; b < spec.size / 2; ++b)
                    for (size_t k = 0; k < 15; ++k)
                        if (const double f = b * rate / spec.size; f >= centres[k] / 1.17 && f < centres[k] * 1.17) (after ? pout : pin)[k] += p[(size_t) b];
            }
    const auto powerOf = [&] (const Audio& a, double from, double to, bool sides)
    {
        double s = 0.0;
        const int i0 = seconds (from), i1 = std::min (a.getNumSamples(), seconds (to));
        for (int i = i0; i < i1; ++i)
        {
            const double l = finite (a.getSample (0, i)), r = finite (a.getSample (1, i));
            s += sides ? (l - r) * (l - r) : l * l + r * r;
        }
        return s / std::max (1, i1 - i0);
    };
    bool bad = false;
    for (int c = 0; c < 2; ++c) for (int i = 0; i < wet.getNumSamples(); ++i) bad = bad || ! std::isfinite (wet.getSample (c, i));
    const double gain = toDb (powerOf (wet, 1.0, 4.0, false)) - toDb (powerOf (in, 1.0, 4.0, false));
    if (gain < -90.0)
    {
        o->setProperty ("in_words", "Nothing comes out: the plugin is silent, unlicensed, or its mix or output is down.");
        o->setProperty ("level_change_db", r1 (gain));
        return out;
    }
    juce::Array<juce::var> tone;
    std::array<double, 15> shape {};
    std::vector<double> sorted;
    for (size_t k = 0; k < 15; ++k) { shape[k] = toDb (pout[k]) - toDb (pin[k]); sorted.push_back (shape[k]); }
    std::sort (sorted.begin(), sorted.end());
    // the tone is read against what the plugin leaves alone, or, when it moves everything, against the middle band: plain gain is not called tone
    const double usual = std::count_if (shape.begin(), shape.end(), [] (double d) { return std::abs (d) < 0.3; }) >= 3 ? 0.0 : sorted[7];
    size_t up = 0, down = 0;
    for (size_t k = 0; k < 15; ++k)
    {
        juce::Array<juce::var> pair;
        pair.add (centres[k]);
        pair.add (r1 (shape[k]));
        tone.add (pair);
        if (shape[k] > shape[up]) up = k;
        if (shape[k] < shape[down]) down = k;
    }
    o->setProperty ("level_change_db", r1 (gain));
    o->setProperty ("tone_db", tone);
    const auto hzText = [] (double f) { return f >= 1000.0 ? num (f / 1000.0, std::fmod (f, 1000.0) > 0.0 ? 1 : 0) + " kHz" : num (f, 0) + " Hz"; };
    if (std::abs (gain) >= 0.5) words.add (gain > 0.0 ? "makes noise at " + num (levelDb, 0) + " dBFS " + num (gain) + " dB louder" : "makes noise at " + num (levelDb, 0) + " dBFS " + num (-gain) + " dB quieter");
    if (shape[up] - usual >= 0.7) words.add ("lifts " + hzText (centres[up]) + " most, by " + num (shape[up] - usual) + " dB");
    if (usual - shape[down] >= 0.7) words.add ("takes most away at " + hzText (centres[down]) + ", " + num (std::min (60.0, usual - shape[down])) + " dB");

    const double sideIn = toDb (powerOf (in, 1.0, 4.0, true) / powerOf (in, 1.0, 4.0, false)), sideOut = toDb (powerOf (wet, 1.0, 4.0, true) / powerOf (wet, 1.0, 4.0, false));
    if (std::abs (sideOut - sideIn) >= 0.7) words.add (sideOut > sideIn ? "widens the stereo image" : "narrows the stereo image");
    Audio centre (2, seconds (1.0));
    fillPink (centre, 0, amp, 47);
    centre.copyFrom (1, 0, centre, 0, 0, centre.getNumSamples());
    proc.reset();
    proc.run (centre);
    const double centreTotal = toDb (powerOf (centre, 0.2, 1.0, false));   // a plugin may leave nothing of a sound in the middle
    const double fromMono = centreTotal > -100.0 ? toDb (powerOf (centre, 0.2, 1.0, true)) - centreTotal : kSilenceDb;
    o->setProperty ("stereo", object ({ { "side_change_db", r1 (sideOut - sideIn) }, { "side_from_a_mono_input_db", r1 (std::max (-90.0, fromMono)) } }));
    if (fromMono > -30.0) words.add ("makes stereo out of a mono input");

    // 2. a click: echoes or a tail
    bool tailed = false;
    {
        Audio click (2, seconds (8.0));
        click.clear();
        for (int c = 0; c < 2; ++c) for (int i = 0; i < seconds (0.001); ++i) click.setSample (c, i, 0.5f);
        proc.reset();
        proc.run (click);
        const int ms = std::max (1, seconds (0.001)), n = click.getNumSamples() / ms;
        std::vector<double> e ((size_t) n), el ((size_t) n), er ((size_t) n);
        double all = 0.0, late = 0.0;
        for (int m = 0; m < n; ++m)
        {
            for (int i = m * ms; i < (m + 1) * ms; ++i)
            {
                const double l = finite (click.getSample (0, i)), r = finite (click.getSample (1, i));
                el[(size_t) m] += l * l;
                er[(size_t) m] += r * r;
            }
            e[(size_t) m] = el[(size_t) m] + er[(size_t) m];
            all += e[(size_t) m];
            if (m >= 30) late += e[(size_t) m];
        }
        if (late > 1e-7 && toDb (late) - toDb (all) > -70.0)
        {
            tailed = true;
            // echoes: a few short peaks hold most of what comes after 30 ms; a reverb spreads it
            struct Tap { int ms; double energy; };
            std::vector<Tap> taps;
            auto left = e;
            for (int m = 0; m < 30; ++m) left[(size_t) m] = 0.0;
            double inTaps = 0.0;
            for (int k = 0; k < 24; ++k)
            {
                const auto top = std::max_element (left.begin(), left.end());
                const int m = (int) (top - left.begin());
                double sum = 0.0;
                for (int j = std::max (0, m - 6); j <= std::min (n - 1, m + 10); ++j) { sum += left[(size_t) j]; left[(size_t) j] = 0.0; }
                if (sum < 1e-9 || (! taps.empty() && sum < 1e-4 * taps.front().energy)) break;
                taps.push_back ({ m, sum });
                inTaps += sum;
            }
            int lastTap = 30;
            for (const auto& t : taps) lastTap = std::max (lastTap, t.ms);
            const bool apart = 17.0 * (double) taps.size() < 0.45 * (lastTap - 30 + 17) || taps.size() == 1;   // and stand apart, with quiet between them
            if (inTaps > 0.8 * late && apart)
            {
                std::sort (taps.begin(), taps.end(), [] (const Tap& x, const Tap& y) { return x.ms < y.ms; });
                double direct = 0.0;
                for (int m = 0; m < 30; ++m) direct += e[(size_t) m];
                const double against = direct > 1e-9 ? direct : taps.front().energy;
                juce::Array<juce::var> rows;
                for (const auto& t : taps)
                {
                    double tl = 0.0, tr = 0.0;
                    for (int j = std::max (0, t.ms - 6); j <= std::min (n - 1, t.ms + 10); ++j) { tl += el[(size_t) j]; tr += er[(size_t) j]; }
                    rows.add (object ({ { "ms", t.ms }, { "db", r1 (toDb (t.energy / against)) }, { "side", tl > 4.0 * tr ? "left" : tr > 4.0 * tl ? "right" : "both" } }));
                    if (rows.size() == 12) break;
                }
                o->setProperty ("echoes", rows);
                words.add (taps.size() == 1 ? "one echo after " + juce::String (taps[0].ms) + " ms" : "echoes: the first after " + juce::String (taps[0].ms) + " ms, the next at " + juce::String (taps[1].ms) + " ms, " + juce::String ((int) taps.size()) + " above -40 dB");
            }
            else
            {
                std::vector<double> rest ((size_t) n + 1, 0.0);   // Schroeder's integral: the energy still to come
                for (int m = n - 1; m >= 0; --m) rest[(size_t) m] = rest[(size_t) m + 1] + e[(size_t) m];
                const double top = toDb (rest[30]);
                int t5 = -1, t35 = -1;
                for (int m = 30; m < n; ++m)
                {
                    if (t5 < 0 && toDb (rest[(size_t) m]) < top - 5.0) t5 = m;
                    if (t35 < 0 && toDb (rest[(size_t) m]) < top - 35.0) t35 = m;
                }
                if (t5 >= 0 && t35 > t5)
                {
                    const double rt = 2.0 * (t35 - t5) / 1000.0;
                    o->setProperty ("reverb", object ({ { "decay_60db_seconds", r2 (rt) }, { "tail_vs_direct_db", r1 (toDb (late) - toDb (std::max (all - late, 1e-12))) } }));
                    if (rt > 0.12) words.add ("a reverb tail of " + num (rt) + " s");
                }
                else { o->setProperty ("reverb", object ({ { "decay_60db_seconds", "over 8 or not decaying" } })); words.add ("a tail that hardly decays in 8 s"); }
            }
        }
    }
    // 3. a 1 kHz tone climbing in 6 dB steps: the level curve, then its harmonics at two levels
    const auto tonePass = [&] (const std::vector<double>& levels, double each)
    {
        Audio t (2, seconds (each) * (int) levels.size());
        for (int i = 0; i < t.getNumSamples(); ++i)
        {
            const float x = (float) (std::pow (10.0, levels[(size_t) (i / seconds (each))] / 20.0) * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / rate));
            t.setSample (0, i, x);
            t.setSample (1, i, x);
        }
        proc.reset();
        proc.run (t);
        return t;
    };
    const auto sineLevel = [&] (const Audio& t, double from, double to) { return toDb (powerOf (t, from, to, false)); };   // both channels of a sine: its peak in dBFS
    std::vector<double> steps;
    for (double l = -60.0; l <= 0.0; l += 6.0) steps.push_back (l);
    const auto climb = tonePass (steps, 0.4);
    juce::Array<juce::var> curve;
    std::vector<double> gains;
    for (size_t i = 0; i < steps.size(); ++i)
    {
        const double lv = sineLevel (climb, 0.4 * (double) i + 0.28, 0.4 * (double) i + 0.4);
        gains.push_back (lv - steps[i]);
        juce::Array<juce::var> pair;
        pair.add (steps[i]);
        pair.add (r1 (lv));
        curve.add (pair);
    }
    o->setProperty ("level_curve_1khz_dbfs", curve);
    // under a tail the tone beats with its own repeats, a few dB either way that is not the plugin turning anything up or down
    const double least = tailed ? 6.0 : 0.7;
    const double quiet = gains[4];   // -36 dBFS: above a gate, below a compressor
    int bend = -1;
    for (size_t i = 5; i < gains.size() && bend < 0; ++i) if (std::abs (gains[i] - quiet) > least) bend = (int) i;
    bool squeezes = false;
    if (bend > 0)
    {
        const double change = gains.back() - quiet;
        squeezes = change < -least;
        // the slope at the top gives the ratio, and the line down that slope meets no change at the threshold
        const double slope = (gains.back() - gains[gains.size() - 2]) / 6.0, bent = steps[(size_t) bend - 1];
        const double meets = std::abs (slope) > 0.05 ? -change / slope : bent;
        const double from = meets > bent - 6.0 && meets < 0.0 ? meets : bent;
        const double ratio = 1.0 / std::max (0.02, 1.0 + slope);
        words.add (squeezes ? "turns loud sound down from about " + num (from, 0) + " dBFS up, " + (ratio > 15.0 ? juce::String ("like a limiter") : "about " + num (ratio) + ":1")
                            : juce::String ("turns loud sound up from about " + num (from, 0) + " dBFS (expansion)"));
    }
    if (gains[0] - quiet < -std::max (3.0, least)) words.add ("pushes quiet sound down (a gate or expander)");
    else if (gains[0] - quiet > std::max (1.5, least)) words.add ("lifts quiet sound");

    juce::Array<juce::var> dist;
    for (const double l : { -18.0, -6.0 })
    {
        Spectrum s (15);
        const double cycles = std::round (1000.0 * s.size / rate), f = cycles * rate / s.size;   // a whole number of cycles
        Audio t (2, seconds (0.5) + s.size);
        for (int i = 0; i < t.getNumSamples(); ++i)
            for (int c = 0; c < 2; ++c) t.setSample (c, i, (float) (std::pow (10.0, l / 20.0) * std::sin (juce::MathConstants<double>::twoPi * f * i / rate)));
        proc.reset();
        proc.run (t);
        const auto& p = s.power (t.getReadPointer (0), t.getNumSamples(), seconds (0.5));
        const auto around = [&] (int h) { double e = 0.0; for (int b = -2; b <= 2; ++b) e += p[(size_t) ((int) cycles * h + b)]; return e; };
        const double first = std::max (around (1), 1e-15);
        double sum = 0.0, best = 0.0;
        int bestAt = 0;
        for (int h = 2; h <= 10 && h * f < rate * 0.48; ++h)
        {
            const double e = around (h) / first;
            sum += e;
            if (e > best) { best = e; bestAt = h; }
        }
        const double percent = 100.0 * std::sqrt (sum);
        dist.add (object ({ { "input_dbfs", l }, { "thd_percent", percent < 0.001 ? 0.0 : std::round (percent * 1000.0) / 1000.0 }, { "strongest_harmonic", percent >= 0.01 ? juce::var (bestAt) : juce::var() } }));
        if (l > -10.0 && percent >= 0.1)
            words.add ("adds " + num (percent, percent < 1.0 ? 2 : 1) + " % harmonics to a -6 dBFS tone, mostly the " + (bestAt == 2 ? "2nd (warm)" : bestAt == 3 ? "3rd (edgier)" : juce::String (bestAt) + "th"));
    }
    o->setProperty ("harmonics", dist);
    if (tailed) o->setProperty ("note", "The plugin has a tail, so the level curve includes its echoes or reverb: a few dB of unevenness there is not compression.");

    // 4. a step from quiet to loud and back: how fast the gain follows
    if (squeezes)
    {
        const auto t = tonePass ({ -36.0, -36.0, 0.0, 0.0, -36.0, -36.0, -36.0, -36.0 }, 0.4);
        const auto gainAt = [&] (double s, double inDb) { return sineLevel (t, s, s + 0.002) - inDb; };
        const auto settle = [&] (double from, double inDb, double length)
        {
            const double a = gainAt (from + 0.002, inDb), z = gainAt (from + length - 0.01, inDb);
            if (std::abs (z - a) < 0.5) return -1.0;
            for (double s = 0.002; s < length; s += 0.001) if (std::abs (gainAt (from + s, inDb) - z) < 0.37 * std::abs (z - a)) return 1000.0 * s;
            return -1.0;
        };
        const double attack = settle (0.8, 0.0, 0.8), release = settle (1.6, -36.0, 1.6);
        o->setProperty ("gain_reduction", object ({ { "at_0_dbfs_db", r1 (quiet - gains.back()) }, { "attack_ms", attack >= 0.0 ? juce::var (r0 (attack)) : juce::var ("under 2") },
                                                    { "release_ms", release >= 0.0 ? juce::var (r0 (release)) : juce::var() } }));
        words.add (attack < 0.0 ? "it clamps at once (under 2 ms)" : "it takes hold in about " + num (attack, 0) + " ms" + (release >= 0.0 ? " and lets go in about " + num (release, 0) + " ms" : juce::String()));
    }

    {
        Audio quietIn (2, seconds (0.5));
        quietIn.clear();
        proc.reset();
        proc.run (quietIn);
        const double floor = toDb (powerOf (quietIn, 0.2, 0.5, false) / 2.0);
        if (floor > -100.0) { o->setProperty ("own_noise_dbfs", r1 (floor)); words.add ("makes noise of its own at " + num (floor, 0) + " dBFS"); }
    }
    if (bad) words.add ("WARNING: it put out samples that are not numbers");
    if (words.isEmpty()) words.add ("leaves the sound as it is with these settings");
    o->setProperty ("in_words", words.joinIntoString ("; "));
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Compare: what changed from A to B once both are equally loud, because the louder one always seems better.
// ---------------------------------------------------------------------------------------------------------------------------------------
inline juce::var compare (const Audio& a, double rateA, const Audio& b, double rateB)
{
    const auto ra = analyze::analyzeBuffer (a, rateA, "flat", -14.0), rb = analyze::analyzeBuffer (b, rateB, "flat", -14.0);
    if (ra.integratedLufs < -69.0 || rb.integratedLufs < -69.0)
        return object ({ { "in_words", ra.integratedLufs < -69.0 && rb.integratedLufs < -69.0 ? "Both are silent." : ra.integratedLufs < -69.0 ? "A is silent." : "B is silent." } });
    const double match = ra.integratedLufs - rb.integratedLufs;   // what brings B to A's loudness

    // the balance of each band inside its own mix; the difference is what is left after the levels are matched
    const auto bandsOf = [] (const Audio& x, double rate)
    {
        // the channels' powers are added, as the loudness that levels the two does: of a mono sum, a wider mix would have less of everything
        Bands p {};
        Spectrum s (12);
        const juce::int64 n = x.getNumSamples();
        std::vector<float> one ((size_t) n);
        for (int c = 0; c < x.getNumChannels(); ++c)
        {
            for (int i = 0; i < x.getNumSamples(); ++i) one[(size_t) i] = finite (x.getSample (c, i));
            for (juce::int64 i = 0; i < n; i += s.size / 2)
            {
                const auto& f = s.power (one.data(), n, i - s.size / 2);
                for (int k = 1; k < s.size / 2; ++k)
                    if (const double hz = k * rate / s.size; hz >= 20.0 && hz < 20000.0) p[(size_t) pdsp::bands::bandAt (hz)] += f[(size_t) k];
            }
        }
        for (double& v : p) v = toDb (v / std::max (1.0, (double) n / (s.size / 2)));
        return p;
    };
    const auto ba = bandsOf (a, rateA), bb = bandsOf (b, rateB);
    juce::StringArray words;
    auto bands = object ({});
    static const char* more[] = { "deeper sub", "fuller bass", "thicker low mids", "more midrange", "more presence", "more air" };
    static const char* less[] = { "less sub", "leaner bass", "clearer low mids", "less midrange", "softer presence", "less air" };
    for (size_t k = 0; k < ba.size(); ++k)
    {
        const bool heard = std::max (ba[k], bb[k]) > -90.0;
        const double d = heard ? bb[k] + match - ba[k] : 0.0;
        bands.getDynamicObject()->setProperty (pdsp::bands::kBands[k].name, r1 (juce::jlimit (-60.0, 60.0, d)));
        if (heard && std::abs (d) >= 1.0) words.add (juce::String (d > 0.0 ? more[k] : less[k]) + " (" + signedDb (juce::jlimit (-60.0, 60.0, d)) + ")");
    }
    const double plr = rb.plrDb - ra.plrDb, range = rb.lraLu - ra.lraLu;
    if (std::abs (plr) >= 1.0) words.add (plr < 0.0 ? "flatter peaks, less punch (" + num (-plr) + " dB less between peak and loudness)" : "more punch (" + num (plr) + " dB more between peak and loudness)");
    if (std::abs (range) >= 1.5) words.add (range < 0.0 ? "steadier from part to part" : "more contrast from part to part");
    const auto widthOf = [] (const Audio& x)
    {
        double m = 0.0, s = 0.0;
        if (x.getNumChannels() > 1)
            for (int i = 0; i < x.getNumSamples(); ++i)
            {
                const double l = finite (x.getSample (0, i)), r = finite (x.getSample (1, i));
                m += (l + r) * (l + r); s += (l - r) * (l - r);
            }
        return std::max (-60.0, toDb (s / std::max (m, 1e-12)));
    };
    const double wa = widthOf (a), wb = widthOf (b);
    if (std::abs (wb - wa) >= 1.0) words.add (wb > wa ? "wider" : "narrower");

    juce::var residual;
    if (std::abs (rateA - rateB) < 0.5 && std::abs (a.getNumSamples() - b.getNumSamples()) < (int) (0.1 * rateA))
    {
        const double g = std::pow (10.0, match / 20.0);
        double diff = 0.0, own = 0.0;
        for (int c = 0; c < std::min (a.getNumChannels(), b.getNumChannels()); ++c)
            for (int i = 0; i < std::min (a.getNumSamples(), b.getNumSamples()); ++i)
            {
                const double x = finite (a.getSample (c, i)), y = finite (b.getSample (c, i)) * g;
                diff += (x - y) * (x - y); own += x * x;
            }
        residual = r1 (std::max (-120.0, toDb (diff / std::max (own, 1e-12))));
    }
    const double louder = -match;
    juce::StringArray lines;
    lines.add (std::abs (louder) < 0.3 ? juce::String ("Equally loud.") : "B is " + num (std::abs (louder)) + (louder > 0.0 ? " LU louder" : " LU quieter") + ", which is taken out below.");
    if (! residual.isVoid() && (double) residual < -60.0) lines.add ("Apart from level the two are the same to the ear (the difference is " + num ((double) residual, 0) + " dB below the sound).");
    else lines.add (words.isEmpty() ? juce::String ("With the levels matched there is no difference above 1 dB in balance, punch or width.") : "With the levels matched, B has " + words.joinIntoString (", ") + ".");

    const auto side = [] (const analyze::AnalysisResult& r, double w)
    {
        return object ({ { "loudness_lufs", r1 (r.integratedLufs) }, { "true_peak_dbtp", r1 (r.truePeakDb) }, { "peak_to_loudness_db", r1 (r.plrDb) }, { "loudness_range_lu", r1 (r.lraLu) },
                         { "side_vs_mid_db", r1 (w) }, { "correlation", r2 (r.stereoCorrelationMean) }, { "seconds", r1 (r.durationSeconds) } });
    };
    return object ({ { "in_words", lines.joinIntoString (" ") }, { "b_minus_a_loudness_lu", r1 (louder) }, { "band_change_db_level_matched", bands },
                     { "peak_to_loudness_change_db", r1 (plr) }, { "width_change_db", r1 (wb - wa) }, { "difference_signal_db", residual }, { "a", side (ra, wa) }, { "b", side (rb, wb) } });
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// View: the sound as a picture, for a model that can look but not listen. Level over time on top, a spectrogram on a pitch-like scale below.
// ---------------------------------------------------------------------------------------------------------------------------------------
struct Mark { double seconds; juce::String label; };

inline juce::Image drawSound (const Audio& a, double rate, double startSeconds, double lengthSeconds, const juce::String& title, const std::vector<Mark>& marks)
{
    constexpr int w = 1100, h = 640, left = 52, right = 12, top = 30, wave = 110, gap = 22, foot = 26;
    juce::Image image (juce::Image::RGB, w, h, true, juce::SoftwareImageType());
    juce::Graphics g (image);
    const int pw = w - left - right, sy = top + wave + gap, sh = h - sy - foot;
    g.fillAll (juce::Colour (0xff101216));
    const juce::int64 n = a.getNumSamples(), first = (juce::int64) (startSeconds * rate);
    const double span = lengthSeconds * rate;

    const auto mono = monoOf (a);
    g.setColour (juce::Colour (0xff6fb7ff));
    for (int x = 0; x < pw; ++x)
    {
        float lo = 0.0f, hi = 0.0f;
        const juce::int64 s0 = first + (juce::int64) (span * x / pw), s1 = first + (juce::int64) (span * (x + 1) / pw);
        for (juce::int64 i = std::max<juce::int64> (0, s0); i < std::min (n, std::max (s1, s0 + 1)); ++i)
        {
            lo = std::min (lo, mono[(size_t) i]);
            hi = std::max (hi, mono[(size_t) i]);
        }
        const float mid = (float) top + wave * 0.5f, scale = wave * 0.5f;
        g.fillRect ((float) (left + x), mid - juce::jmin (1.0f, hi) * scale, 1.0f, juce::jmax (1.0f, (juce::jmin (1.0f, hi) - juce::jmax (-1.0f, lo)) * scale));
    }

    constexpr double loHz = 30.0;
    const double hiHz = std::min (20000.0, rate * 0.5);
    const auto hzAt = [&] (double y) { return loHz * std::pow (hiHz / loHz, 1.0 - y / sh); };
    const auto yOf = [&] (double hz) { return sy + sh * (1.0 - std::log (hz / loHz) / std::log (hiHz / loHz)); };
    // two resolutions: long windows for the bass, short ones above 700 Hz so drums stay sharp
    Spectrum slow (rate > 60000.0 ? 14 : 13), fast (rate > 60000.0 ? 12 : 11);
    const auto colour = [] (double v)   // dark blue, violet, orange, pale yellow
    {
        const auto t = (float) juce::jlimit (0.0, 1.0, v);
        const juce::Colour stops[] = { juce::Colour (0xff101216), juce::Colour (0xff3b1c6e), juce::Colour (0xffb0365f), juce::Colour (0xfff58b3a), juce::Colour (0xfffdf3b0) };
        const float p = t * 4.0f;
        const int i = juce::jmin (3, (int) p);
        return stops[i].interpolatedWith (stops[i + 1], p - (float) i);
    };
    juce::Image::BitmapData px (image, juce::Image::BitmapData::readWrite);
    for (int x = 0; x < pw; ++x)
    {
        const auto centre = first + (juce::int64) (span * (x + 0.5) / pw);
        const auto ps = slow.power (mono.data(), n, centre - slow.size / 2);
        const auto pf = fast.power (mono.data(), n, centre - fast.size / 2);
        for (int y = 0; y < sh; ++y)
        {
            const double hiF = hzAt (y), loF = hzAt (y + 1.0);
            const bool low = hiF < 700.0;
            const auto& p = low ? ps : pf;
            const double binHz = rate / (low ? slow.size : fast.size);
            double v = 0.0;
            for (int b = std::max (1, (int) std::round (loF / binHz)); b <= std::min ((int) p.size() - 1, std::max ((int) std::round (loF / binHz), (int) std::floor (hiF / binHz))); ++b) v = std::max (v, p[(size_t) b]);
            const double tilt = 3.0 * std::log2 (std::max (1.0, hiF / 100.0)) * 0.7;   // music falls with frequency; without this the top looks empty
            px.setPixelColour (left + x, sy + y, colour ((toDb (v) + tilt + 90.0) / 80.0));
        }
    }

    g.setFont (juce::FontOptions (13.0f));
    for (const double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
        if (hz < hiHz)
        {
            const float y = (float) yOf (hz);
            g.setColour (juce::Colours::white.withAlpha (0.14f));
            g.fillRect ((float) left, y, (float) pw, 1.0f);
            g.setColour (juce::Colour (0xffc8ced8));
            g.drawText (hz >= 1000.0 ? juce::String ((int) (hz / 1000.0)) + "k" : juce::String ((int) hz), 0, (int) y - 8, left - 6, 16, juce::Justification::centredRight);
        }
    g.drawText ("Hz", 0, sy - 18, left - 6, 16, juce::Justification::centredRight);
    static constexpr double ticks[] = { 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
    double tick = ticks[std::size (ticks) - 1];
    for (const double t : ticks) if (lengthSeconds / t <= 14.0) { tick = t; break; }
    for (double t = std::ceil (startSeconds / tick) * tick; t < startSeconds + lengthSeconds; t += tick)
    {
        const float x = (float) (left + pw * (t - startSeconds) / lengthSeconds);
        g.setColour (juce::Colours::white.withAlpha (0.14f));
        g.fillRect (x, (float) sy, 1.0f, (float) sh);
        g.setColour (juce::Colour (0xffc8ced8));
        g.drawText (juce::String (t, tick < 0.1 ? 2 : tick < 1.0 ? 1 : 0) + " s", (int) x - 30, h - foot + 4, 60, 16, juce::Justification::centred);
    }
    float freeFrom = 0.0f;
    for (const auto& m : marks)
    {
        if (m.seconds < startSeconds || m.seconds >= startSeconds + lengthSeconds) continue;
        const float x = (float) (left + pw * (m.seconds - startSeconds) / lengthSeconds);
        g.setColour (juce::Colour (0xff7fe0a8).withAlpha (0.6f));
        g.fillRect (x, (float) top, 1.0f, (float) (h - foot - top));
        if (x < freeFrom) continue;
        const int room = 14 + 8 * m.label.length();
        g.setColour (juce::Colour (0xff7fe0a8));
        g.drawText (m.label, (int) x + 3, top + wave + 3, room, 16, juce::Justification::centredLeft);
        freeFrom = x + (float) room;
    }
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (15.0f));
    g.drawText (title, left, 6, pw, 20, juce::Justification::centredLeft);
    return image;
}
} // namespace olympus::listen
