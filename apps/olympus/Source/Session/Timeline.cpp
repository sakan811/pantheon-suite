// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: takes, beat locks, markers, and which project version the content needs.

#include "../Session.h"

namespace olympus
{
int Session::findSceneLocked (const juce::String& sceneName) const
{
    const auto wanted = sceneName.trim();
    for (size_t i = 0; i < scenes.size(); ++i)
        if (scenes[i]->name.equalsIgnoreCase (wanted))
            return (int) i;
    return -1;
}

void Session::routingChangedLocked()
{
    updateLatenciesLocked();
    refreshMonitoringLocked();
}

Scene Session::captureSceneLocked (const juce::String& sceneName) const
{
    Scene scene;
    scene.name = sceneName;
    scene.masterDb = masterDb;
    for (const auto& s : masterChain)
        scene.masterInserts.push_back ({ s->plugin, s->bypass });
    for (const auto& t : tracks)
    {
        SceneStrip strip;
        strip.gainDb = t->gainDb;
        strip.pan = t->pan;
        strip.width = t->width;
        strip.mute = t->mute;
        strip.solo = t->solo;
        strip.sends = t->sends;
        for (const auto& s : t->chain)
            strip.inserts.push_back ({ s->plugin, s->bypass });
        if (t->instrument != nullptr)
            strip.instrument = SceneInsert { t->instrument->plugin, t->instrument->bypass };
        scene.strips.push_back (std::move (strip));
    }
    for (const auto& g : groups)
        scene.vcas.push_back ({ g.name, g.vcaDb });
    return scene;
}

int Session::nextTakeGroupLocked() const
{
    int highest = -1;
    for (const auto& t : tracks)
    {
        for (const auto& c : t->clips)
            highest = juce::jmax (highest, c.takeGroup);
        for (const auto& p : t->playlists)
            for (const auto& c : p.clips)
                highest = juce::jmax (highest, c.takeGroup);
    }
    return highest + 1;
}

int Session::nextLayerLocked (int track) const
{
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) return 0;
    const auto& clips = tracks[(size_t) track]->clips;
    if (clips.empty()) return 0;
    int highest = clips.front().layer;
    for (const auto& c : clips)
        highest = juce::jmax (highest, c.layer);
    return highest + 1;
}

bool Session::setTrackArm (int track, bool on, juce::String& error, bool alone)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    bool changed = false;
    for (int m : linkedTracksLocked (track, alone, &TrackGroup::arm))
        if (tracks[(size_t) m]->armed != on)
        {
            tracks[(size_t) m]->armed = on;
            changed = true;
        }
    refreshMonitoringLocked();
    if (changed) { publishPlaybackSnapshotLocked(); dirty = true; bumpRevision(); }
    return true;
}

bool Session::setTrackInput (int track, int left, int right, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    if (left < 0) { error = "The left input must be 0 or more."; return false; }
    if (right < -1) { error = "The right input must be 0 or more, or -1 for a mono input."; return false; }
    auto& t = *tracks[(size_t) track];
    if (t.inputLeft != left || t.inputRight != right) { t.inputLeft = left; t.inputRight = right; dirty = true; bumpRevision(); }
    return true;
}

void Session::placeStart (juce::int64& start, juce::int64& ticks, bool locked, juce::int64 newStart) const
{
    if (! locked)
    {
        start = newStart;
        return;
    }
    ticks = beatsToTicks (tempo.samplesToBeats ((double) newStart));
    start = lockedSample (ticks);
}

juce::int64 Session::lockedSampleUnder (const TempoMap& map, juce::int64 ticks)
{
    const double s = map.beatsToSamples (ticksToBeats (ticks));
    return juce::jlimit ((juce::int64) 0, kMaxSafeSample, (juce::int64) std::llround (s));
}

juce::int64 Session::midiLengthUnder (const TempoMap& map, juce::int64 start, double startBeat, double beats)
{
    const double end = map.beatsToSamples (startBeat + beats);
    return std::isfinite (end) ? juce::jlimit ((juce::int64) 1, kMaxSafeSample, (juce::int64) std::llround (end) - start) : (juce::int64) 1;
}

double Session::midiClipBeats (const TempoMap& map, const MidiClip& mc)
{
    const double startBeat = midiClipStartBeat (map, mc);
    const auto gives = [&] (double beats) { return beats > 0.0 && midiLengthUnder (map, mc.start, startBeat, beats) == mc.length; };
    if (gives (mc.lengthBeats)) return mc.lengthBeats;
    const double beats = map.samplesToBeats ((double) mc.end()) - startBeat;
    const double onTick = ticksToBeats (beatsToTicks (beats));
    return gives (onTick) ? onTick : beats;
}

