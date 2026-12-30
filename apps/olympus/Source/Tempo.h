// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

// The project's tempo and metre, plain C++ so the tests need no JUCE.
// Positions on the tempo side are quarter-note beats; positions on the timeline
// are samples at the session rate. A tempo change takes effect at its beat and
// audio never follows it (the grid does). A point marked `ramp` glides linearly
// in beats to the next point's bpm; the last point's ramp has nothing to glide
// to and is ignored. Beats before 0 run at the first tempo, so the mapping is
// linear there and invertible.
//
// Metres are a list of meter changes, each on a bar line (a 1-based bar), the
// first one at bar 1. Beat numbers in barBeatAt count quarter notes, whatever
// the denominator: 6/8 has three beats in a bar, the same as 3/4, because the
// metronome clicks on every quarter. That keeps one beat unit for the whole map.

namespace olympus
{
enum class Grid { Bar, Half, Quarter, Eighth, Sixteenth, ThirtySecond };
inline constexpr Grid kGrids[] = { Grid::Bar, Grid::Half, Grid::Quarter, Grid::Eighth, Grid::Sixteenth, Grid::ThirtySecond };

inline const char* gridName (Grid g)
{
    switch (g)
    {
        case Grid::Bar:          return "1 bar";
        case Grid::Half:         return "1/2";
        case Grid::Quarter:      return "1/4";
        case Grid::Eighth:       return "1/8";
        case Grid::Sixteenth:    return "1/16";
        case Grid::ThirtySecond: return "1/32";
    }
    return "1/4";
}

// Beat-time ticks: 1920 per quarter note, so a tick is an exact 1/1920 of a beat.
constexpr std::int64_t kTicksPerBeat = 1920;

inline std::int64_t beatsToTicks (double beats)
{
    return static_cast<std::int64_t> (std::llround (beats * static_cast<double> (kTicksPerBeat)));
}

inline double ticksToBeats (std::int64_t ticks)
{
    return static_cast<double> (ticks) / static_cast<double> (kTicksPerBeat);
}

struct TempoPoint
{
    double beat = 0.0; // quarter notes from the start of the project
    double bpm = 120.0;
    bool ramp = false; // glide linearly in beats to the next point's bpm
};

struct MeterPoint
{
    int bar = 1; // 1-based, always a bar line; the first meter is at bar 1
    int numerator = 4;
    int denominator = 4;
};

class TempoMap
{
public:
    static constexpr double kMinBpm = 20.0;
    static constexpr double kMaxBpm = 300.0;
    // Two tempo points closer than this are the same point (setTempo).
    static constexpr double kBeatEps = 1e-6;
    // Samples that land exactly on a grid line come out as that line, not the
    // one before it, even though beat arithmetic on samples is not exact.
    static constexpr double kGridEps = 1e-9;
    // A ramp whose slope is below this (bpm per beat) is a constant tempo; the
    // closed form divides by the slope.
    static constexpr double kSlopeEps = 1e-12;
    // The longest lists a request may hold, and the latest beat a point or a meter may start on. A request past them is
    // refused, so one call cannot make the map or the bar walk unbounded.
    static constexpr std::size_t kMaxPoints = 1000;
    static constexpr std::size_t kMaxMeters = 1000;
    static constexpr double kMaxBeat = 1.0e7;

    // Why a tempo map or a meter list is refused, and what would be accepted instead.
    struct Refusal
    {
        std::string why;
        std::string fix;
    };

    // A number as a refusal's reason shows it (the shortest form that reads back).
    static std::string numText (double v)
    {
        char buf[32];
        std::snprintf (buf, sizeof buf, "%g", v);
        return buf;
    }

