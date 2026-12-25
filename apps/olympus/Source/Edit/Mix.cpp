// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: faders, groups, scenes.

#include "../Edit.h"

namespace olympus
{
bool Editor::setTrackGain (int track, float db, juce::String& error, bool alone)
{
    if (! std::isfinite (db)) { error = "Track gain must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    const float target = juce::jlimit (-100.0f, 12.0f, db);
    const auto members = session.linkedTracksLocked (track, alone, &TrackGroup::gain);
    if (members.size() == 1)
    {
        auto& t = *session.tracks[(size_t) track];
        if (same (target, t.gainDb)) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.gainDb = target;
        record (before, "Track gain");
        return true;
    }
    // the step is the requested change of this track, limited so that the quietest audible member stays above -100 and the loudest below +12;
    // a member at -100 (silent) is not counted in the fall, so it stays silent and does not hold the others back
    float lowest = 12.0f, highest = -100.0f;
    bool audible = false;
    for (int m : members)
    {
        const float g = session.tracks[(size_t) m]->gainDb;
        if (g > -99.999f) { lowest = juce::jmin (lowest, g); audible = true; }
        highest = juce::jmax (highest, g);
    }
    const float fallLimit = audible ? -100.0f - lowest : 0.0f;
    const float step = juce::jlimit (fallLimit, 12.0f - highest, target - session.tracks[(size_t) track]->gainDb);
    if (step == 0.0f) return true;
    auto before = captureIfNeeded (kNoMidi);
    for (int m : members)
    {
        auto& t = *session.tracks[(size_t) m];
        t.gainDb = juce::jlimit (-100.0f, 12.0f, t.gainDb + step);
    }
    record (before, "Track gain");
    return true;
}

bool Editor::setTrackPan (int track, float pan, juce::String& error)
{
    if (! std::isfinite (pan)) { error = "Track pan must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    const float value = juce::jlimit (-1.0f, 1.0f, pan);
    if (same (value, t.pan)) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.pan = value;
    record (before, "Track pan");
    return true;
}

bool Editor::setTrackWidth (int track, float width, juce::String& error)
{
    if (! std::isfinite (width)) { error = "Track width must be a finite number."; return false; }
    if (width < -1.0f || width > 1.0f) { error = "Track width must be from -1 to 1."; return false; }
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (juce::exactlyEqual (width, t.width)) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.width = width;
    record (before, "Track width");
    return true;
}

bool Editor::setTrackMute (int track, bool on, juce::String& error, bool alone)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    const auto members = session.linkedTracksLocked (track, alone, &TrackGroup::mute);
    if (std::none_of (members.begin(), members.end(), [this, on] (int m) { return session.tracks[(size_t) m]->mute != on; })) return true;
    auto before = captureIfNeeded (kNoMidi);
    for (int m : members)
        session.tracks[(size_t) m]->mute = on;
    record (before, on ? "Mute track" : "Unmute track");
    return true;
}

bool Editor::setTrackSolo (int track, bool on, juce::String& error, bool alone)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    if (session.tracks[(size_t) track]->soloSafe && session.tracks[(size_t) track]->solo != on) { error = soloSafeError (track); return false; }
    auto members = session.linkedTracksLocked (track, alone, &TrackGroup::solo);
    members.erase (std::remove_if (members.begin(), members.end(), [this] (int m) { return session.tracks[(size_t) m]->soloSafe; }), members.end());
    if (std::none_of (members.begin(), members.end(), [this, on] (int m) { return session.tracks[(size_t) m]->solo != on; })) return true;
    auto before = captureIfNeeded (kNoMidi);
    for (int m : members)
        session.tracks[(size_t) m]->solo = on;
    record (before, on ? "Solo track" : "Unsolo track");
    return true;
}

bool Editor::setTrackSoloIsolate (int track, bool on, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.soloIsolate == on) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.soloIsolate = on;
    record (before, "Solo isolate");
    return true;
}

bool Editor::setTrackMutePreSends (int track, bool on, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.mutePreSends == on) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.mutePreSends = on;
    record (before, "Mute pre sends");
    return true;
}

