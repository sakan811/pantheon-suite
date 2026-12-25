// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: automation lanes and points.

#include "../Edit.h"

namespace olympus
{
int Editor::addAutomationPoint (int track, const juce::String& targetId, juce::int64 sample, float value, AutoCurveType curve, juce::String& error)
{
    if (! std::isfinite (value)) { error = "Automation value must be a finite number."; return -1; }
    int slotIdx = -1, paramIdx = -1;
    if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return -1;
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return -1; }
    auto& t = *session.tracks[(size_t) track];
    if (! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return -1;
    auto before = captureIfNeeded (kNoMidi);
    auto& lane = findOrCreateLane (t, targetId, slotIdx, paramIdx);
    const juce::int64 clampedSample = juce::jlimit ((juce::int64) 0, kMaxSafeSample, sample);
    const float clampedValue = juce::jlimit (0.0f, 1.0f, value);
    AutoPoint pt { clampedSample, clampedValue, curve };
    auto it = std::upper_bound (lane.points.begin(), lane.points.end(), pt.sample,
                                [] (juce::int64 s, const AutoPoint& p) { return s < p.sample; });
    const int insertedIndex = (int) (it - lane.points.begin());
    lane.points.insert (it, pt);
    record (before, "Add automation point");
    return insertedIndex;
}

bool Editor::moveAutomationPoint (int track, const juce::String& targetId, int pointIndex, juce::int64 newSample, float newValue, juce::String& error, int* outNewIndex)
{
    if (! std::isfinite (newValue)) { error = "Automation value must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    auto* lane = findAutomationLane (track, targetId, error);
    if (lane == nullptr) return false;
    if (! juce::isPositiveAndBelow (pointIndex, (int) lane->points.size()))
    {
        error = "No automation point " + juce::String (pointIndex) + " on lane '" + targetId + "'";
        return false;
    }
    const juce::int64 s = juce::jlimit ((juce::int64) 0, kMaxSafeSample, newSample);
    const float v = juce::jlimit (0.0f, 1.0f, newValue);
    auto& pt = lane->points[(size_t) pointIndex];
    if (pt.sample == s && same (pt.value, v))
    {
        if (outNewIndex != nullptr)
            *outNewIndex = pointIndex;
        return true;
    }
    auto before = captureIfNeeded (kNoMidi);
    pt.sample = s;
    pt.value = v;
    struct TaggedPoint { AutoPoint point; bool isMoved; };
    std::vector<TaggedPoint> tagged;
    tagged.reserve (lane->points.size());
    for (int i = 0; i < (int) lane->points.size(); ++i)
        tagged.push_back ({ lane->points[(size_t) i], i == pointIndex });
    std::stable_sort (tagged.begin(), tagged.end(),
                      [] (const TaggedPoint& a, const TaggedPoint& b) { return a.point.sample < b.point.sample; });
    int newIdx = pointIndex;
    for (int i = 0; i < (int) tagged.size(); ++i)
    {
        lane->points[(size_t) i] = tagged[(size_t) i].point;
        if (tagged[(size_t) i].isMoved)
            newIdx = i;
    }
    if (outNewIndex != nullptr)
        *outNewIndex = newIdx;
    record (before, "Move automation point");
    return true;
}

bool Editor::setAutomationPointCurve (int track, const juce::String& targetId, int pointIndex, AutoCurveType curve, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    auto* lane = findAutomationLane (track, targetId, error);
    if (lane == nullptr) return false;
    if (! juce::isPositiveAndBelow (pointIndex, (int) lane->points.size()))
    {
        error = "No automation point " + juce::String (pointIndex) + " on lane '" + targetId + "'";
        return false;
    }
    auto& pt = lane->points[(size_t) pointIndex];
    if (pt.curve == curve) return true;
    auto before = captureIfNeeded (kNoMidi);
    pt.curve = curve;
    record (before, "Automation curve");
    return true;
}

bool Editor::deleteAutomationPoint (int track, const juce::String& targetId, int pointIndex, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    auto* lane = findAutomationLane (track, targetId, error);
    if (lane == nullptr) return false;
    if (! juce::isPositiveAndBelow (pointIndex, (int) lane->points.size()))
    {
        error = "No automation point " + juce::String (pointIndex) + " on lane '" + targetId + "'";
        return false;
    }
    auto before = captureIfNeeded (kNoMidi);
    lane->points.erase (lane->points.begin() + pointIndex);
    record (before, "Delete automation point");
    return true;
}

bool Editor::setAutomationLaneEnabled (int track, const juce::String& targetId, bool enabled, juce::String& error)
{
    int slotIdx = -1, paramIdx = -1;
    if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    AutomationLane* existing = nullptr;
    for (auto& l : t.automation)
        if (l.targetId == targetId) { existing = &l; break; }
    if (existing != nullptr && existing->enabled == enabled) return true;
    if (existing == nullptr && ! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return false; // a lane that is there can always be switched
    auto before = captureIfNeeded (kNoMidi);
    auto& lane = existing != nullptr ? *existing : findOrCreateLane (t, targetId, slotIdx, paramIdx);
    lane.enabled = enabled;
    record (before, enabled ? "Enable automation" : "Disable automation");
    return true;
}

bool Editor::replaceAutomationPoints (int track, const juce::String& targetId, std::vector<AutoPoint> points, juce::String& error)
{
    int slotIdx = -1, paramIdx = -1;
    if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
    for (auto& p : points)
    {
        if (! std::isfinite (p.value)) { error = "Automation value must be a finite number."; return false; }
        p.sample = juce::jlimit ((juce::int64) 0, kMaxSafeSample, p.sample);
        p.value = juce::jlimit (0.0f, 1.0f, p.value);
    }
    std::stable_sort (points.begin(), points.end(), [] (const AutoPoint& a, const AutoPoint& b) { return a.sample < b.sample; });
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return false;
    if (paramIdx >= 0)
    {
        const auto& slot = slotIdx < 0 ? t.instrument : t.chain[(size_t) slotIdx];
        if (slot != nullptr && slot->instance != nullptr && paramIdx >= slot->instance->getParameters().size())
        {
            error = "'" + slot->plugin + "' has no parameter " + juce::String (paramIdx) + " (it has " + juce::String (slot->instance->getParameters().size()) + ", numbered from 0).";
            return false;
        }
    }
    for (const auto& lane : t.automation)
        if (lane.targetId == targetId && std::equal (lane.points.begin(), lane.points.end(), points.begin(), points.end(),
                                                     [] (const AutoPoint& a, const AutoPoint& b) { return a.sample == b.sample && juce::exactlyEqual (a.value, b.value) && a.curve == b.curve; }))
            return true;
    auto before = captureIfNeeded (kNoMidi);
    findOrCreateLane (t, targetId, slotIdx, paramIdx).points = std::move (points);
    record (before, "Set automation");
    return true;
}

bool Editor::deleteAutomationLane (int track, const juce::String& targetId, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    const auto* lane = findAutomationLane (track, targetId, error);
    if (lane == nullptr) return false;
    auto before = captureIfNeeded (kNoMidi);
    auto& lanes = session.tracks[(size_t) track]->automation;
    lanes.erase (lanes.begin() + (lane - lanes.data()));
    record (before, "Delete automation lane");
    return true;
}

bool Editor::setTrackShowAutomation (int track, bool show, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.showAutomation == show) return true;
    t.showAutomation = show;
    session.dirty = true;
    session.bumpRevision();
    return true;
}

bool Editor::setTrackShowTakes (int track, bool show, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.showTakes == show) return true;
    t.showTakes = show;
    session.dirty = true;
    session.bumpRevision();
    return true;
}

bool Editor::setTrackActiveAutoTarget (int track, const juce::String& targetId, juce::String& error)
{
    int slotIdx = -1, paramIdx = -1;
    if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.activeAutoTarget == targetId) return true;
    t.activeAutoTarget = targetId;
    session.dirty = true;
    session.bumpRevision();
    return true;
}

