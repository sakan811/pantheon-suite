// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Listen.h"
#include "Tempo.h"

#include <pantheon/dsp/TruePeak.h>

#include <optional>

// When things happen, for somebody who cannot hear: the numbers of a mix step by step with its worst moments (over time), and how the attacks of
// each part sit against the grid and against each other (rhythm). Averages over a song hide both.
namespace olympus::listen
{
// ---------------------------------------------------------------------------------------------------------------------------------------
// Over time.
// ---------------------------------------------------------------------------------------------------------------------------------------
struct Step
{
    double truePeakDb = kSilenceDb, crestDb = 0.0, correlation = 1.0;
    bool measured = false;      // correlation: both channels carry something
    juce::int64 peakAt = 0;     // sample
    int clipped = 0;            // samples at full scale or over
};

// The peak between the samples is only looked for near the loud ones: a peak between samples stands beside a high sample, and the reader costs hundreds
// of multiplications a sample.
inline std::vector<Step> stepsOf (const Audio& a, const std::vector<juce::int64>& edges)
{
    std::vector<Step> out (edges.size() > 1 ? edges.size() - 1 : 0);
    const int n = a.getNumSamples(), chans = std::min (2, a.getNumChannels());
    for (size_t s = 0; s < out.size(); ++s)
    {
        const int from = (int) std::min<juce::int64> (n, edges[s]), to = (int) std::min<juce::int64> (n, edges[s + 1]);
        double top = 0.0, sum = 0.0, best = 0.0;
        std::array<double, 2> own { 0.0, 0.0 };
        double cross = 0.0;
        for (int c = 0; c < chans; ++c)
            for (int i = from; i < to; ++i)
            {
                const double x = finite (a.getSample (c, i));
                own[(size_t) c] += x * x;
                top = std::max (top, std::abs (x));
                if (std::abs (x) >= 0.99999) ++out[s].clipped;
            }
        for (int i = from; chans > 1 && i < to; ++i) cross += (double) finite (a.getSample (0, i)) * finite (a.getSample (1, i));
        sum = (own[0] + own[1]) / std::max (1, chans);
        if (top <= 0.0) continue;
        for (int c = 0; c < chans; ++c)
        {
            pdsp::TruePeakReader reader;
            const float* x = a.getReadPointer (c);
            for (int i = std::max (0, from - pdsp::kTruePeakTaps); i < to + pdsp::kTruePeakDelay; ++i)
            {
                const int centre = i - pdsp::kTruePeakDelay;
                const auto level = [&] (int k) { return k >= 0 && k < n ? std::abs (finite (x[k])) : 0.0f; };
                const bool look = centre >= from && centre < to && std::max ({ level (centre - 1), level (centre), level (centre + 1), level (centre + 2) }) > 0.5 * top;
                const double p = reader.push (i < n ? (double) finite (x[i]) : 0.0, look);
                if (centre >= from && centre < to && p > best) { best = p; out[s].peakAt = centre; }
            }
        }
        out[s].truePeakDb = toDb (best * best);
        out[s].crestDb = toDb (top * top) - toDb (sum / std::max (1, to - from));
        if (chans > 1 && own[0] > 1e-9 && own[1] > 1e-9) { out[s].correlation = cross / std::sqrt (own[0] * own[1]); out[s].measured = true; }
    }
    return out;
}

// `edges` cut the sound into steps; `label` names a sample ("bar 5", "12.3 s").
inline juce::var overTime (const Audio& a, double rate, const std::vector<juce::int64>& edges, const std::function<juce::String (juce::int64)>& label)
{
    auto bars = barFeatures (a, rate, edges);
    const auto steps = stepsOf (a, edges);
    for (size_t s = 0; s < bars.size(); ++s)   // the weighting filter rings on into a silence
        if (steps[s].truePeakDb <= -90.0) bars[s].lufs = kSilenceDb;
    juce::Array<juce::var> rows;
    const auto level = [] (double v) { return v > -90.0 ? juce::var (r1 (v)) : juce::var(); };   // silence has no level: null
    for (size_t s = 0; s < bars.size(); ++s)
    {
        juce::Array<juce::var> row { r2 ((double) edges[s] / rate), label (edges[s]), level (bars[s].lufs), level (steps[s].truePeakDb), bars[s].lufs > -90.0 ? juce::var (r1 (steps[s].crestDb)) : juce::var() };
        for (const double b : bars[s].bandDb) row.add (level (b));
        row.add (bars[s].lufs > -90.0 && bars[s].widthDb > -60.0 ? juce::var (r1 (bars[s].widthDb)) : juce::var());
        row.add (steps[s].measured ? juce::var (r2 (steps[s].correlation)) : juce::var());
        row.add (r0 (bars[s].onsets));
        rows.add (row);
    }
    juce::Array<juce::var> columns { "seconds", "at", "lufs", "true_peak_db", "crest_db" };
    for (const auto& b : pdsp::bands::kBands) columns.add (juce::String (b.name) + "_db");
    for (const char* c : { "width_db", "correlation", "attacks" }) columns.add (c);

    // the moments a listener would stop at
    juce::Array<juce::var> peaks;
    std::vector<size_t> byPeak, loud;
    for (size_t s = 0; s < steps.size(); ++s)
    {
        if (steps[s].truePeakDb > -90.0) byPeak.push_back (s);
        if (bars[s].lufs > -60.0) loud.push_back (s);
    }
    std::stable_sort (byPeak.begin(), byPeak.end(), [&] (size_t x, size_t y) { return steps[x].truePeakDb > steps[y].truePeakDb; });
    for (size_t k = 0; k < byPeak.size() && k < 5; ++k)
    {
        const auto& s = steps[byPeak[k]];
        peaks.add (object ({ { "db", r1 (s.truePeakDb) }, { "seconds", r2 ((double) s.peakAt / rate) }, { "at", label (s.peakAt) } }));
    }
    auto moments = object ({ { "highest_true_peaks", peaks } });
    auto* m = moments.getDynamicObject();
    juce::StringArray said;
    const auto where = [&] (size_t s) { return object ({ { "lufs", r1 (bars[s].lufs) }, { "at", label (edges[s]) } }); };
    if (! loud.empty())
    {
        const auto less = [&] (size_t x, size_t y) { return bars[x].lufs < bars[y].lufs; };
        const auto hi = *std::max_element (loud.begin(), loud.end(), less), lo = *std::min_element (loud.begin(), loud.end(), less);
        m->setProperty ("loudest", where (hi));
        m->setProperty ("quietest", where (lo));
        if (loud.size() > 3)
        {
            // a peak that stands out: one hit sets the ceiling of the whole song
            if (byPeak.size() > 3 && steps[byPeak[0]].truePeakDb - steps[byPeak[2]].truePeakDb > 2.0)
                said.add ("One moment peaks " + num (steps[byPeak[0]].truePeakDb - steps[byPeak[2]].truePeakDb) + " dB over almost everything else, at " + label (steps[byPeak[0]].peakAt)
                          + ": turn that hit down and the whole song can be louder.");
            // the balance: where a band leaves the level it usually has against the whole
            for (size_t k = 0; k < bars[0].bandDb.size(); ++k)
            {
                std::vector<double> share;
                for (const size_t s : loud) share.push_back (std::max (-60.0, bars[s].bandDb[k] - bars[s].lufs));
                auto sorted = share;
                std::nth_element (sorted.begin(), sorted.begin() + (std::ptrdiff_t) sorted.size() / 2, sorted.end());
                const double usual = sorted[sorted.size() / 2];
                const size_t at = (size_t) (std::max_element (share.begin(), share.end()) - share.begin());
                if (usual > -30.0 && share[at] - usual > 5.0)
                    said.add (juce::String (pdsp::bands::kBands[k].name) + " stands " + num (share[at] - usual) + " dB above its usual share at " + label (edges[loud[at]]) + ".");
            }
        }
    }
    int clipped = 0;
    size_t firstClip = steps.size();
    for (size_t s = 0; s < steps.size(); ++s) if (steps[s].clipped > 0) { clipped += steps[s].clipped; firstClip = std::min (firstClip, s); }
    if (clipped > 0) said.add (juce::String (clipped) + " samples are at full scale, the first at " + label (edges[firstClip]) + ".");
    juce::StringArray phase, silent;
    for (size_t s = 0; s < steps.size(); ++s)
    {
        if (steps[s].measured && bars[s].lufs > -60.0 && steps[s].correlation < 0.0 && phase.size() < 6) phase.add (label (edges[s]));
        if (bars[s].lufs <= -60.0 && silent.size() < 6) silent.add (label (edges[s]));
    }
    if (! phase.isEmpty()) said.add ("The sides work against each other (it thins out in mono) at " + phase.joinIntoString (", ") + ".");
    if (! silent.isEmpty()) said.add ("Silent or nearly at " + silent.joinIntoString (", ") + ".");
    if (said.isEmpty()) said.add ("No single moment stands out.");
    return object ({ { "columns", columns }, { "rows", rows }, { "moments", moments }, { "notes", list (said) },
                     { "how_to_read", "One row per step, in the order of 'columns'; null: nothing to measure (silence, or a mono sound for the width). lufs is ungated, so a quiet step reads quiet." } });
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Rhythm.
// ---------------------------------------------------------------------------------------------------------------------------------------
struct Hit { double beat = 0.0, seconds = 0.0, strength = 0.0; };   // strength: dB for a sound, velocity for a note
struct Part { juce::String name; bool notes = false; std::vector<Hit> hits; };   // hits in time order

// The attacks of a sound with how loud each is (its peak over the next 50 ms).
inline std::vector<Hit> hitsOf (const Audio& a, double rate, const TempoMap& tempo, juce::int64 origin)
{
    std::vector<Hit> out;
    const auto mono = monoOf (a);
    const juce::int64 n = (juce::int64) mono.size();
    float top = 0.0f;
    for (const float x : mono) top = std::max (top, std::abs (x));
    std::vector<const float*> chans { mono.data() };
    for (const auto t : pdsp::detectTransients (chans, n, rate))
    {
        float peak = 0.0f;
        for (juce::int64 i = t; i < std::min (n, t + (juce::int64) (0.05 * rate)); ++i) peak = std::max (peak, std::abs (mono[(size_t) i]));
        if (peak < 0.01f * top) continue;   // 40 dB under the loudest: a ripple in a tail, not a hit
        out.push_back ({ tempo.samplesToBeats ((double) (t - origin)), (double) t / rate, toDb ((double) peak * peak) });
    }
    return out;
}

// A tempo guessed from a recording drifts off the beat after a minute; the attacks themselves say it exactly. Finds the tempo near `bpm` (within `range`)
// at which most of them fall on one grid of sixteenths, and where that grid starts. `fit` is 0..1, 1 when every attack is on it.
struct GridFit { double bpm = 0.0, startSeconds = 0.0, fit = 0.0; };
inline GridFit fitGrid (const std::vector<Hit>& hits, double bpm, double range)
{
    GridFit best { bpm, hits.empty() ? 0.0 : hits.front().seconds, 0.0 };
    if (hits.size() < 4) return best;
    const double length = hits.back().seconds - hits.front().seconds;
    const double step = 0.05 * 60.0 / (4.0 * std::max (1.0, length));   // a twentieth of a sixteenth over the whole length
    const int each = juce::jlimit (0, 4000, (int) (range * bpm / step));
    for (int k = -each; k <= each; ++k)
    {
        const double b = bpm + k * (each > 0 ? range * bpm / each : 0.0), sixteenth = 15.0 / b;
        double c = 0.0, s = 0.0;
        for (const auto& h : hits)
        {
            const double phase = juce::MathConstants<double>::twoPi * h.seconds / sixteenth;
            c += std::cos (phase);
            s += std::sin (phase);
        }
        const double fit = std::sqrt (c * c + s * s) / (double) hits.size();
        if (fit <= best.fit + 1e-9) continue;
        double start = std::atan2 (s, c) / juce::MathConstants<double>::twoPi * sixteenth;   // the grid line nearest to the first attack
        start += std::round ((hits.front().seconds - start) / sixteenth) * sixteenth;
        best = { b, start, fit };
    }
    return best;
}

inline double medianOf (std::vector<double> v)
{
    if (v.empty()) return 0.0;
    std::nth_element (v.begin(), v.begin() + (std::ptrdiff_t) v.size() / 2, v.end());
    return v[v.size() / 2];
}
inline double spreadOf (const std::vector<double>& v)
{
    if (v.size() < 2) return 0.0;
    double mean = 0.0, sum = 0.0;
    for (const double x : v) mean += x / (double) v.size();
    for (const double x : v) sum += (x - mean) * (x - mean);
    return std::sqrt (sum / (double) (v.size() - 1));
}

inline juce::String early (double ms) { return num (std::abs (ms), 0) + " ms " + (ms < 0.0 ? "early" : "late"); }

inline juce::var describeRhythm (const std::vector<Part>& parts, const TempoMap& tempo)
{
    juce::Array<juce::var> rows, pairs;
    juce::StringArray said;
    const double barBeats = TempoMap::beatsPerBarOf (tempo.meters.front());
    const int steps = std::max (1, (int) std::lround (barBeats * 4.0));
    for (const auto& p : parts)
    {
        if (p.hits.size() < 2) { rows.add (object ({ { "track", p.name }, { "attacks", (int) p.hits.size() } })); continue; }
        // which grid: the one the attacks are nearest to, measured against what random attacks would give; the coarser one when both are as good
        struct Grid { double beats; const char* name; };
        static constexpr Grid kGrids[] = { { 0.5, "eighths" }, { 1.0 / 3.0, "eighth triplets" }, { 0.25, "sixteenths" }, { 1.0 / 6.0, "sixteenth triplets" } };
        const Grid* grid = nullptr;
        double bestMiss = 1.0;
        for (const auto& g : kGrids)
        {
            double miss = 0.0;
            for (const auto& h : p.hits) miss += std::abs (h.beat / g.beats - std::round (h.beat / g.beats)) / (0.25 * (double) p.hits.size());   // random: 1
            if (grid == nullptr || miss < bestMiss - 0.08) { grid = &g; bestMiss = miss; }
        }
        // swing: where the off-beat eighths really fall, as a share of the beat (50 straight, 67 a triplet)
        std::vector<double> off;
        for (const auto& h : p.hits)
            if (const double f = h.beat - std::floor (h.beat); f > 0.4 && f < 0.76) off.push_back (f);
        const double swing = medianOf (off);
        const bool swung = off.size() >= 4 && off.size() * 6 >= p.hits.size() && swing > 0.54 && swing < 0.72 && spreadOf (off) < 0.04;

        std::vector<double> miss, strength;
        int close = 0;
        for (const auto& h : p.hits)
        {
            double line = std::round (h.beat / grid->beats) * grid->beats;
            if (swung)   // the swung place is where the off-beat belongs
            {
                const double whole = std::floor (h.beat), f = h.beat - whole;
                line = f > 0.4 && f < 0.76 ? whole + swing : std::round (h.beat * 4.0) / 4.0;
            }
            const double ms = (tempo.beatsToSamples (h.beat) - tempo.beatsToSamples (line)) / tempo.sampleRate * 1000.0;
            miss.push_back (ms);
            strength.push_back (h.strength);
            if (std::abs (ms) <= 10.0) ++close;
        }
        const double typical = medianOf (miss), spread = spreadOf (miss);

        // the pattern of a bar: how often each sixteenth is played in the bars where the part plays
        std::vector<int> count ((size_t) steps, 0);
        std::vector<int> barsPlayed;
        for (const auto& h : p.hits)
        {
            const double line = std::round (h.beat * 4.0) / 4.0;
            const auto at = tempo.barBeatAt (tempo.beatsToSamples (line + 1e-6));
            const int step = (int) std::floor ((at.beat - 1 + at.fraction) * 4.0 + 0.01);
            if (barsPlayed.empty() || barsPlayed.back() != at.bar) barsPlayed.push_back (at.bar);
            if (juce::isPositiveAndBelow (step, steps)) ++count[(size_t) step];
        }
        juce::String pattern;
        for (int s = 0; s < steps; ++s)
        {
            if (s > 0 && s % 4 == 0) pattern << " ";
            const double often = (double) count[(size_t) s] / (double) std::max<size_t> (1, barsPlayed.size());
            pattern << (often >= 0.75 ? "X" : often >= 0.3 ? "x" : ".");
        }

        const bool loose = bestMiss > 0.7;   // near enough to random: no grid
        auto row = object ({ { "track", p.name }, { "read_from", p.notes ? "notes" : "sound" }, { "attacks", (int) p.hits.size() }, { "attacks_per_bar", r1 ((double) p.hits.size() / (double) std::max<size_t> (1, barsPlayed.size())) },
                             { "grid", loose ? "none" : grid->name }, { "pattern_of_a_bar", pattern } });
        auto* o = row.getDynamicObject();
        if (! loose)
        {
            o->setProperty ("typical_offset_ms", r1 (typical));
            o->setProperty ("spread_ms", r1 (spread));
            o->setProperty ("within_10_ms_percent", r0 (100.0 * close / (double) p.hits.size()));
        }
        if (swung) o->setProperty ("swing_percent", r0 (swing * 100.0));
        o->setProperty (p.notes ? "velocity_spread" : "hit_level_spread_db", r1 (spreadOf (strength)));
        rows.add (row);
        if (loose) said.add (p.name + " follows no grid at this tempo: held or free playing, or the tempo is not the song's.");
        else if (p.hits.size() >= 8)
        {
            if (std::abs (typical) >= 12.0) said.add (p.name + " sits " + early (typical) + (typical < 0.0 ? ": it pushes." : ": it lays back."));
            if (spread > 20.0) said.add (p.name + " is loose: its attacks scatter by " + num (spread, 0) + " ms.");
            if (spreadOf (strength) < (p.notes ? 1.0 : 0.3) && spread < 1.0) said.add (p.name + " is machine-even in time and level: vary the accents if it should feel played.");
        }
        if (swung) said.add (p.name + " swings: its off-beats fall at " + num (swing * 100.0, 0) + " % of the beat (50 is straight, 67 a triplet).");
    }

    // parts that hit together: by how much one is behind the other
    struct Pair { int shared; juce::var row; };
    std::vector<Pair> found;
    for (size_t i = 0; i < parts.size(); ++i)
        for (size_t j = i + 1; j < parts.size(); ++j)
        {
            std::vector<double> gaps;
            size_t k = 0;
            for (const auto& h : parts[i].hits)
            {
                while (k + 1 < parts[j].hits.size() && std::abs (parts[j].hits[k + 1].seconds - h.seconds) <= std::abs (parts[j].hits[k].seconds - h.seconds)) ++k;
                if (k < parts[j].hits.size())
                    if (const double gap = (parts[j].hits[k].seconds - h.seconds) * 1000.0; std::abs (gap) <= 45.0) gaps.push_back (gap);
            }
            if (gaps.size() < 4) continue;
            const double typical = medianOf (gaps), spread = spreadOf (gaps);
            found.push_back ({ (int) gaps.size(), object ({ { "a", parts[i].name }, { "b", parts[j].name }, { "hit_together", (int) gaps.size() }, { "b_after_a_ms", r1 (typical) }, { "spread_ms", r1 (spread) } }) });
            if (std::abs (typical) >= 10.0 && spread < std::max (8.0, std::abs (typical)))
                said.add (parts[j].name + " lands " + num (std::abs (typical), 0) + " ms " + (typical > 0.0 ? "after " : "before ") + parts[i].name + " where both hit: past 10 to 20 ms that is heard as two hits, not one.");
        }
    std::stable_sort (found.begin(), found.end(), [] (const Pair& x, const Pair& y) { return x.shared > y.shared; });
    for (size_t k = 0; k < found.size() && k < 15; ++k) pairs.add (found[k].row);
    if (said.isEmpty()) said.add ("The parts are on the grid and together.");
    return object ({ { "tracks", rows }, { "together", pairs }, { "notes", list (said) },
                     { "how_to_read", "typical_offset_ms: + is behind the grid, - ahead. pattern_of_a_bar: one mark per sixteenth, a space at every beat; X in most bars, x in some, . seldom or never. "
                                      "An attack read from sound is placed to about 5 ms; notes are exact." } });
}
} // namespace olympus::listen