bool Editor::setTrackSoloSafe (int track, bool on, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.soloSafe == on) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.soloSafe = on;
    record (before, "Solo safe");
    return true;
}

bool Editor::setTrackMonitor (int track, MonitorMode mode, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.isBus() || t.isMidi) { error = "Track '" + t.name + "' has no input to monitor: input monitoring is for audio tracks."; return false; }
    if (t.monitor == mode) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.monitor = mode;
    session.refreshMonitoringLocked();
    record (before, "Input monitoring");
    return true;
}

void Editor::publishDirect()
{
    session.dirty = true;
    session.publishPlaybackSnapshotLocked();
    session.bumpRevision();
}

bool Editor::setTrackColour (int track, juce::uint32 argb, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.colour == argb) return true;
    auto before = captureStructuralXml();
    t.colour = argb;
    publishDirect();
    recordStructural (std::move (before), "Track colour");
    return true;
}

bool Editor::setTrackPolarity (int track, bool on, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    if (t.polarity == on) return true;
    auto before = captureStructuralXml();
    t.polarity = on;
    publishDirect();
    recordStructural (std::move (before), on ? "Polarity on" : "Polarity off");
    return true;
}

bool Editor::setTrackGroup (int track, int group, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    if (! (group == -1 || juce::isPositiveAndBelow (group, (int) session.groups.size())))
    {
        error = "No group " + juce::String (group);
        return false;
    }
    auto& t = *session.tracks[(size_t) track];
    if (t.group == group) return true;
    auto before = captureStructuralXml();
    t.group = group;
    publishDirect();
    recordStructural (std::move (before), "Track group");
    return true;
}

int Editor::addGroup (juce::String name, juce::String& error, TrackGroup links, int member)
{
    const juce::ScopedLock sl (session.lock);
    if (member != -1 && ! isTrack (member)) { error = "No track " + juce::String (member); return -1; }
    const auto text = name.trim();
    if (text.isEmpty()) { error = "The group needs a name."; return -1; }
    if (! std::isfinite (links.vcaDb)) { error = "The VCA offset must be a finite number."; return -1; }
    auto before = captureStructuralXml();
    TrackGroup g = links;
    g.name = text;
    g.vcaDb = juce::jlimit (-100.0f, 12.0f, g.vcaDb);
    session.groups.push_back (g);
    const int index = (int) session.groups.size() - 1;
    if (member != -1)
        session.tracks[(size_t) member]->group = index;
    publishDirect();
    recordStructural (std::move (before), "Add group");
    return index;
}

bool Editor::setGroup (int group, TrackGroup value, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! juce::isPositiveAndBelow (group, (int) session.groups.size())) { error = "No group " + juce::String (group); return false; }
    if (! std::isfinite (value.vcaDb)) { error = "The VCA offset must be a finite number."; return false; }
    value.name = value.name.trim();
    if (value.name.isEmpty()) { error = "The group needs a name."; return false; }
    value.vcaDb = juce::jlimit (-100.0f, 12.0f, value.vcaDb);
    auto& g = session.groups[(size_t) group];
    if (g.name == value.name && g.colour == value.colour && g.active == value.active && g.gain == value.gain && g.mute == value.mute
        && g.solo == value.solo && g.arm == value.arm && same (g.vcaDb, value.vcaDb))
        return true;
    auto before = captureStructuralXml();
    if (g.name != value.name) renameInScenesLocked (group, value.name);
    g = value;
    publishDirect();
    recordStructural (std::move (before), "Edit group");
    return true;
}

