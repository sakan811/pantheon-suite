// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Dawproject.h"
#include "SessionTypes.h"
#include "Tempo.h"

#include <optional>

// Where the audio clips of an imported session file lie on Olympus' timeline: the clips inside clips and their windows turned into one place, and the
// warp markers into the stretch a clip takes, by the tempo the import is made at. It touches no session; SessionImport.cpp makes the clips.
namespace olympus::sessionimport
{
// The nearest whole sample. Sums of beats differ in their last bits from one clip to the next: rounding to a fraction of a sample first keeps
// a value that lies halfway from falling to either side, so equal stretches stay equal.
juce::int64 wholeSample (double samples);

// A place on the arrangement, by the unit it was given in: a beat converts to samples once, as the session does it (TempoLookup).
struct Place
{
    double beat = 0.0, seconds = 0.0;
    bool inBeats = true;
};

// The arrangement under the tempo that will be in force.
class ImportTimeline
{
public:
    ImportTimeline (TempoMap tempo, double sampleRate) : map ((tempo.sampleRate = sampleRate, tempo)) {}

    // The place `x` beats or seconds from `from`.
    Place after (const Place& from, double x, bool beats) const;
    double samples (const Place& p) const { return p.inBeats ? map.beatsToSamples (p.beat) : p.seconds * rate(); }
    double rate() const { return map.tempo().sampleRate; }
    const TempoMap& tempo() const { return map.tempo(); }

private:
    TempoLookup map;
};

// The most bends of the tempo one clip or line follows: a glide needs a few hundred, and a file can ask for millions.
constexpr size_t kMostBends = 4000;
// The beats between two beats at which the tempo bends: its points, and inside a glide as many as keep straight lines between them within
// `seconds` of it. Nothing when they are more than kMostBends.
std::optional<std::vector<double>> bendsBetween (const TempoMap& map, double from, double to, double seconds);

// A clip on the arrangement: the part of it that is heard, and the place of its content's zero (which may lie before it, or before the start).
struct PlacedClip
{
    enum class Result { heard, onlyLater, notHeard, tooFar };   // onlyLater: not in the first pass of the loops around it, but in a later one
    Result result = Result::heard;
    Place from, to, content;
    bool loops = false;   // it would have gone round: it plays once, to the loop's end
};
PlacedClip placeClip (const dawproject::Clip& clip, const ImportTimeline& timeline);

// The stretch of a clip for a source of `sourceLength` samples at the timeline's rate. stretchOf takes what it follows from `left`, the markers
// and bends the import may still follow.
struct ClipStretch
{
    bool stretched = false;          // false: the file plays at its own speed
    double ratio = 1.0;
    std::vector<StretchWarp> warp;
    double zero = 0.0;               // the timeline sample the source's first sample falls on
    juce::String problem;            // why it cannot be made
};
// The most warp markers one clip has (a recording of three hours with a marker on every beat has some 20000), and the most of
// one import, with the bends of the tempo under them: each costs time while the window waits.
constexpr size_t kMostWarps = 20000, kMostWarpsTogether = 500000;
ClipStretch stretchOf (const dawproject::Clip& clip, const PlacedClip& placed, const ImportTimeline& timeline, juce::int64 sourceLength, size_t& left);
} // namespace olympus::sessionimport
