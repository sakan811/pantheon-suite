// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Listen.h"

#include <map>
#include <memory>

// The balance of a mix for somebody who cannot hear it: how loud each track is against the rest while it plays, where it stands, and how much of
// it is left once everything else plays too. analyze_audio's masking compares averages over the whole song in six bands; here the tracks are
// compared frame by frame in the 25 critical bands of hearing, so two parts that take turns do not count as covering each other.
namespace olympus::listen
{
inline constexpr int kCritical = 25;
inline constexpr std::array<double, kCritical + 1> kCriticalHz { 20, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500, 20000 };
inline constexpr double kFloorDb = -80.0;   // a cell quieter than this is not a sound anybody misses

struct Span { double start = 0.0, end = 0.0; juce::String name; };   // a named stretch, in seconds

// One track, cut into frames.
struct MixTrack
{
    juce::String name;
    using Cells = std::array<float, 2 * kCritical>;   // power per critical band: the left ear's, then the right's
    std::vector<Cells> frames;
    std::vector<double> loud;      // LUFS of each 400 ms block
    std::vector<bool> plays;       // of each block: within 30 dB of the track's own loudest
    double left = 0.0, right = 0.0, mid = 0.0, side = 0.0;
    double samplePeak = 0.0;
};

// The grid all tracks of a mix share.
struct MixGrid
{
    double rate = 48000.0;
    int samples = 0, order = 12, hop = 2048;
    std::vector<juce::int64> blocks;   // edges of the 400 ms blocks