void Editor::renameInScenesLocked (int group, const juce::String& to)
{
    const auto from = session.groups[(size_t) group].name;
    int nth = 0;
    for (int g = 0; g < group; ++g)
        if (session.groups[(size_t) g].name == from) ++nth;
    const bool taken = std::any_of (session.groups.begin(), session.groups.end(), [&to] (const TrackGroup& g) { return g.name == to; });
    for (auto& saved : session.scenes)
    {
        auto scene = *saved;
        int left = nth;
        const auto own = std::find_if (scene.vcas.begin(), scene.vcas.end(), [&] (const SceneVca& v) { return v.group == from && left-- == 0; });
        const float db = own != scene.vcas.end() ? own->vcaDb : 0.0f;
        if (own != scene.vcas.end()) own->group = from + "\n"; // no name has a line break: set apart while the stale ones go
        if (! taken)
            scene.vcas.erase (std::remove_if (scene.vcas.begin(), scene.vcas.end(), [&to] (const SceneVca& v) { return v.group == to; }), scene.vcas.end());
        for (auto& v : scene.vcas)
            if (v.group == from + "\n") v = { to, db };
        saved = std::make_shared<const Scene> (std::move (scene));
    }
}

bool Editor::removeGroup (int group, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! juce::isPositiveAndBelow (group, (int) session.groups.size())) { error = "No group " + juce::String (group); return false; }
    auto before = captureStructuralXml();
    for (auto& t : session.tracks)
    {
        if (t->group == group)
            t->group = -1;
        else if (t->group > group)
            --t->group;
    }
    session.groups.erase (session.groups.begin() + group);
    publishDirect();
    recordStructural (std::move (before), "Remove group");
    return true;
}