bool Editor::setAutomationMode (int track, const juce::String& targetId, AutoMode mode, juce::String& error)
{
    int slotIdx = -1, paramIdx = -1;
    if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    AutomationLane* existing = nullptr;
    for (auto& l : t.automation)
        if (l.targetId == targetId) { existing = &l; break; }
    if (! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return false;
    if (existing != nullptr ? existing->mode == mode : mode == AutoMode::Read) return true;
    auto before = captureIfNeeded (kNoMidi);
    auto& lane = existing != nullptr ? *existing : findOrCreateLane (t, targetId, slotIdx, paramIdx);
    lane.mode = mode;
    record (before, "Automation mode");
    return true;
}

bool Editor::writeAutomationSegment (int track, const juce::String& targetId, juce::int64 from, juce::int64 to, float value)
{
    int slotIdx = -1, paramIdx = -1;
    juce::String error;
    if (! std::isfinite (value) || ! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) return false;
    const juce::int64 a = juce::jlimit ((juce::int64) 0, kMaxSafeSample, from);
    const juce::int64 b = juce::jlimit ((juce::int64) 0, kMaxSafeSample, to);
    if (b < a) return false;
    auto before = captureIfNeeded (kNoMidi);
    const auto laneCount = session.tracks[(size_t) track]->automation.size();
    auto& lane = findOrCreateLane (*session.tracks[(size_t) track], targetId, slotIdx, paramIdx);
    const bool laneMade = session.tracks[(size_t) track]->automation.size() != laneCount;
    auto& pts = lane.points;
    const auto ptsBefore = pts;
    if (b > a)
        pts.erase (std::remove_if (pts.begin(), pts.end(), [a, b] (const AutoPoint& p) { return p.sample > a && p.sample <= b; }), pts.end());
    const float v = juce::jlimit (0.0f, 1.0f, value);
    auto it = std::lower_bound (pts.begin(), pts.end(), b, [] (const AutoPoint& p, juce::int64 s) { return p.sample < s; });
    if (it != pts.end() && it->sample == b)
    {
        it->value = v;
        it->curve = AutoCurveType::Linear;
    }
    else
    {
        pts.insert (it, AutoPoint { b, v, AutoCurveType::Linear });
    }
    const bool same = pts.size() == ptsBefore.size() && std::equal (pts.begin(), pts.end(), ptsBefore.begin(),
                          [] (const AutoPoint& x, const AutoPoint& y) { return x.sample == y.sample && x.value == y.value && x.curve == y.curve; });
    if (same && ! laneMade) return true; // nothing changed: no undo step
    record (before, "Write automation");
    return true;
}

int Editor::thinAutomationRange (int track, const juce::String& targetId, juce::int64 from, juce::int64 to, float tolerance)
{
    juce::String error;
    const juce::ScopedLock sl (session.lock);
    auto* lane = findAutomationLane (track, targetId, error);
    if (lane == nullptr) return 0;
    auto& pts = lane->points;
    const auto lo = (int) (std::lower_bound (pts.begin(), pts.end(), from, [] (const AutoPoint& p, juce::int64 s) { return p.sample < s; }) - pts.begin());
    const auto hi = (int) (std::upper_bound (pts.begin(), pts.end(), to, [] (juce::int64 s, const AutoPoint& p) { return s < p.sample; }) - pts.begin());
    // the candidates, found first: a change is recorded only when there is one
    int removable = 0;
    for (int i = lo + 1; i + 1 < hi; ++i)
    {
        const auto& p0 = pts[(size_t) (i - 1)];
        const auto& p1 = pts[(size_t) i];
        const auto& p2 = pts[(size_t) (i + 1)];
        if (p1.curve != AutoCurveType::Linear || p2.sample <= p0.sample) continue;
        const double t = (double) (p1.sample - p0.sample) / (double) (p2.sample - p0.sample);
        if (std::abs (p1.value - (p0.value + (p2.value - p0.value) * t)) <= tolerance) ++removable;
    }
    if (removable == 0) return 0;
    auto before = captureIfNeeded (kNoMidi);
    int removed = 0;
    int i = lo + 1, end = hi - 1; // interior points are i in (lo, end)
    while (i < end)
    {
        const auto& p0 = pts[(size_t) (i - 1)];
        const auto& p1 = pts[(size_t) i];
        const auto& p2 = pts[(size_t) (i + 1)];
        bool drop = false;
        if (p1.curve == AutoCurveType::Linear && p2.sample > p0.sample)
        {
            const double t = (double) (p1.sample - p0.sample) / (double) (p2.sample - p0.sample);
            drop = std::abs (p1.value - (p0.value + (p2.value - p0.value) * t)) <= tolerance;
        }
        if (drop)
        {
            pts.erase (pts.begin() + i);
            --end;
            ++removed;
        }
        else
        {
            ++i;
        }
    }
    if (removed > 0)
        record (before, "Thin automation");
    return removed;
}

bool Editor::setAutomationOverriding (int track, const juce::String& targetId, bool overriding)
{
    juce::String error;
    const juce::ScopedLock sl (session.lock);
    auto* lane = findAutomationLane (track, targetId, error);
    if (lane == nullptr) return false;
    if (lane->overriding == overriding) return true;
    lane->overriding = overriding;
    session.publishPlaybackSnapshotLocked();
    session.bumpRevision();
    return true;
}

bool Editor::parseAutoTargetId (const juce::String& targetId, int& slotIndex, int& paramIndex, juce::String& error)
{
    if (targetId == "volume" || targetId == "pan")
    {
        slotIndex = -1;
        paramIndex = -1;
        return true;
    }
    if (targetId.startsWith ("plugin:"))
    {
        const auto rest = targetId.substring (7);
        const int colon = rest.indexOfChar (':');
        if (colon > 0 && colon + 1 < rest.length())
        {
            const auto sStr = rest.substring (0, colon);
            const auto pStr = rest.substring (colon + 1);
            const bool isInst = (sStr == "-1");
            if ((isInst || sStr.containsOnly ("0123456789")) && pStr.containsOnly ("0123456789"))
            {
                slotIndex = isInst ? -1 : sStr.getIntValue();
                paramIndex = pStr.getIntValue();
                if (slotIndex >= -1 && paramIndex >= 0)
                    return true;
            }
        }
    }
    error = "Invalid automation target '" + targetId + "'.";
    return false;
}

bool Editor::autoTargetIsThere (const Track& t, int track, int slotIdx, int paramIdx, juce::String& error)
{
    if (slotIdx >= (int) t.chain.size())
    {
        error = "No plugin " + juce::String (slotIdx) + " on track " + juce::String (track) + " (its chain has " + juce::String ((int) t.chain.size()) + ").";
        return false;
    }
    if (slotIdx == -1 && paramIdx >= 0 && t.instrument == nullptr) { error = "No instrument on track " + juce::String (track) + "."; return false; }
    return true;
}

AutomationLane* Editor::findAutomationLane (int track, const juce::String& targetId, juce::String& error)
{
    if (! isTrack (track)) { error = "No track " + juce::String (track); return nullptr; }
    for (auto& lane : session.tracks[(size_t) track]->automation)
        if (lane.targetId == targetId)
            return &lane;
    error = "No automation lane '" + targetId + "' on track " + juce::String (track);
    return nullptr;
}

AutomationLane& Editor::findOrCreateLane (Track& t, const juce::String& targetId, int slotIdx, int paramIdx)
{
    for (auto& lane : t.automation)
        if (lane.targetId == targetId)
            return lane;
    AutomationLane lane;
    lane.targetId = targetId;
    lane.slotIndex = slotIdx;
    lane.paramIndex = paramIdx;
    lane.enabled = true;
    t.automation.push_back (std::move (lane));
    return t.automation.back();
}
} // namespace olympus