    // Checks a whole tempo map (points and meters) before anything changes. Nothing is clamped: a value out of range is
    // refused with the range that would be accepted. The reasons count the points and meters from 0.
    static bool validate (const std::vector<TempoPoint>& points, const std::vector<MeterPoint>& meters, Refusal& refusal)
    {
        const auto refuse = [&refusal] (std::string why, std::string fix)
        {
            refusal = { std::move (why), std::move (fix) };
            return false;
        };

        if (points.empty())
            return refuse ("The tempo map has no points.", "Give at least one point at beat 0, e.g. [{\"beat\":0,\"bpm\":120}].");
        if (points.size() > kMaxPoints)
            return refuse ("The tempo map has " + std::to_string (points.size()) + " points; the most is 1000.", "Give at most 1000 tempo points.");
        if (meters.empty())
            return refuse ("The meter list is empty.", "Give a meter at bar 1, e.g. [{\"bar\":1,\"numerator\":4,\"denominator\":4}].");
        if (meters.size() > kMaxMeters)
            return refuse ("The meter list has " + std::to_string (meters.size()) + " meters; the most is 1000.", "Give at most 1000 meters.");

        for (std::size_t i = 0; i < points.size(); ++i)
        {
            const TempoPoint& p = points[i];
            const std::string at = "Tempo point " + std::to_string (i) + " ";
            if (! std::isfinite (p.beat) || ! std::isfinite (p.bpm))
                return refuse (at + "has a beat or a bpm that is not a finite number.", "Give finite numbers: the beat in quarter notes, the bpm from 20 to 300.");
            if (p.beat < 0.0 || p.beat > kMaxBeat)
                return refuse (at + "is at beat " + numText (p.beat) + "; a beat is 0 to 10000000.", "Put the point between beat 0 and beat 10000000.");
            if (p.bpm < kMinBpm || p.bpm > kMaxBpm)
                return refuse (at + "is " + numText (p.bpm) + " bpm; a tempo is 20 to 300 bpm.", "Use a tempo from 20 to 300 bpm (a value out of range is refused, not clamped).");
            if (i > 0 && ! (p.beat > points[i - 1].beat + kBeatEps))
                return refuse (at + "(beat " + numText (p.beat) + ") is not after the point before it (beat " + numText (points[i - 1].beat) + ").",
                               "Sort the points by beat, strictly increasing, one point per beat.");
        }
        if (points.front().beat != 0.0)
            return refuse ("The first tempo point is at beat " + numText (points.front().beat) + "; the first must be at beat 0, the start of the project.",
                           "Start the list with a point at beat 0.");

        for (std::size_t i = 0; i < meters.size(); ++i)
        {
            const MeterPoint& m = meters[i];
            const std::string at = "Meter " + std::to_string (i) + " ";
            if (i == 0 && m.bar != 1)
                return refuse (at + "starts at bar " + std::to_string (m.bar) + "; the first meter must start at bar 1.", "Start the list with a meter at bar 1.");
            if (i > 0 && m.bar <= meters[i - 1].bar)
                return refuse (at + "(bar " + std::to_string (m.bar) + ") is not after the meter before it (bar " + std::to_string (meters[i - 1].bar) + ").",
                               "Sort the meters by bar, strictly increasing, one meter per bar.");
            if (m.numerator < 1 || m.numerator > 32)
                return refuse (at + "has numerator " + std::to_string (m.numerator) + "; a bar has 1 to 32 beats.", "Use a numerator from 1 to 32.");
            if (! validDenominator (m.denominator))
                return refuse (at + "has denominator " + std::to_string (m.denominator) + ".", "Use a denominator of 1, 2, 4, 8, 16 or 32.");
        }

        TempoMap probe;
        probe.meters = meters;
        for (std::size_t i = 0; i < meters.size(); ++i)
            if (probe.meterStartBeat (i) > kMaxBeat)
                return refuse ("Meter " + std::to_string (i) + " starts at bar " + std::to_string (meters[i].bar) + ", past beat 10000000.",
                               "Put the meters before that bar.");
        return true;
    }

    double sampleRate = 48000.0;
    std::vector<TempoPoint> points { { 0.0, 120.0 } }; // sorted by beat, points[0].beat == 0
    std::vector<MeterPoint> meters { { 1, 4, 4 } };   // sorted by bar, meters[0].bar == 1

    static bool validDenominator (int den)
    {
        return den == 1 || den == 2 || den == 4 || den == 8 || den == 16 || den == 32;
    }

    static double beatsPerBarOf (const MeterPoint& m)
    {
        return m.numerator * 4.0 / m.denominator;
    }

    // The meter in force at a beat (a beat before 0 is the first meter).
    MeterPoint meterAtBeat (double beat) const
    {
        return meters[meterIndexAtBeat (beat)];
    }

    double beatsPerBarAt (double beat) const
    {
        return beatsPerBarOf (meterAtBeat (beat));
    }