bool Editor::setGroupVca (int group, float db, juce::String& error)
{
    if (! std::isfinite (db)) { error = "The VCA offset must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    if (! juce::isPositiveAndBelow (group, (int) session.groups.size())) { error = "No group " + juce::String (group); return false; }
    auto& g = session.groups[(size_t) group];
    const float value = juce::jlimit (-100.0f, 12.0f, db);
    if (same (value, g.vcaDb)) return true;
    auto before = captureIfNeeded (kNoMidi);
    g.vcaDb = value;
    record (before, "Group VCA");
    return true;
}

bool Editor::renameTrack (int track, const juce::String& name, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    auto& t = *session.tracks[(size_t) track];
    const auto text = name.trim();
    if (text.isEmpty()) { error = "The name is empty."; return false; }
    if (text == t.name) return true;
    auto before = captureIfNeeded (kNoMidi);
    t.name = text;
    record (before, "Rename track");
    return true;
}

bool Editor::saveScene (const juce::String& name, bool overwrite, juce::String& error, bool* replaced)
{
    if (sceneBusy (error)) return false;
    const juce::ScopedLock sl (session.lock);
    const auto text = name.trim();
    if (text.isEmpty()) { error = "The scene needs a name."; return false; }
    const int at = session.findSceneLocked (text);
    if (at >= 0 && ! overwrite)
    {
        error = "A scene named '" + session.scenes[(size_t) at]->name + "' exists: give overwrite true to replace it, or another name.";
        return false;
    }
    if (at < 0 && (int) session.scenes.size() >= kMaxScenes)
    {
        error = "A project holds " + juce::String (kMaxScenes) + " scenes at most: delete one first.";
        return false;
    }
    auto before = captureIfNeeded (kNoMidi);
    auto scene = std::make_shared<const Scene> (session.captureSceneLocked (text));
    if (replaced != nullptr) *replaced = at >= 0;
    if (at >= 0) session.scenes[(size_t) at] = std::move (scene);
    else         session.scenes.push_back (std::move (scene));
    record (before, "Save scene");
    return true;
}

bool Editor::deleteScene (const juce::String& name, juce::String& error)
{
    if (sceneBusy (error)) return false;
    const juce::ScopedLock sl (session.lock);
    const int at = session.findSceneLocked (name);
    if (at < 0) { error = noSceneError (name); return false; }
    auto before = captureIfNeeded (kNoMidi);
    session.scenes.erase (session.scenes.begin() + at);
    record (before, "Delete scene");
    return true;
}

bool Editor::renameScene (const juce::String& name, const juce::String& newName, juce::String& error)
{
    if (sceneBusy (error)) return false;
    const juce::ScopedLock sl (session.lock);
    const int at = session.findSceneLocked (name);
    if (at < 0) { error = noSceneError (name); return false; }
    const auto text = newName.trim();
    if (text.isEmpty()) { error = "The scene needs a name."; return false; }
    if (const int other = session.findSceneLocked (text); other >= 0 && other != at)
    {
        error = "A scene named '" + session.scenes[(size_t) other]->name + "' exists: give another name.";
        return false;
    }
    if (text == session.scenes[(size_t) at]->name) return true;
    auto before = captureIfNeeded (kNoMidi);
    Scene renamed = *session.scenes[(size_t) at]; // the undo steps share the old one
    renamed.name = text;
    session.scenes[(size_t) at] = std::make_shared<const Scene> (std::move (renamed));
    record (before, "Rename scene");
    return true;
}

bool Editor::recallScene (const juce::String& name, bool dryRun, SceneRecall& out, juce::String& error)
{
    out = {};
    if (sceneBusy (error)) return false;
    const juce::ScopedLock sl (session.lock);
    const int at = session.findSceneLocked (name);
    if (at < 0) { error = noSceneError (name); return false; }
    const auto scene = session.scenes[(size_t) at]; // held: an undo snapshot below must not be able to drop it
    const Scene mix = planSceneLocked (*scene, out);
    if (dryRun || out.changes.empty())
        return true;
    // the sends and bypasses are structure, so the step is an XML snapshot, as theirs are
    auto before = captureStructuralXml();
    applyMixLocked (mix);
    publishDirect();
    recordStructural (std::move (before), "Recall scene");
    return true;
}

bool Editor::diffScenes (const juce::String& a, const std::optional<juce::String>& b, std::vector<SceneChange>& out, juce::String& error) const
{
    out.clear();
    const juce::ScopedLock sl (session.lock);
    const int first = session.findSceneLocked (a);
    if (first < 0) { error = noSceneError (a); return false; }
    if (! b)
    {
        out = compareMixesLocked (*session.scenes[(size_t) first], session.captureSceneLocked ({}));
        return true;
    }
    const int second = session.findSceneLocked (*b);
    if (second < 0) { error = noSceneError (*b); return false; }
    out = compareMixesLocked (*session.scenes[(size_t) first], *session.scenes[(size_t) second]);
    return true;
}

bool Editor::sceneBusy (juce::String& error) const
{
    // asked before the lock: a render holds it for its whole run
    if (session.renderBusy.load()) { error = "A render is running: wait for it or cancel it first."; return true; }
    if (session.recording.load()) { error = "A take is recording: stop recording, then use the scenes."; return true; }
    return false;
}

void Editor::planInserts (const std::vector<SceneInsert>& wanted, std::vector<SceneInsert>& mix, int track, const juce::String& where,
                         SceneRecall& out)
{
    for (size_t j = 0; j < wanted.size(); ++j)
    {
        const auto item = "bypass of '" + wanted[j].plugin + "' in slot " + juce::String ((int) j);
        if (j >= mix.size())
            out.skipped.push_back ({ track, where, item, "there is no slot " + juce::String ((int) j) + " now" });
        else if (mix[j].plugin != wanted[j].plugin)
            out.skipped.push_back ({ track, where, item, "slot " + juce::String ((int) j) + " now holds '" + mix[j].plugin + "'" });
        else
            mix[j].bypass = wanted[j].bypass;
    }
}

Scene Editor::planSceneLocked (const Scene& scene, SceneRecall& out)
{
    const Scene now = session.captureSceneLocked ({});
    Scene mix = now;
    const int recorded = (int) scene.strips.size();
    const int n = juce::jmin (recorded, (int) session.tracks.size());   // a strip that is not recorded among them is passed over

    mix.masterDb = scene.masterDb;
    planInserts (scene.masterInserts, mix.masterInserts, -1, "Master", out);
    for (int i = n; i < recorded; ++i)
        if (scene.records (i))
            out.skipped.push_back ({ i, sceneTrackName (i), "the whole track", "there is no track " + juce::String (i) + " now" });

    // the sends are added one by one onto the recorded tracks emptied of theirs, so a cycle is judged against the routing the recall leaves
    std::vector<std::vector<AuxSend>> live;
    for (int i = 0; i < n; ++i)
        live.push_back (scene.records (i) ? std::exchange (session.tracks[(size_t) i]->sends, {}) : session.tracks[(size_t) i]->sends);
    for (int i = 0; i < n; ++i)
        for (const auto& send : scene.strips[(size_t) i].sends)
        {
            juce::String reason;
            if (! isTrack (send.targetTrack))
                reason = "there is no track " + juce::String (send.targetTrack) + " now";
            else if (send.targetTrack == i || ! session.tracks[(size_t) send.targetTrack]->isBus())
                reason = "'" + sceneTrackName (send.targetTrack) + "' is not a bus this track can send to";
            else if (session.sendWouldCycleLocked (i, send.targetTrack))
                reason = "it would create a feedback cycle with the routing as it is now";
            if (reason.isNotEmpty())
                out.skipped.push_back ({ i, sceneTrackName (i), "send to track " + juce::String (send.targetTrack), reason });
            else
                session.tracks[(size_t) i]->sends.push_back (send);
        }
    for (int i = 0; i < n; ++i)
        mix.strips[(size_t) i].sends = std::exchange (session.tracks[(size_t) i]->sends, std::move (live[(size_t) i]));

    for (int i = 0; i < n; ++i)
    {
        if (! scene.records (i)) continue;
        const auto& wanted = scene.strips[(size_t) i];
        auto& strip = mix.strips[(size_t) i];
        const auto& t = *session.tracks[(size_t) i];
        strip.gainDb = wanted.gainDb;
        strip.pan = wanted.pan;
        strip.width = wanted.width;
        strip.mute = wanted.mute;
        if (! t.soloSafe)
            strip.solo = wanted.solo;
        else if (wanted.solo != strip.solo)
            out.skipped.push_back ({ i, t.name, "the solo", "the track is solo_safe" });
        if (! t.frozen)
            planInserts (wanted.inserts, strip.inserts, i, t.name, out);
        else if (! wanted.inserts.empty())
            out.skipped.push_back ({ i, t.name, "the chain's bypasses", "the track is frozen" });

        if (wanted.instrument)
        {
            const auto item = "bypass of the instrument '" + wanted.instrument->plugin + "'";
            if (t.frozen)
                out.skipped.push_back ({ i, t.name, item, "the track is frozen" });
            else if (t.instrument == nullptr)
                out.skipped.push_back ({ i, t.name, item, "the track has no instrument now" });
            else if (t.instrument->plugin != wanted.instrument->plugin)
                out.skipped.push_back ({ i, t.name, item, "the instrument now holds '" + t.instrument->plugin + "'" });
            else if (strip.instrument)
                strip.instrument->bypass = wanted.instrument->bypass;
        }

        for (const auto& lane : t.automation)
        {
            if (! lane.enabled || lane.points.empty())
                continue;
            if (lane.targetId == "volume")
                out.automation.add ("Track '" + t.name + "': volume automation plays instead of the recalled fader.");
            else if (lane.targetId == "pan")
                out.automation.add ("Track '" + t.name + "': pan automation plays instead of the recalled pan.");
            else if (juce::isPositiveAndBelow (lane.slotIndex, (int) strip.inserts.size()))
                out.automation.add ("Track '" + t.name + "': automation keeps driving a parameter of '" + strip.inserts[(size_t) lane.slotIndex].plugin
                                    + "' in slot " + juce::String (lane.slotIndex) + "; a scene does not record plugin settings.");
        }
    }

    // groups by name; groups that share a name are matched in order
    for (size_t k = 0; k < scene.vcas.size(); ++k)
    {
        const auto& wanted = scene.vcas[k];
        int nth = 0;
        for (size_t j = 0; j < k; ++j)
            if (scene.vcas[j].group == wanted.group) ++nth;
        SceneVca* found = nullptr;
        for (auto& vca : mix.vcas)
            if (vca.group == wanted.group && nth-- == 0) { found = &vca; break; }
        if (found != nullptr) found->vcaDb = wanted.vcaDb;
        else out.skipped.push_back ({ -1, wanted.group, "the group's VCA offset", "there is no group of this name now" });
    }

    out.changes = compareMixesLocked (now, mix);
    return mix;
}

void Editor::applyMixLocked (const Scene& mix)
{
    session.masterDb = mix.masterDb;
    for (size_t j = 0; j < session.masterChain.size(); ++j)
        session.masterChain[j]->bypass = mix.masterInserts[j].bypass;
    for (size_t i = 0; i < session.tracks.size(); ++i)
    {
        auto& t = *session.tracks[i];
        const auto& strip = mix.strips[i];
        t.gainDb = strip.gainDb;
        t.pan = strip.pan;
        t.width = strip.width;
        t.mute = strip.mute;
        t.solo = strip.solo;
        t.sends = strip.sends;
        for (size_t j = 0; j < t.chain.size(); ++j)
            t.chain[j]->bypass = strip.inserts[j].bypass;
        if (t.instrument != nullptr && strip.instrument)
            t.instrument->bypass = strip.instrument->bypass;
    }
    for (size_t g = 0; g < session.groups.size(); ++g)
        session.groups[g].vcaDb = mix.vcas[g].vcaDb;
    session.routingChangedLocked();
}

juce::String Editor::sceneValueText (const juce::var& v, const char* unit)
{
    if (v.isVoid()) return "none";
    if (v.isBool()) return (bool) v ? "on" : "off";
    if (v.isDouble()) return juce::String ((double) v, 2) + unit;
    if (v.isObject())
        return juce::String ((double) v["level_db"], 2) + " dB " + ((bool) v["pre_fader"] ? "pre-fader" : "post-fader")
               + ((bool) v["mute"] ? ", muted" : "");
    return v.toString();
}

void Editor::addSceneChange (std::vector<SceneChange>& out, int track, const juce::String& where, const juce::String& field,
                            const juce::String& what, const juce::var& from, const juce::var& to, const char* unit,
                            int slot, int target)
{
    out.push_back ({ track, where, field, slot, target, from, to,
                     where + ": " + what + " " + sceneValueText (from, unit) + " -> " + sceneValueText (to, unit) });
}

void Editor::compareInserts (std::vector<SceneChange>& out, int track, const juce::String& where, const std::vector<SceneInsert>& a,
                            const std::vector<SceneInsert>& b)
{
    for (size_t j = 0; j < juce::jmax (a.size(), b.size()); ++j)
    {
        const bool inA = j < a.size(), inB = j < b.size();
        if (! inA || ! inB || a[j].plugin != b[j].plugin)
            addSceneChange (out, track, where, "plugin", "slot " + juce::String ((int) j) + " holds",
                            inA ? juce::var (a[j].plugin) : juce::var(), inB ? juce::var (b[j].plugin) : juce::var(), "", (int) j);
        else if (a[j].bypass != b[j].bypass)
            addSceneChange (out, track, where, "bypass", "bypass of '" + a[j].plugin + "' (slot " + juce::String ((int) j) + ")",
                            a[j].bypass, b[j].bypass, "", (int) j);
    }
}

void Editor::compareInstrument (std::vector<SceneChange>& out, int track, const juce::String& where,
                               const std::optional<SceneInsert>& a, const std::optional<SceneInsert>& b)
{
    if (! a && ! b)
        return;
    if (! a || ! b || a->plugin != b->plugin)
        addSceneChange (out, track, where, "instrument", "instrument holds", a ? juce::var (a->plugin) : juce::var(),
                        b ? juce::var (b->plugin) : juce::var());
    else if (a->bypass != b->bypass)
        addSceneChange (out, track, where, "bypass", "bypass of the instrument '" + a->plugin + "'", a->bypass, b->bypass);
}

std::vector<Editor::SceneChange> Editor::compareMixesLocked (const Scene& a, const Scene& b) const
{
    std::vector<SceneChange> out;
    const auto number = [&out] (int track, const juce::String& where, const char* field, const char* what, float from, float to, const char* unit)
    {
        if (! juce::exactlyEqual (from, to))
            addSceneChange (out, track, where, field, what, (double) from, (double) to, unit);
    };
    const auto sendValue = [] (const AuxSend& s)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("level_db", (double) s.levelDb);
        o->setProperty ("pre_fader", s.preFader);
        o->setProperty ("mute", s.mute);
        return juce::var (o);
    };
    const auto sendTo = [] (const std::vector<AuxSend>& sends, int target) -> const AuxSend*
    {
        for (const auto& s : sends)
            if (s.targetTrack == target) return &s;
        return nullptr;
    };

    number (-1, "Master", "master_db", "fader", a.masterDb, b.masterDb, " dB");
    compareInserts (out, -1, "Master", a.masterInserts, b.masterInserts);

    for (size_t i = 0; i < juce::jmax (a.strips.size(), b.strips.size()); ++i)
    {
        const int track = (int) i;
        const auto where = sceneTrackName (track);
        const bool inA = a.records (track), inB = b.records (track);
        if (! inA || ! inB)
        {
            if (inA != inB)
                addSceneChange (out, track, where, "strip", "the track is", inA ? "recorded" : "not recorded", inB ? "recorded" : "not recorded");
            continue;
        }
        const auto& x = a.strips[i];
        const auto& y = b.strips[i];
        number (track, where, "gain_db", "fader", x.gainDb, y.gainDb, " dB");
        number (track, where, "pan", "pan", x.pan, y.pan, "");
        number (track, where, "width", "width", x.width, y.width, "");
        if (x.mute != y.mute) addSceneChange (out, track, where, "mute", "mute", x.mute, y.mute);
        if (x.solo != y.solo) addSceneChange (out, track, where, "solo", "solo", x.solo, y.solo);
        for (const auto& s : x.sends)
        {
            const auto* other = sendTo (y.sends, s.targetTrack);
            if (other == nullptr || ! juce::exactlyEqual (s.levelDb, other->levelDb) || s.preFader != other->preFader || s.mute != other->mute)
                addSceneChange (out, track, where, "send", "send to '" + sceneTrackName (s.targetTrack) + "'", sendValue (s),
                                other != nullptr ? sendValue (*other) : juce::var(), "", -1, s.targetTrack);
        }
        for (const auto& s : y.sends)
            if (sendTo (x.sends, s.targetTrack) == nullptr)
                addSceneChange (out, track, where, "send", "send to '" + sceneTrackName (s.targetTrack) + "'", juce::var(), sendValue (s),
                                "", -1, s.targetTrack);
        compareInserts (out, track, where, x.inserts, y.inserts);
        compareInstrument (out, track, where, x.instrument, y.instrument);
    }

    // groups by name and, among equal names, by order
    const auto vcaOf = [] (const std::vector<SceneVca>& list, const juce::String& group, int nth) -> const SceneVca*
    {
        for (const auto& v : list)
            if (v.group == group && nth-- == 0) return &v;
        return nullptr;
    };
    const auto nthOf = [] (const std::vector<SceneVca>& list, size_t k)
    {
        int nth = 0;
        for (size_t j = 0; j < k; ++j)
            if (list[j].group == list[k].group) ++nth;
        return nth;
    };
    for (size_t k = 0; k < a.vcas.size(); ++k)
    {
        const auto* other = vcaOf (b.vcas, a.vcas[k].group, nthOf (a.vcas, k));
        if (other == nullptr || ! juce::exactlyEqual (a.vcas[k].vcaDb, other->vcaDb))
            addSceneChange (out, -1, a.vcas[k].group, "vca_db", "VCA offset", (double) a.vcas[k].vcaDb,
                            other != nullptr ? juce::var ((double) other->vcaDb) : juce::var(), " dB");
    }
    for (size_t k = 0; k < b.vcas.size(); ++k)
        if (vcaOf (a.vcas, b.vcas[k].group, nthOf (b.vcas, k)) == nullptr)
            addSceneChange (out, -1, b.vcas[k].group, "vca_db", "VCA offset", juce::var(), (double) b.vcas[k].vcaDb, " dB");
    return out;
}
} // namespace olympus