std::vector<Session::BeatMove> Session::relockBeats (const TempoMap& map, bool apply)
{
    std::vector<BeatMove> moves;
    for (size_t t = 0; t < tracks.size(); ++t)
    {
        auto& tr = *tracks[t];
        // the playing clips, then each other playlist's (an entry of the playing one is empty, so it adds nothing)
        for (size_t pl = 0; pl <= tr.playlists.size(); ++pl)
        {
            const juce::String playlist = pl == 0 ? juce::String() : tr.playlists[pl - 1].name;
            auto& clips = pl == 0 ? tr.clips : tr.playlists[pl - 1].clips;
            auto& midiClips = pl == 0 ? tr.midiClips : tr.playlists[pl - 1].midiClips;
            for (size_t i = 0; i < clips.size(); ++i)
            {
                auto& c = clips[i];
                if (! c.beatLocked) continue;
                const juce::int64 to = lockedSampleUnder (map, c.beatTicks);
                if (to == c.start) continue;
                moves.push_back ({ "clip", (int) t, (int) i, c.start, to, playlist });
                if (apply) c.start = to;
            }
            for (size_t i = 0; i < midiClips.size(); ++i)
            {
                auto& mc = midiClips[i];
                const juce::int64 to = mc.beatLocked ? lockedSampleUnder (map, mc.beatTicks) : mc.start;
                const double beats = mc.length > 0 ? midiClipBeats (tempo, mc) : 0.0;
                const double startBeat = mc.beatLocked ? ticksToBeats (mc.beatTicks) : map.samplesToBeats ((double) to);
                const juce::int64 length = mc.length > 0 ? midiLengthUnder (map, to, startBeat, beats) : mc.length;
                if (apply) mc.lengthBeats = beats;
                if (to == mc.start && length == mc.length) continue;
                moves.push_back ({ "midi_clip", (int) t, (int) i, mc.start, to, playlist, mc.length, length });
                if (apply)
                {
                    mc.start = to;
                    mc.length = length;
                }
            }
        }
    }
    for (size_t i = 0; i < markers.size(); ++i)
    {
        auto& m = markers[i];
        if (! m.beatLocked) continue;
        const juce::int64 to = lockedSampleUnder (map, m.beatTicks);
        if (to == m.start) continue;
        moves.push_back ({ "marker", -1, (int) i, m.start, to });
        if (apply) m.start = to;
    }
    if (apply && ! moves.empty())
        std::stable_sort (markers.begin(), markers.end(), [] (const Marker& a, const Marker& b) { return a.start < b.start; });
    return moves;
}

bool Session::anyStretched() const
{
    for (const auto& t : tracks)
    {
        for (const auto& c : t->clips)
            if (c.isStretched()) return true;
        for (const auto& p : t->playlists)
            for (const auto& c : p.clips)
                if (c.isStretched()) return true;
    }
    return false;
}

bool Session::anyPlaylists() const
{
    for (const auto& t : tracks)
        if (! t->playlists.empty()) return true;
    return false;
}

bool Session::anySoloFlags() const
{
    for (const auto& t : tracks)
        if (t->soloIsolate || t->soloSafe) return true;
    return false;
}

bool Session::anyControllers (bool newerKinds) const
{
    const auto has = [newerKinds] (const std::vector<MidiClip>& clips)
    {
        for (const auto& mc : clips)
            for (const auto& c : mc.controllers)
                if (! newerKinds || (c.kind != MidiController::Kind::Cc && c.kind != MidiController::Kind::Bend)) return true;
        return false;
    };
    for (const auto& t : tracks)
    {
        if (has (t->midiClips)) return true;
        for (const auto& p : t->playlists)
            if (has (p.midiClips)) return true;
    }
    return false;
}

bool Session::anyWidth() const
{
    for (const auto& t : tracks)
        if (t->width != 1.0f) return true;
    for (const auto& s : scenes)
        for (const auto& strip : s->strips)
            if (strip.width != 1.0f) return true;
    return false;
}

bool Session::anyAbsentStrip() const
{
    for (const auto& s : scenes)
        if (s->recordedCount() != (int) s->strips.size()) return true;
    return false;
}

bool Session::anyMuteKeepsPreSends() const
{
    for (const auto& t : tracks)
        if (! t->mutePreSends) return true;
    return false;
}

bool Session::anyPostFader() const
{
    for (const auto& t : tracks)
        if (t->hasPostFader()) return true;
    return false;
}

bool Session::anyEffects() const
{
    for (const auto& t : tracks)
        for (const auto* clipList : t->clipLists())
            for (const auto& c : *clipList)
                if (! c.fx.empty()) return true;
    return false;
}

bool Session::anyBeatLocked() const
{
    for (const auto& t : tracks)
    {
        for (const auto& c : t->clips)
            if (c.beatLocked) return true;
        for (const auto& mc : t->midiClips)
            if (mc.beatLocked) return true;
        for (const auto& p : t->playlists)
        {
            for (const auto& c : p.clips)
                if (c.beatLocked) return true;
            for (const auto& mc : p.midiClips)
                if (mc.beatLocked) return true;
        }
    }
    for (const auto& m : markers)
        if (m.beatLocked) return true;
    return false;
}

int Session::addMarker (const juce::String& markerName, juce::int64 sample, bool beatLocked)
{
    const juce::ScopedLock sl (lock);
    Marker m { markerName, 0 };
    placeStart (m.start, m.beatTicks, beatLocked, juce::jmax ((juce::int64) 0, sample));
    m.beatLocked = beatLocked;
    auto at = std::upper_bound (markers.begin(), markers.end(), m.start, [] (juce::int64 s, const Marker& o) { return s < o.start; });
    const int index = (int) (at - markers.begin());
    markers.insert (at, std::move (m));
    dirty = true;
    bumpRevision();
    return index;
}

bool Session::removeMarker (int index, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) markers.size())) { error = "No marker " + juce::String (index); return false; }
    markers.erase (markers.begin() + index);
    dirty = true;
    bumpRevision();
    return true;
}

bool Session::moveMarker (int index, juce::int64 sample, juce::String& error, int* movedTo)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) markers.size())) { error = "No marker " + juce::String (index); return false; }
    Marker m = markers[(size_t) index];
    markers.erase (markers.begin() + index);
    placeStart (m.start, m.beatTicks, m.beatLocked, juce::jmax ((juce::int64) 0, sample));
    auto at = std::upper_bound (markers.begin(), markers.end(), m.start, [] (juce::int64 s, const Marker& o) { return s < o.start; });
    if (movedTo != nullptr) *movedTo = (int) (at - markers.begin());
    markers.insert (at, std::move (m));
    dirty = true;
    bumpRevision();
    return true;
}
} // namespace olympus
