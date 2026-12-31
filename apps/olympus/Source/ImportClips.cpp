// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The places and stretches of an imported file's audio clips, by the tempo of the import.

#include "ImportClips.h"

#include <algorithm>
#include <cmath>

namespace olympus::sessionimport
{
namespace
{
constexpr double kFurthestSeconds = 1.0e8;   // three years: a place past it is a broken number, and would overflow a sample count
constexpr double kSameSeconds = 0.0005;      // a loop's end this near the clip's end is the clip's end

// The content of the clip's warp markers as one line of (source second, content time), continued at both ends with the slope of the nearest two.
struct WarpLine
{
    const std::vector<dawproject::WarpMarker>& w;

    double timeAt (double second) const
    {
        const auto next = std::upper_bound (w.begin(), w.end(), second, [] (double s, const dawproject::WarpMarker& m) { return s < m.content; });
        const auto [a, b] = around (next);
        return a.time + (second - a.content) * (b.time - a.time) / (b.content - a.content);
    }
    double secondAt (double time) const
    {
        const auto next = std::upper_bound (w.begin(), w.end(), time, [] (double t, const dawproject::WarpMarker& m) { return t < m.time; });
        const auto [a, b] = around (next);
        return a.content + (time - a.time) * (b.content - a.content) / (b.time - a.time);
    }

private:
    std::pair<dawproject::WarpMarker, dawproject::WarpMarker> around (std::vector<dawproject::WarpMarker>::const_iterator next) const
    {
        const auto i = juce::jlimit ((std::ptrdiff_t) 1, (std::ptrdiff_t) w.size() - 1, next - w.begin());
        return { w[(size_t) i - 1], w[(size_t) i] };
    }
};

// A stretch of the arrangement, or of a clip's content where its first pass lies on it.
struct Span
{
    Place from, to;
};

// The parts of a clip's content that sound in any pass of its loop, of what sounds `around` it. `end`: none when the clip ends with what is around it.
std::vector<Span> contentHeard (const std::vector<Span>& around, const dawproject::ClipLevel& level, bool loops, const Place& start, const std::optional<Place>& end,
                                const Place& content, const ImportTimeline& timeline)
{
    const auto at = [&level] (const Place& p) { return level.contentInBeats ? p.beat : p.seconds; };
    std::vector<Span> heard;
    // a part shorter than kSameSeconds is what rounding leaves of two places that are one
    const auto add = [&] (double a, double b) { if (b - a > kSameSeconds) heard.push_back ({ timeline.after ({}, a, level.contentInBeats), timeline.after ({}, b, level.contentInBeats) }); };
    for (const auto& s : around)
    {
        const double from = juce::jmax (at (s.from), at (start)), to = end ? juce::jmin (at (s.to), at (*end)) : at (s.to);
        if (! loops) { add (from, to); continue; }
        const double loopStart = at (content) + level.loopStart.value_or (0.0), loopEnd = at (content) + *level.loopEnd, length = loopEnd - loopStart;
        add (from, juce::jmin (to, loopEnd));
        const double later = juce::jmax (from, loopEnd), rest = to - later;
        if (rest <= kSameSeconds) continue;
        if (rest >= length) { add (loopStart, loopEnd); continue; }
        const double first = loopStart + std::fmod (later - loopEnd, length);
        add (first, juce::jmin (first + rest, loopEnd));
        add (loopStart, first + rest - length);
    }
    // each loop can cut a part in three: past any real clip the parts are taken as one, which at worst names a clip too many
    if (heard.size() > 64)
    {
        Span all = heard.front();
        for (const auto& s : heard)
        {
            if (s.from.seconds < all.from.seconds) all.from = s.from;
            if (s.to.seconds > all.to.seconds) all.to = s.to;
        }
        heard = { all };
    }
    return heard;
}

// The points a line through them needs to stay within one sample of every one (the first and the last always).
std::vector<pdsp::WarpAnchor> simplified (const std::vector<pdsp::WarpAnchor>& all)
{
    std::vector<pdsp::WarpAnchor> kept { all.front() };
    double low = -1.0e300, high = 1.0e300;   // the slopes from the last kept point that pass every point since within a sample
    for (size_t i = 1; i < all.size(); ++i)
    {
        const auto slopeTo = [&kept] (double in, double out) { return (out - kept.back().out) / (in - kept.back().in); };
        const double slope = slopeTo (all[i].in, all[i].out);
        if (slope < low || slope > high)
        {
            kept.push_back (all[i - 1]);
            low = -1.0e300;
            high = 1.0e300;
        }
        low = juce::jmax (low, slopeTo (all[i].in, all[i].out - 1.0));
        high = juce::jmin (high, slopeTo (all[i].in, all[i].out + 1.0));
    }
    kept.push_back (all.back());
    return kept;
}
} // namespace

juce::int64 wholeSample (double samples)
{
    return (juce::int64) std::llround (std::round (samples * 1024.0) / 1024.0);
}

std::optional<std::vector<double>> bendsBetween (const TempoMap& map, double from, double to, double seconds)
{
    std::vector<double> beats;
    // from the last point at or before `from`: a file can have many lines, and a walk of the whole map for each would add up
    const auto after = std::upper_bound (map.points.begin(), map.points.end(), from, [] (double b, const TempoPoint& p) { return b < p.beat; });
    for (auto i = (size_t) juce::jmax ((std::ptrdiff_t) 0, after - map.points.begin() - 1); i < map.points.size() && map.points[i].beat < to; ++i)
    {
        const auto& p = map.points[i];
        if (p.beat > from) beats.push_back (p.beat);
        if (! map.rampsFrom (i)) continue;
        const auto& q = map.points[i + 1];
        const double a = juce::jmax (from, p.beat), b = juce::jmin (to, q.beat);
        const double slope = std::abs (q.bpm - p.bpm) / (q.beat - p.beat), slowest = juce::jmin (p.bpm, q.bpm);
        if (b <= a || slope <= 0.0) continue;
        const double step = std::sqrt (8.0 * seconds * slowest * slowest / (60.0 * slope));
        const int parts = (int) juce::jlimit (1.0, (double) kMostBends + 1.0, std::ceil ((b - a) / step));
        if (beats.size() + (size_t) parts > kMostBends) return {};
        for (int k = 1; k < parts; ++k) beats.push_back (a + (b - a) * k / parts);
    }
    return beats;
}

Place ImportTimeline::after (const Place& from, double x, bool beats) const
{
    Place p;
    p.inBeats = beats;
    if (beats)
    {
        p.beat = from.beat + x;
        p.seconds = map.beatsToSamples (p.beat) / rate();
    }
    else
    {
        p.seconds = from.seconds + x;
        p.beat = map.samplesToBeats (p.seconds * rate());
    }
    return p;
}

PlacedClip placeClip (const dawproject::Clip& clip, const ImportTimeline& timeline)
{
    PlacedClip r;
    bool bounded = false;
    std::vector<Span> heard;   // in any pass of the loops
    const auto tooFar = [] (const Place& p) { return ! (std::abs (p.seconds) <= kFurthestSeconds) || ! std::isfinite (p.beat); };
    for (size_t i = 0; i < clip.levels.size(); ++i)
    {
        const auto& level = clip.levels[i];
        const auto start = timeline.after (r.content, level.time, level.timeInBeats);
        const auto content = timeline.after (start, -level.playStart, level.contentInBeats);
        std::optional<Place> end;
        if (level.duration) end = timeline.after (r.content, level.time + *level.duration, level.timeInBeats);
        else if (level.playStop) end = timeline.after (content, *level.playStop, level.contentInBeats);
        if (tooFar (start) || tooFar (content) || (end && tooFar (*end))) { r.result = PlacedClip::Result::tooFar; return r; }
        // a clip that reaches its loop's end goes back to the loop's start; one without an end of its own goes on for as long as what is around it
        const bool loops = level.loopEnd && *level.loopEnd > level.loopStart.value_or (0.0) && level.playStart < *level.loopEnd;
        if (i == 0 && end) heard = { { start, *end } };
        heard = contentHeard (heard, level, loops, start, end, content, timeline);
        if (loops)
        {
            const auto loopEnd = timeline.after (content, *level.loopEnd, level.contentInBeats);
            // it goes round when neither its own end nor that of what is around it comes first
            const auto lasts = [&loopEnd] (const Place& until) { return loopEnd.seconds < until.seconds - kSameSeconds; };
            const bool goesRound = (end || bounded) && (! end || lasts (*end)) && (! bounded || lasts (r.to));
            if (goesRound) r.loops = true;
            if (goesRound || ! end) end = loopEnd;
        }
        if (i == 0 || start.seconds > r.from.seconds) r.from = start;
        if (end && (! bounded || end->seconds < r.to.seconds)) { r.to = *end; bounded = true; }
        r.content = content;
    }
    if (! bounded || r.to.seconds <= r.from.seconds) r.result = r.loops && ! heard.empty() ? PlacedClip::Result::onlyLater : PlacedClip::Result::notHeard;
    return r;
}

ClipStretch stretchOf (const dawproject::Clip& clip, const PlacedClip& placed, const ImportTimeline& timeline, juce::int64 sourceLength, size_t& left)
{
    ClipStretch r;
    const double rate = timeline.rate();
    const auto placeOf = [&] (double contentTime) { return timeline.after (placed.content, contentTime, clip.warpsInBeats); };
    if (clip.warps.empty()) { r.zero = timeline.samples (placed.content); return r; }
    // one marker says where the audio lies, not how fast it runs
    if (clip.warps.size() == 1) { r.zero = timeline.samples (placeOf (clip.warps.front().time)) - clip.warps.front().content * rate; return r; }

    const auto tooMany = [&r, &left] (size_t points)
    {
        if (points <= left) { left -= points; return false; }
        r.problem = "the warp markers of one import are at most " + juce::String ((int) kMostWarpsTogether) + ", with the bends of the tempo under them";
        return true;
    };
    if (clip.warps.size() > kMostWarps) { r.problem = "it has more than " + juce::String ((int) kMostWarps) + " warp markers"; return r; }
    if (tooMany (clip.warps.size())) return r;

    const WarpLine line { clip.warps };
    const double end = (double) sourceLength / rate;
    std::vector<double> seconds { 0.0, end };
    for (const auto& w : clip.warps) seconds.push_back (w.content);
    if (clip.warpsInBeats)
    {
        const auto bends = bendsBetween (timeline.tempo(), placed.content.beat + line.timeAt (0.0), placed.content.beat + line.timeAt (end), 0.0005);
        if (! bends) { r.problem = "the tempo glides under it for too long to follow"; return r; }
        if (tooMany (bends->size())) return r;
        for (const double beat : *bends) seconds.push_back (line.secondAt (beat - placed.content.beat));
    }
    std::sort (seconds.begin(), seconds.end());

    r.zero = timeline.samples (placeOf (line.timeAt (0.0)));
    std::vector<pdsp::WarpAnchor> map;   // source samples to timeline samples from the source's first
    for (const double s : seconds)
    {
        const pdsp::WarpAnchor a { s * rate, timeline.samples (placeOf (line.timeAt (s))) - r.zero };
        if (s >= 0.0 && s <= end && (map.empty() || (a.in > map.back().in + 1.0e-3 && a.out > map.back().out))) map.push_back (a);
    }
    if (map.size() < 2 || ! std::isfinite (map.back().out) || std::abs (map.back().out) > kFurthestSeconds * rate) { r.problem = "its warp markers leave nothing to play"; return r; }

    // unstretched, when the part that is heard is within a millisecond of the file's own speed from where the clip starts
    const double heardFrom = juce::jmax (0.0, pdsp::unmapPosition (map, timeline.samples (placed.from) - r.zero));
    const double heardTo = juce::jmin ((double) sourceLength, pdsp::unmapPosition (map, timeline.samples (placed.to) - r.zero));
    const double late = pdsp::mapPosition (map, heardFrom) - heardFrom;
    bool same = std::abs (pdsp::mapPosition (map, heardTo) - heardTo - late) <= rate * 0.001;
    for (const auto& a : map)
        if (a.in > heardFrom && a.in < heardTo && std::abs (a.out - a.in - late) > rate * 0.001) same = false;
    if (same || heardTo <= heardFrom) { r.zero += late; return r; }

    r.stretched = true;
    const auto length = wholeSample (map.back().out);
    r.ratio = (double) length / (double) sourceLength;
    const auto kept = simplified (map);
    for (size_t i = 1; i + 1 < kept.size(); ++i)
    {
        const StretchWarp w { wholeSample (kept[i].in), wholeSample (kept[i].out) };
        const StretchWarp before = r.warp.empty() ? StretchWarp {} : r.warp.back();
        // two anchors that round to one sample are one
        if (w.source > before.source && w.source < sourceLength && w.out > before.out && w.out < length) r.warp.push_back (w);
    }
    r.problem = stretchProblem (sourceLength, rate, r.ratio, 0.0, r.warp);
    return r;
}
} // namespace olympus::sessionimport