    MixGrid (double r, int n) : rate (r), samples (n)
    {
        order = juce::jlimit (9, 15, (int) std::lround (std::log2 (rate * 0.085)));
        hop = std::max ((1 << order) / 2, n / 6000);   // a long song is read in more widely spaced frames, not in more memory
        const auto len = (juce::int64) std::max (1.0, rate * 0.4);
        for (juce::int64 e = 0; e < n; e += len) blocks.push_back (e);
        if (blocks.size() > 1 && n - blocks.back() < len / 2) blocks.pop_back();
        blocks.push_back (n);
    }
    size_t blockAt (juce::int64 sample) const { return (size_t) juce::jlimit<juce::int64> (0, (juce::int64) blocks.size() - 2, (std::upper_bound (blocks.begin(), blocks.end(), sample) - blocks.begin()) - 1); }
};

inline MixTrack readTrack (const juce::String& name, const Audio& a, const MixGrid& g)
{
    MixTrack t;
    t.name = name;
    const int n = std::min (a.getNumSamples(), g.samples);
    t.loud = loudnessPerBar (a, g.rate, g.blocks);
    if (a.getNumChannels() == 1) for (double& v : t.loud) if (v > kSilenceDb) v += 3.01;   // one channel is played by both speakers
    TrackBars marked { name, t.loud, {} };
    markPlaying (marked);
    t.plays = marked.playing;
    Spectrum spec (g.order);
    std::vector<float> ear ((size_t) n);
    t.frames.assign ((size_t) (g.samples / g.hop + 1), {});
    for (int c = 0; c < 2; ++c)
    {
        const float* x = a.getReadPointer (std::min (c, a.getNumChannels() - 1));
        double sum = 0.0;
        for (int i = 0; i < n; ++i)
        {
            ear[(size_t) i] = finite (x[i]);
            sum += (double) ear[(size_t) i] * ear[(size_t) i];
            t.samplePeak = std::max (t.samplePeak, (double) std::abs (ear[(size_t) i]));
        }
        (c == 0 ? t.left : t.right) = sum;
        for (size_t f = 0; f < t.frames.size(); ++f)
        {
            const auto& p = spec.power (ear.data(), n, (juce::int64) f * g.hop - spec.size / 2);
            int band = 0;
            for (int b = 1; b < spec.size / 2; ++b)
            {
                const double hz = b * g.rate / spec.size;
                if (hz < kCriticalHz[0]) continue;
                while (band < kCritical && hz >= kCriticalHz[(size_t) band + 1]) ++band;
                if (band == kCritical) break;
                t.frames[f][(size_t) (c * kCritical + band)] += (float) (p[(size_t) b] / 1.5);   // 1.5: the Hann window's noise bandwidth
            }
        }
    }
    const float* l = a.getReadPointer (0);
    const float* r = a.getReadPointer (std::min (1, a.getNumChannels() - 1));
    for (int i = 0; i < n; ++i)
    {
        const double x = finite (l[i]), y = finite (r[i]);
        t.mid += (x + y) * (x + y);
        t.side += (x - y) * (x - y);
    }
    return t;
}

inline double meanDb (double sum, double count) { return count > 0.0 ? toDb (sum / count) : kSilenceDb; }
inline double percentile (std::vector<double> v, double p)
{
    if (v.empty()) return 0.0;
    std::sort (v.begin(), v.end());
    return v[(size_t) std::lround (p * (double) (v.size() - 1))];
}

// How much of the sound in one band one ear can still follow, 0..1, `overDb` above what the others put there: nothing 6 dB under them, all of it
// 6 dB over, half at the same level.
inline double clearness (double overDb) { return juce::jlimit (0.0, 1.0, (overDb + 6.0) / 12.0); }

// `place` names a time (a bar number, or seconds); `spans` are the sections (none: the whole is one).
inline juce::var describeMix (const std::vector<MixTrack>& tracks, const MixGrid& g, const std::vector<Span>& spans, const std::function<juce::String (double)>& place, double placeSeconds)
{
    const size_t count = tracks.size(), blocks = g.blocks.size() - 1;
    // the power of a block's loudness; tracks add up as powers, which is right for parts that are not copies of each other
    const auto power = [&] (size_t t, size_t b) { return tracks[t].loud[b] > kSilenceDb ? std::pow (10.0, tracks[t].loud[b] / 10.0) : 0.0; };
    std::vector<double> total (blocks, 0.0);
    for (size_t t = 0; t < count; ++t) for (size_t b = 0; b < blocks; ++b) total[b] += power (t, b);

    struct Level { double loud = kSilenceDb, rest = kSilenceDb; int blocks = 0; };
    const auto levelIn = [&] (size_t t, double from, double to)
    {
        double own = 0.0, others = 0.0;
        Level l;
        for (size_t b = 0; b < blocks; ++b)
        {
            const double at = 0.5 * (double) (g.blocks[b] + g.blocks[b + 1]) / g.rate;
            if (! tracks[t].plays[b] || at < from || at >= to) continue;
            own += power (t, b);
            others += std::max (0.0, total[b] - power (t, b));
            ++l.blocks;
        }
        l.loud = meanDb (own, l.blocks);
        l.rest = meanDb (others, l.blocks);
        return l;
    };

    // who covers whom: per track, what it loses, to whom, in which band and when
    struct Loss { double sum = 0.0; std::array<double, kCritical> band {}; std::map<int, double> when; };
    std::vector<std::vector<Loss>> lost (count, std::vector<Loss> (count));
    std::vector<double> weight (count, 0.0), clear (count, 0.0);
    std::vector<std::array<double, kCritical>> weightBand (count), clearBand (count);
    for (auto& w : weightBand) w.fill (0.0);
    for (auto& w : clearBand) w.fill (0.0);
    const size_t frames = tracks.empty() ? 0 : tracks[0].frames.size();
    const double floorPower = std::pow (10.0, kFloorDb / 10.0);
    // a masker reaches up into the next band much more than down
    const auto spread = [] (const float* p, int b) { return (double) p[b] + (b > 0 ? 0.1 * p[b - 1] : 0.0) + (b + 1 < kCritical ? 0.003 * p[b + 1] : 0.0); };
    std::vector<double> reach (count);
    for (size_t f = 0; f < frames; ++f)
    {
        const double seconds = (double) f * g.hop / g.rate;
        const size_t block = g.blockAt ((juce::int64) f * g.hop);
        for (int b = 0; b < kCritical; ++b)
        {
            std::array<double, 2> sum { 0.0, 0.0 };
            for (int e = 0; e < 2; ++e)
                for (size_t t = 0; t < count; ++t)
                    sum[(size_t) e] += spread (tracks[t].frames[f].data() + e * kCritical, b);
            for (size_t t = 0; t < count; ++t)
            {
                if (! tracks[t].plays[block]) continue;
                const float* own = tracks[t].frames[f].data();
                double best = -1.0, p = 0.0;
                int ear = 0;
                for (int e = 0; e < 2; ++e)   // a part panned away from another is heard in the ear where it stands clearest
                {
                    const double mine = own[e * kCritical + b];
                    if (mine < floorPower) continue;
                    const double c = clearness (toDb (mine) - toDb (std::max (0.0, sum[(size_t) e] - spread (own + e * kCritical, b))));
                    if (c > best || (c >= best && mine > p)) { best = c; p = mine; ear = e; }
                }
                if (best < 0.0) continue;
                const double w = std::pow (p, 0.3);   // loudness as it is felt: ten times the power is twice as loud
                weight[t] += w;
                weightBand[t][(size_t) b] += w;
                clear[t] += w * best;
                clearBand[t][(size_t) b] += w * best;
                if (best >= 1.0) continue;
                double all = 0.0;
                for (size_t o = 0; o < count; ++o) all += reach[o] = o == t ? 0.0 : spread (tracks[o].frames[f].data() + ear * kCritical, b);
                if (all <= 0.0) continue;
                for (size_t o = 0; o < count; ++o)
                    if (const double part = w * (1.0 - best) * reach[o] / all; part > 0.0)
                    {
                        lost[t][o].sum += part;
                        lost[t][o].band[(size_t) b] += part;
                        lost[t][o].when[(int) (seconds / placeSeconds)] += part;
                    }
            }
        }
    }

    juce::Array<juce::var> rows;
    juce::StringArray notes;
    struct Rank { double rest; size_t track; };
    std::vector<Rank> order;
    double leftAll = 0.0, rightAll = 0.0;
    int centred = 0, heard = 0;
    juce::StringArray lowEnd;
    for (size_t t = 0; t < count; ++t)
    {
        const auto& tr = tracks[t];
        const auto whole = levelIn (t, -1.0, 1e12);
        if (whole.blocks == 0) { rows.add (object ({ { "track", tr.name }, { "heard", false } })); continue; }
        ++heard;
        order.push_back ({ whole.loud, t });
        leftAll += tr.left;
        rightAll += tr.right;
        std::vector<double> playing;
        for (size_t b = 0; b < blocks; ++b) if (tr.plays[b]) playing.push_back (tr.loud[b]);
        const double pan = (std::atan2 (std::sqrt (tr.right), std::sqrt (tr.left)) / (juce::MathConstants<double>::pi / 4.0) - 1.0) * 100.0;
        const double width = tr.mid > 0.0 ? toDb (tr.side / tr.mid) : 0.0;
        if (std::abs (pan) < 8.0 && width < -20.0) ++centred;

        // its balance: what share of its felt loudness is in each musical band
        std::array<double, pdsp::bands::kCount> share {};
        for (int b = 0; b < kCritical; ++b) share[(size_t) pdsp::bands::bandAt (std::sqrt (kCriticalHz[(size_t) b] * kCriticalHz[(size_t) b + 1]))] += weightBand[t][(size_t) b];
        juce::StringArray mostly;
        for (size_t k = 0; k < share.size(); ++k) if (weight[t] > 0.0 && share[k] / weight[t] >= 0.25) mostly.add (pdsp::bands::kBands[k].name);

        auto row = object ({ { "track", tr.name }, { "lufs_while_playing", r1 (whole.loud) }, { "plays_percent", r0 (100.0 * whole.blocks / (double) blocks) },
                             { "level_swing_db", r1 (percentile (playing, 0.9) - percentile (playing, 0.1)) }, { "sample_peak_db", r1 (toDb (tr.samplePeak * tr.samplePeak)) },
                             { "pan", r0 (pan) }, { "width_db", width <= -60.0 ? juce::var ("mono") : juce::var (r1 (width)) }, { "mostly_in", list (mostly) } });
        auto* o = row.getDynamicObject();
        if (whole.rest > -70.0) o->setProperty ("against_the_rest_db", r1 (whole.loud - whole.rest));
        const double part = weight[t] > 0.0 ? 100.0 * clear[t] / weight[t] : 100.0;
        o->setProperty ("clear_percent", r0 (part));

        std::vector<size_t> by;
        for (size_t c = 0; c < count; ++c) if (c != t && weight[t] > 0.0 && lost[t][c].sum / weight[t] >= 0.05) by.push_back (c);
        std::sort (by.begin(), by.end(), [&] (size_t x, size_t y) { return lost[t][x].sum > lost[t][y].sum; });
        juce::Array<juce::var> covered;
        juce::String first;
        for (size_t k = 0; k < by.size() && k < 3; ++k)
        {
            const auto& l = lost[t][by[k]];
            // the bands around the worst one that lose at least half as much
            int lo = (int) (std::max_element (l.band.begin(), l.band.end()) - l.band.begin()), hi = lo;
            const double worst = l.band[(size_t) lo];
            while (lo > 0 && l.band[(size_t) lo - 1] >= 0.5 * worst) --lo;
            while (hi + 1 < kCritical && l.band[(size_t) hi + 1] >= 0.5 * worst) ++hi;
            const auto when = std::max_element (l.when.begin(), l.when.end(), [] (const auto& x, const auto& y) { return x.second < y.second; });
            const auto range = num (kCriticalHz[(size_t) lo], 0) + "-" + num (kCriticalHz[(size_t) hi + 1], 0) + " Hz";
            const auto at = place ((when->first + 0.5) * placeSeconds);
            covered.add (object ({ { "by", tracks[by[k]].name }, { "takes_percent", r0 (100.0 * l.sum / weight[t]) }, { "mostly_at", range }, { "worst_at", at } }));
            if (k == 0) first = tracks[by[k]].name + " at " + range + ", most at " + at;
        }
        if (! covered.isEmpty()) o->setProperty ("covered", covered);
        if (part < 50.0 && first.isNotEmpty())
            notes.add (tr.name + " is largely buried: about " + num (part, 0) + " % of it stands clear, and it loses most to " + first + ".");

        if (spans.size() > 1)
        {
            juce::Array<juce::var> sections;
            double lo = 1e9, hi = -1e9;
            for (const auto& s : spans)
            {
                const auto l = levelIn (t, s.start, s.end);
                if (l.blocks == 0) continue;
                sections.add (object ({ { "section", s.name }, { "lufs", r1 (l.loud) }, { "against_the_rest_db", l.rest > -70.0 ? juce::var (r1 (l.loud - l.rest)) : juce::var ("alone") } }));
                if (l.rest > -70.0) { lo = std::min (lo, l.loud - l.rest); hi = std::max (hi, l.loud - l.rest); }
            }
            o->setProperty ("by_section", sections);
            if (hi - lo > 6.0) notes.add (tr.name + " moves " + num (hi - lo) + " dB against the rest from section to section: meant, or a fader to ride?");
        }
        double low = 0.0, any = 0.0;
        for (const auto& f : tr.frames)
            for (size_t b = 0; b < f.size(); ++b) { any += f[b]; if (b % kCritical == 0) low += f[b]; }
        if (low > 0.3 * any && whole.blocks * 5 > (int) blocks) lowEnd.add (tr.name);
        rows.add (row);
    }

    std::sort (order.begin(), order.end(), [] (const Rank& x, const Rank& y) { return x.rest > y.rest; });
    juce::StringArray ranked;
    for (const auto& r : order) ranked.add (tracks[r.track].name);
    if (lowEnd.size() > 1) notes.add (lowEnd.joinIntoString (" and ") + " all rest on the band below 100 Hz: one should own it, the others be high-passed or ducked.");
    if (heard > 3 && centred == heard) notes.add ("Every track is mono in the middle: nothing is placed to the sides.");
    if (leftAll > 0.0 && rightAll > 0.0 && std::abs (toDb (rightAll) - toDb (leftAll)) > 1.5)
        notes.add ("The tracks together lean to the " + juce::String (rightAll > leftAll ? "right" : "left") + " by " + num (std::abs (toDb (rightAll) - toDb (leftAll))) + " dB.");
    if (notes.isEmpty()) notes.add ("Nothing stands out: no track is buried, and the low end has one owner.");
    return object ({ { "loudest_first", list (ranked) }, { "tracks", rows }, { "notes", list (notes) },
                     { "how_to_read", "against_the_rest_db: the track's loudness minus that of all others together, only while it plays. clear_percent: how much of the track stands clear of the others, "
                                      "an estimate from the critical bands of hearing (6 dB over the others counts whole, 6 dB under not at all); a pad may sit at 40, a lead should not. "
                                      "pan: -100 left, 0 middle, 100 right. level_swing_db: from its quiet to its loud moments. Tracks are heard after their chains and faders, before their buses and the master." } });
}
} // namespace olympus::listen
