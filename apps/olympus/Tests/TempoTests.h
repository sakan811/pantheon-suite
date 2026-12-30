// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// Checks for olympus::TempoMap (Source/Tempo.h). 48 kHz throughout.

#include "Check.h"
#include "Tempo.h"

#include <cmath>
#include <cstdint>
#include <string>

inline bool tempoNear (double a, double b, double tolerance = 1e-6)
{
    return std::abs (a - b) <= tolerance;
}

// Checks for olympus::TempoMap (Source/Tempo.h). 48 kHz throughout.
inline void tempoChecks()
{
    using olympus::Grid;
    using olympus::TempoMap;

    // 120 bpm: one beat is 0.5 s, 24000 samples at 48 kHz.
    {
        TempoMap m;
        test::check (m.beatsToSamples (1.0) == 24000.0, "120 bpm: one beat is 24000 samples");
        test::check (m.beatsToSamples (4.0) == 96000.0, "120 bpm: one bar of 4/4 is 96000 samples");
        test::check (m.samplesToBeats (24000.0) == 1.0, "120 bpm: 24000 samples is one beat");
        test::check (m.bpmAtBeat (3.5) == 120.0 && m.bpmAtSample (1.0e6) == 120.0, "single tempo: bpm everywhere");
    }

    // The lookup an import uses gives the map's own numbers, to far less than the 1/1024 sample it rounds to: at each point, beside it, between, before 0 and past the end.
    {
        TempoMap m;
        m.points.clear();
        for (int i = 0; i < 300; ++i) m.points.push_back ({ i * 1.37, 60.0 + (i * 37) % 160, i % 3 != 0 });
        const olympus::TempoLookup lookup (m), one { TempoMap {} };
        double samplesOff = 0.0, beatsOff = 0.0;
        std::string first;   // the first input that differs, for whoever reads a failure on another machine
        const auto compare = [&] (const char* which, const TempoMap& a, const olympus::TempoLookup& b, double beat)
        {
            const auto differ = [&] (const char* what, double at, double x, double y, double& most)
            {
                if (x == y) return;
                most = std::isfinite (x - y) ? std::max (most, std::abs (x - y)) : 1.0e300;
                if (first.empty()) first = std::string (which) + test::fmt (" %s of %.17g: %.17g and %.17g", what, at, x, y);
            };
            const double s = a.beatsToSamples (beat);
            differ ("samples", beat, s, b.beatsToSamples (beat), samplesOff);
            for (const double at : { s, std::nextafter (s, -1.0e18), std::nextafter (s, 1.0e18) }) differ ("beats", at, a.samplesToBeats (at), b.samplesToBeats (at), beatsOff);
        };
        for (const auto& p : m.points)
            for (const double beat : { p.beat, std::nextafter (p.beat, -1.0e9), std::nextafter (p.beat, 1.0e9), p.beat + 0.61, p.beat - 500.0, p.beat + 500.0 })
            {
                compare ("300 points,", m, lookup, beat);
                compare ("one point,", {}, one, beat);
            }
        test::check (samplesOff <= 1.0e-6 && beatsOff <= 1.0e-9,
                     test::fmt ("TempoLookup converts like the map, within a millionth of a sample, at 1800 beats of 300 points and of one: %.3g samples and %.3g beats apart ", samplesOff, beatsOff) + first);
    }

    // Samples -> beats -> samples, and beats -> samples -> beats, at many points.
    {
        TempoMap m;
        m.setTempo (8.0, 60.0);
        m.setTempo (12.5, 200.0);

        bool samplesOk = true;
        for (double s : { 0.0, 1.0, 1000.0, 12345.0, 96000.0, 191999.0, 192000.0, 240000.0, 250000.0, 400000.0, 1234567.0 })
            samplesOk = samplesOk && tempoNear (m.beatsToSamples (m.samplesToBeats (s)), s);
        test::check (samplesOk, "round trip samples -> beats -> samples at 11 points, with two tempo changes");

        bool beatsOk = true;
        for (double b : { 0.0, 0.25, 1.0, 7.5, 8.0, 9.0, 12.5, 13.0, 100.0 })
            beatsOk = beatsOk && tempoNear (m.samplesToBeats (m.beatsToSamples (b)), b);
        test::check (beatsOk, "round trip beats -> samples -> beats at 9 points, with two tempo changes");

        bool negativeOk = true;
        for (double b : { -1.0, -0.5, -3.25 })
            negativeOk = negativeOk && tempoNear (m.samplesToBeats (m.beatsToSamples (b)), b);
        test::check (negativeOk, "round trip before the start (linear, at the first tempo)");
    }

    // A tempo change at beat 8: 120 bpm up to there, 60 bpm after.
    {
        TempoMap m;
        m.setTempo (8.0, 60.0);
        test::check (m.beatsToSamples (8.0) == 192000.0, "tempo change: beat 8 is sample 192000 (8 * 24000)");
        test::check (m.beatsToSamples (9.0) == 240000.0, "tempo change: beat 9 is sample 240000 (+48000 at 60 bpm)");
        test::check (m.beatsToSamples (10.0) == 288000.0, "tempo change: beat 10 is sample 288000");
        test::check (m.samplesToBeats (192000.0) == 8.0, "tempo change: sample 192000 is beat 8");
        test::check (m.samplesToBeats (216000.0) == 8.5, "tempo change: sample 216000 is beat 8.5");
        test::check (m.samplesToBeats (240000.0) == 9.0, "tempo change: sample 240000 is beat 9");
        test::check (m.bpmAtBeat (7.99) == 120.0 && m.bpmAtBeat (8.0) == 60.0, "tempo change: bpm switches at beat 8");
        test::check (m.bpmAtSample (191999.0) == 120.0 && m.bpmAtSample (192000.0) == 60.0, "tempo change: bpm at sample switches at 192000");
    }

    // Time signatures.
    {
        TempoMap m;
        m.setSignature (3, 4);
        test::check (m.beatsPerBarAt (0.0) == 3.0, "3/4: three quarter-note beats per bar");
        test::check (m.gridBeats (Grid::Bar, 0.0) == 3.0, "3/4: the bar grid is three beats");
        test::check (m.sampleAtBar (2) == 72000.0, "3/4: bar 2 starts at sample 72000");

        m.setSignature (6, 8);
        test::check (m.beatsPerBarAt (0.0) == 3.0, "6/8: beatsPerBar is 3");
        test::check (m.sampleAtBar (2) == 72000.0, "6/8: bar 2 starts at sample 72000");

        m.setSignature (4, 3); // invalid denominator: ignored
        test::check (m.meters.front().numerator == 6 && m.meters.front().denominator == 8, "invalid denominator 3 is ignored");

        m.setSignature (0, 4); // numerator clamped up to 1
        test::check (m.meters.front().numerator == 1 && m.meters.front().denominator == 4, "numerator 0 is clamped to 1");

        m.setSignature (40, 4); // numerator clamped down to 32
        test::check (m.meters.front().numerator == 32, "numerator 40 is clamped to 32");

        m.setSignature (4, 4);
        test::check (m.beatsPerBarAt (0.0) == 4.0, "4/4 is restored");
    }

    // Snapping: nearest grid line, halfway going up, never before the start.
    {
        TempoMap m; // 120 bpm 4/4: quarter 24000, eighth 12000, sixteenth 6000, 1/32 3000, bar 96000, half 48000
        test::check (m.snapSample (12000.0, Grid::Quarter) == 24000.0, "snap quarter: halfway (12000) goes up to 24000");
        test::check (m.snapSample (11999.0, Grid::Quarter) == 0.0, "snap quarter: just below halfway goes down to 0");
        test::check (m.snapSample (29000.0, Grid::Quarter) == 24000.0, "snap quarter: 29000 is nearer 24000");
        test::check (m.snapSample (36000.0, Grid::Quarter) == 48000.0, "snap quarter: 1.5 beats goes up to beat 2");
        test::check (m.snapSample (24000.0, Grid::Half) == 48000.0, "snap half: beat 1 is halfway between 0 and 2, goes up");
        test::check (m.snapSample (50000.0, Grid::Half) == 48000.0, "snap half: 50000 is nearer 48000");
        test::check (m.snapSample (6000.0, Grid::Eighth) == 12000.0, "snap eighth: halfway (6000) goes up to 12000");
        test::check (m.snapSample (5999.0, Grid::Eighth) == 0.0, "snap eighth: below halfway goes down to 0");
        test::check (m.snapSample (3000.0, Grid::Sixteenth) == 6000.0, "snap sixteenth: halfway (3000) goes up to 6000");
        test::check (m.snapSample (1500.0, Grid::ThirtySecond) == 3000.0, "snap 1/32: halfway (1500) goes up to 3000");
        test::check (m.snapSample (47999.0, Grid::Bar) == 0.0, "snap bar: just below halfway (47999) goes down to 0");
        test::check (m.snapSample (48000.0, Grid::Bar) == 96000.0, "snap bar: halfway (48000) goes up to 96000");
        test::check (m.snapSample (-5000.0, Grid::Quarter) == 0.0, "snap negative input: -5000 goes to 0");
        test::check (m.snapSample (-30000.0, Grid::Quarter) == 0.0, "snap negative input: -30000 goes to 0, never below");
        test::check (m.snapSample (-1.0, Grid::Bar) == 0.0, "snap negative input: -1 at bar grid goes to 0");
        test::check (m.snapSample (0.0, Grid::Eighth) == 0.0, "snap zero stays zero");
    }

    // Floor: the grid line at or before.
    {
        TempoMap m;
        test::check (m.floorSample (30000.0, Grid::Quarter) == 24000.0, "floor quarter: 30000 goes to 24000");
        test::check (m.floorSample (24000.0, Grid::Quarter) == 24000.0, "floor quarter: a line stays on itself");
        test::check (m.floorSample (23999.0, Grid::Quarter) == 0.0, "floor quarter: just before a line goes to the one before");
        test::check (m.floorSample (-100.0, Grid::Quarter) == 0.0, "floor negative input: 0");
    }

    // Bar and beat positions.
    {
        TempoMap m;
        auto at0 = m.barBeatAt (0.0);
        test::check (at0.bar == 1 && at0.beat == 1 && at0.fraction == 0.0, "barBeatAt sample 0 is bar 1 beat 1");

        auto at2 = m.barBeatAt (96000.0);
        test::check (at2.bar == 2 && at2.beat == 1 && at2.fraction == 0.0, "barBeatAt 4 beats (96000) is bar 2 beat 1");

        auto justBefore = m.barBeatAt (95999.0);
        test::check (justBefore.bar == 1 && justBefore.beat == 4, "barBeatAt 95999 is still bar 1 beat 4");

        auto halfBeat = m.barBeatAt (36000.0);
        test::check (halfBeat.bar == 1 && halfBeat.beat == 2 && tempoNear (halfBeat.fraction, 0.5), "barBeatAt 1.5 beats is bar 1 beat 2, fraction 0.5");

        auto third = m.barBeatAt (192000.0);
        test::check (third.bar == 3 && third.beat == 1, "barBeatAt 8 beats is bar 3 beat 1");

        m.setSignature (3, 4);
        auto waltz = m.barBeatAt (72000.0);
        test::check (waltz.bar == 2 && waltz.beat == 1, "3/4: barBeatAt 3 beats is bar 2 beat 1");

        test::check (m.sampleAtBar (1) == 0.0, "sampleAtBar 1 is sample 0");
        test::check (m.sampleAtBar (0) == 0.0, "sampleAtBar below 1 is the first bar");
    }

    // setTempo: replaces at the same beat, inserts in order, beat 0 replaces the first point.
    {
        TempoMap m;
        m.setTempo (8.0, 90.0);
        test::check (m.points.size() == 2 && m.bpmAtBeat (8.0) == 90.0, "setTempo at a new beat adds a point");

        m.setTempo (8.0 + 5e-7, 100.0);
        test::check (m.points.size() == 2 && m.points[1].beat == 8.0 && m.points[1].bpm == 100.0,
                     "setTempo within 1e-6 beats replaces the point, the beat stays");

        m.setTempo (2.0, 150.0);
        test::check (m.points.size() == 3 && m.points[1].beat == 2.0 && m.points[2].beat == 8.0,
                     "setTempo inserts in beat order");

        m.setTempo (0.0, 140.0);
        test::check (m.points.size() == 3 && m.points[0].beat == 0.0 && m.points[0].bpm == 140.0,
                     "setTempo at beat 0 replaces the first point, no new point");

        m.setTempo (-4.0, 110.0);
        test::check (m.points.size() == 3 && m.points[0].beat == 0.0 && m.points[0].bpm == 110.0,
                     "setTempo at a negative beat replaces the first point");
    }

    // removeTempo: never the first point.
    {
        TempoMap m;
        m.setTempo (8.0, 60.0);
        test::check (! m.removeTempo (0) && m.points.size() == 2, "removeTempo refuses index 0");
        test::check (! m.removeTempo (5) && m.points.size() == 2, "removeTempo refuses an index out of range");
        test::check (m.removeTempo (1) && m.points.size() == 1, "removeTempo removes a later point");
        test::check (m.bpmAtBeat (8.0) == 120.0, "after removing, the first tempo runs on");
    }

    // Clamping.
    {
        TempoMap m;
        m.setTempo (0.0, 1000.0);
        test::check (m.points[0].bpm == 300.0, "bpm above 300 is clamped to 300");
        m.setTempo (0.0, 5.0);
        test::check (m.points[0].bpm == 20.0, "bpm below 20 is clamped to 20");
        m.setTempo (4.0, 0.0);
        test::check (m.points.size() == 2 && m.points[1].bpm == 20.0, "a new point's bpm is clamped too");
    }

    // Description and grid names.
    {
        TempoMap m;
        test::check (m.describe() == "120 bpm 4/4", test::fmt ("describe: \"%s\"", m.describe().c_str()).c_str());
        m.setTempo (8.0, 140.0);
        m.setSignature (3, 4);
        test::check (m.describe() == "120-140 bpm 3/4", test::fmt ("describe with a change: \"%s\"", m.describe().c_str()).c_str());
        test::check (std::string (olympus::gridName (Grid::Bar)) == "1 bar"
                         && std::string (olympus::gridName (Grid::Eighth)) == "1/8"
                         && std::string (olympus::gridName (Grid::ThirtySecond)) == "1/32",
                     "gridName gives 1 bar, 1/8 and 1/32");
    }

    // Whole bars and beat ticks: 120 bpm 4/4 bar 5 is 8 s (384000 samples at 48 kHz).
    {
        TempoMap m;
        test::check (m.sampleAtBar (5) == 384000.0, "120 bpm 4/4: bar 5 starts at 384000 samples (8 s)");
        test::check (olympus::beatsToTicks (1.0) == 1920 && olympus::beatsToTicks (0.5) == 960 && olympus::ticksToBeats (960) == 0.5,
                     "beat-time ticks: 1920 to the beat, and back");
        test::check (m.barsEndAfter (0.0, 5.0) == 8.0 && m.barsEndAfter (0.0, 0.0) == 4.0 && m.barsEndAfter (0.0, 4.0) == 4.0,
                     "whole bars: 5 beats of 4/4 end at beat 8, 0 beats and 4 beats end at beat 4");
    }

    // A ramp: 60 bpm glides to 120 over 8 beats. Beat 8 is 384000 * ln 2 = 266168.517335 samples at 48 kHz.
    {
        TempoMap m;
        m.setTempo (0.0, 60.0);
        m.setTempo (8.0, 120.0);
        test::check (m.setRamp (0, true), "a tempo point can ramp to the next one");
        test::check (tempoNear (m.beatsToSamples (8.0), 266168.517335019, 1e-6), "ramp 60 to 120 over 8 beats: beat 8 is the closed form, 266168.517335 samples");
        test::check (tempoNear (m.bpmAtBeat (4.0), 90.0) && tempoNear (m.bpmAtBeat (0.0), 60.0) && tempoNear (m.bpmAtBeat (8.0), 120.0),
                     "ramp: bpm is 60 at the start, 90 at the middle and 120 at the end");
        test::check (tempoNear (m.samplesToBeats (266168.517335019), 8.0, 1e-9), "ramp: the inverse of the closed form is beat 8");
        bool rampRound = true;
        for (double b : { 0.5, 1.0, 3.25, 7.9, 8.0 })
            rampRound = rampRound && tempoNear (m.samplesToBeats (m.beatsToSamples (b)), b);
        test::check (rampRound, "ramp: beats -> samples -> beats round trip inside the ramp");
        test::check (! m.setRamp (1, true), "a ramp on the last tempo is refused: it has nothing to glide to");

        TempoMap single;
        single.setTempo (0.0, 120.0);
        single.setRamp (0, true);
        test::check (single.beatsToSamples (4.0) == 96000.0 && single.bpmAtBeat (2.0) == 120.0, "a ramp on the last point is ignored: 120 bpm stays");
    }

    // Three hours at 48 kHz with several ramps and meters: 200000 spread samples and the last one come back exactly.
    {
        TempoMap m;
        m.setTempo (0.0, 100.0);
        m.setRamp (0, true);
        m.setTempo (16.0, 140.0);
        m.setRamp (1, true);
        m.setTempo (40.0, 60.0);
        m.setRamp (2, true);
        m.setTempo (200.0, 180.0);
        m.setMeter (9, 7, 8);
        m.setMeter (20, 3, 4);
        m.setMeter (40, 6, 8);
        const std::int64_t total = 3LL * 3600 * 48000;
        int bad = 0, checked = 0;
        const auto roundTrips = [&] (std::int64_t s)
        {
            ++checked;
            if (static_cast<std::int64_t> (std::llround (m.beatsToSamples (m.samplesToBeats (static_cast<double> (s))))) != s)
                ++bad;
        };
        for (std::int64_t i = 0; i < 200000; ++i)
            roundTrips (i * 2592 + (i % 37));
        roundTrips (total - 1);
        test::check (bad == 0 && checked == 200001, "3 h at 48 kHz, ramps and meters: 200001 samples (200000 spread, the last) round trip exactly, " + std::to_string (bad) + " wrong");
    }

    // Meter changes: 4/4, then 7/8 from bar 3 (beat 8), then 3/4 from bar 5 (beat 15).
    {
        TempoMap m;
        test::check (m.setMeter (3, 7, 8) && m.setMeter (5, 3, 4), "two meters after the first one");
        test::check (m.beatOfBar (3) == 8.0 && m.beatOfBar (4) == 11.5 && m.beatOfBar (5) == 15.0 && m.beatOfBar (6) == 18.0,
                     "bar lines: bar 3 at beat 8, bar 4 at 11.5 (7/8), bar 5 at 15, bar 6 at 18 (3/4)");
        test::check (m.sampleAtBar (4) == 276000.0 && m.sampleAtBar (5) == 360000.0, "sampleAtBar: bar 4 at 276000 samples, bar 5 at 360000");

        const auto halfway = m.barBeatAt (288000.0);   // beat 12: bar 4, beat 1, halfway through it
        test::check (halfway.bar == 4 && halfway.beat == 1 && tempoNear (halfway.fraction, 0.5), "barBeatAt: beat 12 is bar 4 beat 1 halfway (7/8)");
        const auto third = m.barBeatAt (336000.0);     // beat 14: bar 4, beat 3, halfway
        test::check (third.bar == 4 && third.beat == 3 && tempoNear (third.fraction, 0.5), "barBeatAt: beat 14 is bar 4 beat 3 halfway");
        const auto bar5 = m.barBeatAt (360000.0);      // beat 15: bar 5 begins the 3/4 meter
        test::check (bar5.bar == 5 && bar5.beat == 1 && bar5.fraction == 0.0, "barBeatAt: beat 15 is bar 5 beat 1 of 3/4");
        test::check (m.meterAtBeat (7.9).numerator == 4 && m.meterAtBeat (8.0).numerator == 7 && m.meterAtBeat (14.9).numerator == 7
                         && m.meterAtBeat (15.0).numerator == 3 && m.beatsPerBarAt (15.0) == 3.0,
                     "meterAtBeat: 4/4 before beat 8, 7/8 from beat 8, 3/4 from beat 15, each on its own bar line");

        test::check (m.snapSample (324000.0, Grid::Bar) == 360000.0, "snap bar in 7/8: beat 13.5 is past halfway and goes up to bar 5");
        test::check (m.snapSample (228000.0, Grid::Bar) == 192000.0, "snap bar in 7/8: beat 9.5 is before halfway and goes down to bar 3");
        test::check (m.snapSample (240000.0, Grid::Bar) == 276000.0, "snap bar in 7/8: beat 10 is past halfway and goes up to bar 4");
        test::check (m.floorSample (336000.0, Grid::Bar) == 276000.0, "floor bar: beat 14 is in bar 4, which starts at 11.5");
        test::check (m.snapSample (396000.0, Grid::Bar) == 432000.0, "snap bar in 3/4: beat 16.5 is halfway and goes up to bar 6");
        test::check (m.describe() == "120 bpm 4/4, 7/8, 3/4", test::fmt ("describe with three meters: \"%s\"", m.describe().c_str()).c_str());
        test::check (! m.setMeter (7, 4, 3) && ! m.setMeter (0, 4, 4) && ! m.removeMeter (0) && m.removeMeter (1) && m.meters.size() == 2
                         && m.meters[1].bar == 5,
                     "a meter: a denominator of 3, bar 0 and the first meter are refused; a later meter can go");
    }

    // The grid lines across meter changes: 4/4 from beat 0, 7/8 from bar 3 (beat 8), 3/4 from bar 5 (beat 15).
    // Bars: 1 at 0, 2 at 4, 3 at 8, 4 at 11.5, 5 at 15, 6 at 18, 7 at 21.
    {
        TempoMap m;
        test::check (m.setMeter (3, 7, 8) && m.setMeter (5, 3, 4), "grid: the 4/4, 7/8, 3/4 map is set up");

        // a sub-bar step of one beat restarts at every bar line: 4 + 4 + 4 + 4 + 3 + 3 lines from beat 0 to beat 20
        const auto sub = m.gridLines (0.0, 20.0, 1.0);
        const double subBeats[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 11.5, 12.5, 13.5, 14.5, 15, 16, 17, 18, 19, 20 };
        bool subOk = sub.size() == 22;
        for (std::size_t i = 0; subOk && i < sub.size(); ++i)
            subOk = tempoNear (sub[i].beat, subBeats[i]);
        test::check (subOk, test::fmt ("sub-bar step 1 beat, 4/4 then 7/8 then 3/4: %d lines, the beats of the bars and the beats between", (int) sub.size()).c_str());
        test::check (sub[12].isBar && sub[12].bar == 4 && sub[12].beatInBar == 1 && ! sub[13].isBar && sub[13].bar == 4 && sub[13].beatInBar == 2,
                     "sub-bar step: beat 11.5 is bar 4 beat 1 (7/8) and 12.5 is its beat 2, so the lines restart at the bar");
        test::check (sub[16].isBar && sub[16].bar == 5 && sub[19].isBar && sub[19].bar == 6 && sub[19].beatInBar == 1,
                     "sub-bar step: bars 5 (beat 15) and 6 (beat 18, 3/4) are the bar lines of the 3/4 meter");

        // a sub-bar step of half a beat from beat 14 to 16 crosses bar 5 at beat 15, which restarts the lines
        const auto half = m.gridLines (14.0, 16.0, 0.5);
        test::check (half.size() == 5 && tempoNear (half[0].beat, 14.0) && tempoNear (half[1].beat, 14.5) && tempoNear (half[2].beat, 15.0)
                         && half[2].isBar && half[2].bar == 5 && tempoNear (half[3].beat, 15.5) && tempoNear (half[4].beat, 16.0),
                     "sub-bar step 0.5 from beat 14 to 16: 14, 14.5, the bar line 15 (bar 5), 15.5, 16");

        // one bar (4 beats, the first meter's bar): every bar line, through the 7/8 and 3/4 bars
        const auto bar = m.gridLines (0.0, 22.0, 4.0);
        const double barBeats[] = { 0, 4, 8, 11.5, 15, 18, 21 };
        bool barOk = bar.size() == 7;
        for (std::size_t i = 0; barOk && i < bar.size(); ++i)
            barOk = bar[i].isBar && tempoNear (bar[i].beat, barBeats[i]) && bar[i].bar == (int) i + 1;
        test::check (barOk, test::fmt ("one-bar step across 4/4, 7/8, 3/4: %d bar lines at 0, 4, 8, 11.5, 15, 18, 21 and bars 1 to 7", (int) bar.size()).c_str());

        // four bars (16 beats): every 4th bar line counted from bar 1, so bars 1, 5 and 9
        const auto four = m.gridLines (0.0, 30.0, 16.0);
        test::check (four.size() == 3 && tempoNear (four[0].beat, 0.0) && tempoNear (four[1].beat, 15.0) && tempoNear (four[2].beat, 27.0)
                         && four[0].bar == 1 && four[1].bar == 5 && four[2].bar == 9 && four[2].isBar,
                     "four-bar step across the meters: lines at bars 1, 5 and 9 (beats 0, 15 and 27)");
    }

    // A single meter gives the same lines as the plain multiples of the step, for the steps the zoom picks.
    {
        TempoMap m;
        bool same = true;
        const double steps[] = { 0.125, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0 };
        for (double step : steps)
        {
            const auto lines = m.gridLines (0.0, 64.0, step);
            std::size_t n = 0;
            for (double b = 0.0; b <= 64.0 + 1e-9; b += step, ++n)
            {
                if (n >= lines.size() || ! tempoNear (lines[n].beat, b, 1e-9) || lines[n].isBar != (std::abs (std::fmod (b, 4.0)) < 1e-9))
                    same = false;
            }
            if (n != lines.size()) same = false;
        }
        test::check (same, "single meter: the lines for steps 0.125 to 16 are the multiples of the step, as before the meter change fix");
    }
}