    // Grid steps in beats. A bar is as long as the meter in force at `atBeat`.
    double gridBeats (Grid g, double atBeat) const
    {
        switch (g)
        {
            case Grid::Bar:          return beatsPerBarAt (atBeat);
            case Grid::Half:         return 2.0;
            case Grid::Quarter:      return 1.0;
            case Grid::Eighth:       return 0.5;
            case Grid::Sixteenth:    return 0.25;
            case Grid::ThirtySecond: return 0.125;
        }
        return 1.0;
    }

    double bpmAtBeat (double beat) const
    {
        if (points.empty())
            return 120.0;

        std::size_t i = 0;
        while (i + 1 < points.size() && points[i + 1].beat <= beat)
            ++i;

        const Segment s = segmentAt (i);
        return s.bpm + s.slope * std::max (0.0, beat - s.beat);
    }

    double bpmAtSample (double sample) const
    {
        return bpmAtBeat (samplesToBeats (sample));
    }

    double beatsToSamples (double beats) const
    {
        if (beats < 0.0)
            return beats * samplesPerBeat (firstBpm());

        // Walk the segments up to `beats`, adding each one's exact length.
        double samples = 0.0;
        for (std::size_t i = 0; i < points.size() && beats > points[i].beat; ++i)
        {
            const double end = i + 1 < points.size() ? std::min (beats, points[i + 1].beat) : beats;
            samples += segmentSamples (segmentAt (i), end - points[i].beat);
        }
        return samples;
    }

    double samplesToBeats (double samples) const
    {
        if (samples < 0.0)
            return samples / samplesPerBeat (firstBpm());

        // The inverse: find the segment the sample falls in, with the same
        // arithmetic beatsToSamples uses, so the two round-trip exactly.
        double elapsed = 0.0;
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            const Segment s = segmentAt (i);
            const bool last = i + 1 == points.size();
            const double length = last ? std::numeric_limits<double>::infinity()
                                       : segmentSamples (s, points[i + 1].beat - points[i].beat);

            if (samples <= elapsed + length)
                return points[i].beat + segmentBeats (s, samples - elapsed);

            elapsed += length;
        }
        return 0.0; // not reached: the last segment is unbounded
    }

    // Adds a tempo point, or replaces the bpm of the one at the same beat (its
    // ramp flag stays). Beat 0 (or anything within kBeatEps of it) always replaces the first point.
    void setTempo (double beat, double bpm)
    {
        if (! std::isfinite (beat) || ! std::isfinite (bpm))
            return;

        bpm = std::clamp (bpm, kMinBpm, kMaxBpm);
        beat = std::max (0.0, beat);

        if (beat <= kBeatEps)
        {
            if (points.empty())
                points.push_back ({ 0.0, bpm, false });
            points.front().bpm = bpm;
            return;
        }

        for (auto& p : points)
        {
            if (std::abs (p.beat - beat) <= kBeatEps)
            {
                p.bpm = bpm;
                return;
            }
        }

        points.push_back ({ beat, bpm, false });
        std::sort (points.begin(), points.end(), [] (const TempoPoint& a, const TempoPoint& b) { return a.beat < b.beat; });
    }

    // Whether the tempo glides from point `index` to the next one. The last point has nothing to glide to: refused.
    bool setRamp (int index, bool ramp)
    {
        if (index < 0 || index + 1 >= static_cast<int> (points.size()))
            return false;

        points[static_cast<std::size_t> (index)].ramp = ramp;
        return true;
    }

    // Whether point `i` glides to the next one (a ramp flag on the last point is ignored).
    bool rampsFrom (std::size_t i) const
    {
        return i + 1 < points.size() && points[i].ramp;
    }

    // A project needs format version 5 when a tempo ramps or there is a second meter; otherwise it is written as version 4.
    bool needsVersion5() const
    {
        if (meters.size() > 1)
            return true;
        for (std::size_t i = 0; i < points.size(); ++i)
            if (rampsFrom (i))
                return true;
        return false;
    }

    // The first point is the project's start and cannot go. Returns false for it
    // and for an index out of range.
    bool removeTempo (int index)
    {
        if (index <= 0 || index >= static_cast<int> (points.size()))
            return false;

        points.erase (points.begin() + index);
        points.back().ramp = false; // nothing to glide to any more: a tempo added later must not bring the glide back
        return true;
    }

