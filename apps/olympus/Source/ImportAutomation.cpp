// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Adds the points that keep an imported fader or pan line even in beats where the tempo changes under it.
#include "ImportAutomation.h"
#include "ImportClips.h"

#include <algorithm>
#include <cmath>

namespace olympus::sessionimport
{
void evenInBeats (std::vector<dawproject::Track>& tracks, const TempoMap& map, juce::StringArray& skipped)
{
    size_t left = kMostLineBends;
    for (auto& t : tracks)
    {
        if (t.kind == "other") continue;   // not imported, so nothing of it is lost here
        for (auto& lane : t.automation)
        {
            // how far a line may be from the one in beats: 0.1 dB, or a five-hundredth of the way from left to right
            const bool volume = lane.parameter == "volume";
            const double most = volume ? 0.1 : 0.002, top = volume ? 12.0 : 1.0;   // what a lane holds ends at +12 dB
            for (auto& p : lane.points) p.beat = juce::jlimit (0.0, TempoMap::kMaxBeat, p.beat);
            std::stable_sort (lane.points.begin(), lane.points.end(), [] (const dawproject::AutoPoint& a, const dawproject::AutoPoint& b) { return a.beat < b.beat; });
            if (map.points.size() < 2) continue;

            std::vector<dawproject::AutoPoint> points;
            points.reserve (lane.points.size());
            bool straight = false;
            for (size_t i = 0; i < lane.points.size(); ++i)
            {
                const auto& a = lane.points[i];
                points.push_back (a);
                if (i + 1 == lane.points.size() || a.hold || ! a.inBeats) continue;
                const auto& b = lane.points[i + 1];
                const double from = juce::jmin (a.value, top), change = juce::jmin (b.value, top) - from, beats = b.beat - a.beat;
                if (std::abs (change) <= most || beats <= TempoMap::kBeatEps) continue;   // it cannot be further off than it is high
                // the seconds in which the line moves by `most` at the fastest tempo there is
                const auto bends = bendsBetween (map, a.beat, b.beat, most / std::abs (change) * beats * 60.0 / TempoMap::kMaxBpm);
                if (! bends || bends->size() > left) { straight = true; continue; }
                left -= bends->size();
                for (const double beat : *bends) points.push_back ({ beat, from + change * (beat - a.beat) / beats, false, true });
            }
            lane.points = std::move (points);
            if (straight) skipped.add (lane.parameter + " automation of '" + t.name + "' under too many tempo changes to follow (some of its lines run evenly in time, not in beats)");
        }
    }
}
} // namespace olympus::sessionimport
