// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Reads the tempo and the meter of a DAWproject file, with their changes, into the points and meters of a TempoMap.

#include "Dawproject.h"

#include <algorithm>
#include <cmath>

namespace olympus::dawproject
{
namespace
{
struct CurvePoint
{
    double time = 0.0, bpm = 0.0;
    bool linear = false;
};

juce::String meterText (const MeterPoint& m) { return juce::String (m.numerator) + "/" + juce::String (m.denominator); }
bool usable (const MeterPoint& m) { return m.numerator >= 1 && m.numerator <= 32 && TempoMap::validDenominator (m.denominator); }
bool sameMeter (const MeterPoint& a, const MeterPoint& b) { return a.numerator == b.numerator && a.denominator == b.denominator; }
constexpr const char* kMeters = "a meter is 1 to 32 over 1, 2, 4, 8, 16 or 32";

bool timesInBeats (const juce::XmlElement& arrangement, const juce::XmlElement& curve)
{
    const auto unit = curve.getStringAttribute ("timeUnit", arrangement.getStringAttribute ("timeUnit", "beats"));
    return unit != "seconds";
}

// Turns the times of a curve in seconds into beats, so each point stays at its second on the map that comes out.
void secondsToBeats (std::vector<CurvePoint>& curve)
{
    double seconds = 0.0, beat = 0.0, bpm = curve.front().bpm;
    bool linear = false;
    for (auto& p : curve)
    {
        const double minutes = (p.time - seconds) / 60.0;
        // a glide that is linear in beats takes ln (b / a) / (b - a) minutes a beat
        beat += linear && std::abs (p.bpm - bpm) > 1.0e-9 ? minutes * (p.bpm - bpm) / std::log (p.bpm / bpm) : minutes * bpm;
        seconds = p.time;
        bpm = p.bpm;
        linear = p.linear;
        p.time = beat;
    }
}

// The points of a map from a curve sorted by beat. Two points at one beat are a jump: the last one counts, and a glide into the jump keeps the
// tempo it was going to one tick before. Before the first point its own tempo runs.
std::vector<TempoPoint> pointsOf (const std::vector<CurvePoint>& curve)
{
    std::vector<TempoPoint> points;
    for (size_t i = 0; i < curve.size();)
    {
        size_t last = i;
        while (last + 1 < curve.size() && curve[last + 1].time - curve[i].time <= TempoMap::kBeatEps) ++last;
        if (! points.empty() && points.back().ramp && std::abs (curve[i].bpm - curve[last].bpm) > 1.0e-9)
        {
            const double before = curve[i].time - ticksToBeats (1);
            if (before > points.back().beat + TempoMap::kBeatEps) points.push_back ({ before, curve[i].bpm, false });
            else points.back().ramp = false;
        }
        points.push_back ({ curve[i].time, curve[last].bpm, curve[last].linear });
        i = last + 1;
    }
    // the map starts at beat 0: with the tempo the curve has there, which before its first point is that point's
    while (points.size() > 1 && points[1].beat <= TempoMap::kBeatEps) points.erase (points.begin());
    auto& first = points.front();
    if (first.beat < 0.0 && first.ramp && points.size() > 1)
        first.bpm += (points[1].bpm - first.bpm) * -first.beat / (points[1].beat - first.beat);
    if (first.beat <= TempoMap::kBeatEps) first.beat = 0.0;
    else points.insert (points.begin(), { 0.0, curve.front().bpm, false });
    for (size_t i = 0; i < points.size(); ++i)
        points[i].ramp = points[i].ramp && i + 1 < points.size() && std::abs (points[i + 1].bpm - points[i].bpm) > 1.0e-9;
    return points;
}

// The tempo curve as points, or why it cannot be held. `startsLate`: its first point is after beat 0.
juce::String readCurve (const juce::XmlElement& e, bool beats, std::vector<TempoPoint>& points, bool& startsLate)
{
    if (const auto unit = e.getStringAttribute ("unit", "bpm"); unit != "bpm") return "they are given in " + unit + ", not in bpm";
    std::vector<CurvePoint> curve;
    for (const auto* p : e.getChildIterator())
        if (p->hasAttribute ("value"))
            curve.push_back ({ numberAttr (*p, "time", 0.0), numberAttr (*p, "value", 0.0), p->getStringAttribute ("interpolation") == "linear" });
    if (curve.empty()) return {};
    for (const auto& p : curve)
        if (p.bpm < TempoMap::kMinBpm || p.bpm > TempoMap::kMaxBpm) return juce::String (TempoMap::numText (p.bpm)) + " bpm is outside 20 to 300";
    std::stable_sort (curve.begin(), curve.end(), [] (const CurvePoint& a, const CurvePoint& b) { return a.time < b.time; });
    if (! beats) secondsToBeats (curve);
    points = pointsOf (curve);
    startsLate = curve.front().time > TempoMap::kBeatEps;
    TempoMap::Refusal refusal;
    if (TempoMap::validate (points, { MeterPoint {} }, refusal)) return {};
    points.clear();
    return juce::String (refusal.why).trimCharactersAtEnd (".");
}

// The meter changes: each on a bar line of the meter before it, or named and left out. Before the first one the transport's meter runs, and
// without a usable one the first one's own.
void readMeters (const juce::XmlElement& e, bool beats, const TempoMap& tempo, Parsed& out)
{
    struct Change { double beat = 0.0; MeterPoint meter; };
    std::vector<Change> changes;
    for (const auto* p : e.getChildWithTagNameIterator ("TimeSignaturePoint"))
    {
        const double time = numberAttr (*p, "time", 0.0);
        changes.push_back ({ beats ? time : tempo.samplesToBeats (time), { 1, p->getIntAttribute ("numerator", 0), p->getIntAttribute ("denominator", 0) } });
    }
    if (changes.empty()) return;
    std::stable_sort (changes.begin(), changes.end(), [] (const Change& a, const Change& b) { return a.beat < b.beat; });
    constexpr double kNear = 1.0e-3;   // beats: what still counts as on the line
    std::vector<MeterPoint> meters { out.meters.empty() ? MeterPoint {} : out.meters.front() };
    if (out.meters.empty() && usable (changes.front().meter)) meters.front() = changes.front().meter;
    double start = 0.0;   // the beat the running meter begins at
    for (size_t i = 0; i < changes.size(); ++i)
    {
        if (i + 1 < changes.size() && changes[i + 1].beat - changes[i].beat <= TempoMap::kBeatEps) continue;   // two at one time: the last counts
        auto next = changes[i].meter;
        const double beat = changes[i].beat;
        if (sameMeter (next, meters.back())) continue;
        const auto name = "meter change to " + meterText (next) + " at beat " + juce::String (TempoMap::numText (beat));
        if (! usable (next)) { out.skipped.add (name + " (" + kMeters + ")"); continue; }
        if (beat <= kNear) { meters.front() = next; continue; }
        const double bar = TempoMap::beatsPerBarOf (meters.back()), bars = std::round ((beat - start) / bar);
        if (bars < 1.0 || bars > 1.0e8 || std::abs (start + bars * bar - beat) > kNear) { out.skipped.add (name + " (not on a bar line of " + meterText (meters.back()) + ")"); continue; }
        next.bar = meters.back().bar + (int) bars;
        start += bars * bar;
        meters.push_back (next);
    }
    TempoMap::Refusal refusal;
    if (TempoMap::validate ({ TempoPoint {} }, meters, refusal)) out.meters = std::move (meters);
    else out.skipped.add ("meter changes (" + juce::String (refusal.why).trimCharactersAtEnd (".") + ")");
}
} // namespace

void readTempo (const juce::XmlElement* transport, const juce::XmlElement* arrangement, Parsed& out)
{
    juce::String badTempo;
    std::optional<double> transportBpm;
    if (transport != nullptr)
    {
        if (const auto* t = transport->getChildByName ("Tempo"))
        {
            const double v = numberAttr (*t, "value", 0.0);
            transportBpm = v;
            if (v >= TempoMap::kMinBpm && v <= TempoMap::kMaxBpm) out.tempo = { { 0.0, v, false } };
            else badTempo = "tempo " + juce::String (v) + " (Olympus holds 20 to 300 bpm)";
        }
        if (const auto* m = transport->getChildByName ("TimeSignature"))
        {
            const MeterPoint meter { 1, m->getIntAttribute ("numerator", 0), m->getIntAttribute ("denominator", 0) };
            if (usable (meter)) out.meters = { meter };
            else out.skipped.add ("meter " + meterText (meter) + " (" + kMeters + ")");
        }
    }
    if (const auto* curve = arrangement != nullptr ? arrangement->getChildByName ("TempoAutomation") : nullptr)
    {
        std::vector<TempoPoint> points;
        bool startsLate = false;
        const auto why = readCurve (*curve, timesInBeats (*arrangement, *curve), points, startsLate);
        if (! points.empty())
        {
            out.tempo = std::move (points);
            badTempo.clear();   // the curve is the tempo; the transport's number matters only where it would run before the curve
            if (const double first = out.tempo.front().bpm; startsLate && transportBpm && std::abs (*transportBpm - first) > 0.001)
                out.skipped.add ("the transport's tempo " + juce::String (TempoMap::numText (*transportBpm)) + " (the tempo curve starts with " + juce::String (TempoMap::numText (first)) + ")");
        }
        else if (why.isNotEmpty())
            out.skipped.add ("tempo changes (" + why + (out.tempo.empty() ? juce::String() : "; the tempo " + juce::String (out.tempo.front().bpm, 2) + " is kept") + ")");
    }
    if (badTempo.isNotEmpty()) out.skipped.add (badTempo);
    if (const auto* curve = arrangement != nullptr ? arrangement->getChildByName ("TimeSignatureAutomation") : nullptr)
    {
        TempoMap tempo;
        tempo.sampleRate = 1.0;   // a sample is a second here
        if (! out.tempo.empty()) tempo.points = out.tempo;
        readMeters (*curve, timesInBeats (*arrangement, *curve), tempo, out);
    }
}
} // namespace olympus::dawproject