    // Sets the meter from `bar` on (a bar line; bar 1 is the first meter). An
    // invalid denominator is refused (false); the numerator is clamped to 1..32.
    bool setMeter (int bar, int num, int den)
    {
        if (! validDenominator (den) || bar < 1)
            return false;

        num = std::clamp (num, 1, 32);
        for (auto& m : meters)
        {
            if (m.bar == bar)
            {
                m.numerator = num;
                m.denominator = den;
                return true;
            }
        }

        const MeterPoint added { bar, num, den };
        auto at = std::upper_bound (meters.begin(), meters.end(), added,
                                    [] (const MeterPoint& a, const MeterPoint& b) { return a.bar < b.bar; });
        meters.insert (at, added);
        return true;
    }

    // The first meter is the project's start and cannot go. Returns false for it and for an index out of range.
    bool removeMeter (int index)
    {
        if (index <= 0 || index >= static_cast<int> (meters.size()))
            return false;

        meters.erase (meters.begin() + index);
        return true;
    }

    // The first meter, the one a project with no other meter has: an invalid
    // denominator is ignored (the old one stays); the numerator is clamped to 1..32.
    void setSignature (int num, int den)
    {
        setMeter (1, num, den);
    }

    // The start beat of meter `index`: the bars before it, at their own lengths.
    double meterStartBeat (std::size_t index) const
    {
        double start = 0.0;
        for (std::size_t t = 0; t + 1 <= index && t + 1 < meters.size(); ++t)
            start += (meters[t + 1].bar - meters[t].bar) * beatsPerBarOf (meters[t]);
        return start;
    }

    // The beat of a bar line (1-based). Bars before the start are the first meter's.
    double beatOfBar (int bar) const
    {
        double start = 0.0;
        std::size_t j = 0;
        for (std::size_t t = 0; t + 1 < meters.size() && meters[t + 1].bar <= bar; ++t)
        {
            start += (meters[t + 1].bar - meters[t].bar) * beatsPerBarOf (meters[t]);
            j = t + 1;
        }
        return start + (static_cast<double> (bar) - meters[j].bar) * beatsPerBarOf (meters[j]);
    }

    // The bar line at or before a beat, in beats.
    double barStartBeatAt (double beats) const
    {
        double start = 0.0;
        const std::size_t j = meterIndexAtBeat (beats, &start);
        const double bpb = beatsPerBarOf (meters[j]);
        return start + std::floor ((beats - start) / bpb + kGridEps) * bpb;
    }

    // The first bar line at or after `startBeat + lengthBeats`, counted in whole bars from `startBeat` with the metres
    // in force, and never less than one bar. Clip lengths are whole bars this way.
    double barsEndAfter (double startBeat, double lengthBeats) const
    {
        const double target = startBeat + lengthBeats - kGridEps;
        double end = startBeat;
        do
        {
            end = barStartBeatAt (end) + beatsPerBarAt (end);
        } while (end < target);
        return end;
    }

    // The nearest grid line in beats, halfway going up.
    double snapBeat (double beats, Grid g) const
    {
        if (g == Grid::Bar)
        {
            const double bar0 = barStartBeatAt (beats);
            const double bpb = beatsPerBarAt (beats);
            return (beats - bar0) / bpb + kGridEps >= 0.5 ? bar0 + bpb : bar0;
        }

        const double step = gridBeats (g, beats);
        return std::floor (beats / step + 0.5 + kGridEps) * step;
    }

    // The grid line at or before a beat, in beats.
    double floorBeat (double beats, Grid g) const
    {
        if (g == Grid::Bar)
            return barStartBeatAt (beats);

        const double step = gridBeats (g, beats);
        return std::floor (beats / step + kGridEps) * step;
    }

    // The nearest grid line, halfway going up. Result is never before the start.
    double snapSample (double sample, Grid g) const
    {
        return gridLineSample (snapBeat (samplesToBeats (sample), g));
    }

    // The grid line at or before the sample. Result is never before the start.
    double floorSample (double sample, Grid g) const
    {
        return gridLineSample (floorBeat (samplesToBeats (sample), g));
    }

    struct BarBeat
    {
        int bar = 1;        // 1-based; 0 and below are the bars before the start
        int beat = 1;       // 1-based quarter note within the bar
        double fraction = 0.0; // 0..1 through that beat
    };

    BarBeat barBeatAt (double sample) const
    {
        const double beats = samplesToBeats (sample);
        double start = 0.0;
        const std::size_t j = meterIndexAtBeat (beats, &start);
        const double bpb = beatsPerBarOf (meters[j]);
        const double rel = beats - start;
        const double barIndex = std::floor (rel / bpb + kGridEps);
        const double pos = std::max (0.0, rel - barIndex * bpb);
        const int beatsInBar = std::max (1, static_cast<int> (std::ceil (bpb - kGridEps)));

        const int beatIndex = std::clamp (static_cast<int> (std::floor (pos + kGridEps)), 0, beatsInBar - 1);

        BarBeat result;
        // barIndex is unbounded (a timeline position can be huge either way): saturate both ends before the cast so it cannot overflow int
        result.bar = static_cast<int> (std::clamp (barIndex + meters[j].bar, static_cast<double> (std::numeric_limits<int>::min() + 2),
                                                   static_cast<double> (std::numeric_limits<int>::max())));
        result.beat = beatIndex + 1;
        result.fraction = std::clamp (pos - beatIndex, 0.0, 1.0);
        return result;
    }

    // One grid line: its beat, whether it is a bar line, and its 1-based bar and beat in that bar.
    struct GridLine
    {
        double beat = 0.0;
        bool isBar = false;
        int bar = 1;
        int beatInBar = 1;
    };

    // The grid lines from `fromBeat` to `toBeat` for a step in beats, in order. Below a bar the lines are the step's multiples from
    // each bar line, so they restart at every bar (a meter change moves the bars, not the lines). A step of a bar or more is whole
    // bars: N = the first meter's bars in the step, and every Nth bar line counted from bar 1 is a line. Meant for the paint, not the
    // audio thread: it allocates.
    std::vector<GridLine> gridLines (double fromBeat, double toBeat, double stepBeats) const
    {
        std::vector<GridLine> out;
        const double from = std::max (0.0, fromBeat);
        if (! (stepBeats > kBeatEps) || ! (toBeat >= from))
            return out;

        const double firstBpb = beatsPerBarAt (0.0);
        const bool wholeBars = stepBeats >= firstBpb - kGridEps;
        const int every = wholeBars ? std::max (1, static_cast<int> (std::lround (stepBeats / firstBpb))) : 1;

        for (double bs = barStartBeatAt (from); bs <= toBeat + kGridEps;)
        {
            double start = 0.0;
            const std::size_t j = meterIndexAtBeat (bs, &start);
            const double bpb = beatsPerBarOf (meters[j]);
            const int bar = meters[j].bar + static_cast<int> (std::lround ((bs - start) / bpb));

            if (wholeBars)
            {
                if ((bar - 1) % every == 0 && bs >= from - kGridEps)
                    out.push_back ({ bs, true, bar, 1 });
            }
            else
            {
                for (int k = 0; k * stepBeats < bpb - kGridEps; ++k)
                {
                    const double b = bs + k * stepBeats;
                    if (b > toBeat + kGridEps)
                        return out;
                    if (b < from - kGridEps)
                        continue;
                    out.push_back ({ b, k == 0, bar, static_cast<int> (std::floor (k * stepBeats + kGridEps)) + 1 });
                }
            }
            bs += bpb;
        }
        return out;
    }

    // Bar is 1-based; anything below 1 is the first bar.
    double sampleAtBar (int bar) const
    {
        return beatsToSamples (beatOfBar (std::max (1, bar)));
    }

    // "120 bpm 4/4", "120-140 bpm 4/4" when the tempo changes, and "120 bpm 4/4, 3/4" with several meters.
    std::string describe() const
    {
        double lo = firstBpm();
        double hi = lo;
        for (const auto& p : points)
        {
            lo = std::min (lo, p.bpm);
            hi = std::max (hi, p.bpm);
        }

        char bpmText[64];
        if (hi - lo < 1e-9)
            std::snprintf (bpmText, sizeof bpmText, "%g", lo);
        else
            std::snprintf (bpmText, sizeof bpmText, "%g-%g", lo, hi);

        std::string out = std::string (bpmText) + " bpm ";
        for (std::size_t i = 0; i < meters.size(); ++i)
        {
            char meterText[32];
            std::snprintf (meterText, sizeof meterText, "%s%d/%d", i == 0 ? "" : ", ", meters[i].numerator, meters[i].denominator);
            out += meterText;
        }
        return out;
    }

private:
    friend class TempoLookup;
    // One tempo segment: from `beat` at `bpm`, changing by `slope` bpm per beat (0 when constant).
    struct Segment
    {
        double beat = 0.0;
        double bpm = 120.0;
        double slope = 0.0;
    };

    double firstBpm() const
    {
        return points.empty() ? 120.0 : points.front().bpm;
    }

    Segment segmentAt (std::size_t i) const
    {
        const TempoPoint& p = points[i];
        Segment s { p.beat, p.bpm, 0.0 };
        if (p.ramp && i + 1 < points.size())
        {
            const double span = points[i + 1].beat - p.beat;
            if (span > kBeatEps)
                s.slope = (points[i + 1].bpm - p.bpm) / span;
            if (std::abs (s.slope) < kSlopeEps)
                s.slope = 0.0;
        }
        return s;
    }

    // Samples for `beats` (>= 0) of a segment. A ramp's closed form is the integral of 60 / bpm(x) over x:
    // 60 sr / k * log1p (k d / bpm0), so no numeric integration is needed.
    double segmentSamples (const Segment& s, double beats) const
    {
        if (s.slope == 0.0)
            return beats * samplesPerBeat (s.bpm);

        return 60.0 / s.slope * sampleRate * std::log1p (s.slope * beats / s.bpm);
    }

    // The inverse of segmentSamples: the beats that `samples` (>= 0) span in a segment.
    double segmentBeats (const Segment& s, double samples) const
    {
        if (s.slope == 0.0)
            return samples / samplesPerBeat (s.bpm);

        return s.bpm * std::expm1 (samples * s.slope / (60.0 * sampleRate)) / s.slope;
    }

    // The meter in force at a beat, and its start beat. Walks the list once: this runs on the audio thread.
    std::size_t meterIndexAtBeat (double beat, double* startOut = nullptr) const
    {
        double start = 0.0;
        std::size_t j = 0;
        for (std::size_t t = 0; t + 1 < meters.size(); ++t)
        {
            const double next = start + (meters[t + 1].bar - meters[t].bar) * beatsPerBarOf (meters[t]);
            if (next > beat + kGridEps)
                break;

            start = next;
            j = t + 1;
        }

        if (startOut != nullptr)
            *startOut = start;
        return j;
    }

    double samplesPerBeat (double bpm) const
    {
        return 60.0 / bpm * sampleRate;
    }

    double gridLineSample (double beats) const
    {
        return std::max (0.0, beatsToSamples (std::max (0.0, beats)));
    }
};

// A tempo map that stays as it is, for very many conversions (an import can ask for millions under 1000 points): it converts as TempoMap does
// but looks the sample of each point up instead of walking the map. The two are the same sums, yet a compiler may round them apart in the last
// bits (4e-9 samples at 12 million, measured), so what must be equal is converted by one of them.
class TempoLookup
{
public:
    explicit TempoLookup (const TempoMap& tempo) : map (tempo), starts { 0.0 }
    {
        for (std::size_t i = 0; i + 1 < map.points.size(); ++i)
            starts.push_back (starts.back() + map.segmentSamples (map.segmentAt (i), map.points[i + 1].beat - map.points[i].beat));
    }

    const TempoMap& tempo() const { return map; }

    double beatsToSamples (double beats) const
    {
        const auto next = std::lower_bound (map.points.begin(), map.points.end(), beats, [] (const TempoPoint& p, double b) { return p.beat < b; });
        if (next == map.points.begin()) return map.beatsToSamples (beats);   // at or before the first point
        const auto i = (std::size_t) (next - map.points.begin()) - 1;
        return starts[i] + map.segmentSamples (map.segmentAt (i), beats - map.points[i].beat);
    }

    double samplesToBeats (double samples) const
    {
        if (! (samples >= 0.0) || map.points.empty()) return map.samplesToBeats (samples);
        const auto i = (std::size_t) (std::lower_bound (starts.begin() + 1, starts.end(), samples) - starts.begin()) - 1;
        return map.points[i].beat + map.segmentBeats (map.segmentAt (i), samples - starts[i]);
    }

private:
    TempoMap map;
    std::vector<double> starts;   // the sample each point lies on
};
}
