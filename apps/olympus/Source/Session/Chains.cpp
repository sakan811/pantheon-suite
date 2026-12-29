// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: the plugins of a track and of the master, and the automation that follows them.

#include "../Session.h"

namespace olympus
{
bool Session::addPlugin (int track, const juce::String& query, int position, juce::String& error, bool postFader, int sidechainTrack)
{
    double snapRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        snapRate = sampleRate;
    }
    const auto exact = catalog.resolve (query, error);
    if (exact.isEmpty()) return false;
    auto slot = makeSlot (exact, nullptr, error, snapRate);
    if (slot == nullptr) return false;
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
    {
        if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
        error = "No track " + juce::String (track);
        return false;
    }
    if (tracks[(size_t) track]->frozen)
    {
        if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
        error = frozenTrackError (*tracks[(size_t) track]);
        return false;
    }
    if (sidechainTrack >= 0)
    {
        const bool routable = canSidechainTrack (track, sidechainTrack, error) && sidechainInputOk (*slot, sidechainTrack, error);
        if (! routable)
        {
            if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
            return false;
        }
    }
    auto& chain = tracks[(size_t) track]->chain;
    position = position < 0 || position > (int) chain.size() ? (int) chain.size() : position;
    slot->postFader = postFader;
    slot->sidechainTrack = sidechainTrack;
    chain.insert (chain.begin() + position, std::move (slot));
    remapAutomationOnInsert (*tracks[(size_t) track], position);
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::removePlugin (int track, int slot, juce::String& error)
{
    std::unique_ptr<Slot> gone;   // before the lock, so it is destroyed after it
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    auto& trk = *tracks[(size_t) track];
    if (trk.frozen) { error = frozenTrackError (trk); return false; }
    auto& chain = trk.chain;
    if (! juce::isPositiveAndBelow (slot, (int) chain.size())) { error = "No plugin " + juce::String (slot) + " on that track"; return false; }
    if (chain[(size_t) slot]->instance != nullptr) chain[(size_t) slot]->instance->setPlayHead (nullptr);
    gone = std::move (chain[(size_t) slot]);
    chain.erase (chain.begin() + slot);
    remapAutomationOnRemove (trk, slot);
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::movePlugin (int track, int from, int to, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    auto& trk = *tracks[(size_t) track];
    if (trk.frozen) { error = frozenTrackError (trk); return false; }
    auto& chain = trk.chain;
    if (! juce::isPositiveAndBelow (from, (int) chain.size()) || ! juce::isPositiveAndBelow (to, (int) chain.size())) { error = "No such place in the chain"; return false; }
    auto moved = std::move (chain[(size_t) from]);
    chain.erase (chain.begin() + from);
    chain.insert (chain.begin() + to, std::move (moved));
    remapAutomationOnMove (trk, from, to);
    updateLatenciesLocked();   // what a keyed plugin waits for depends on its place
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    return true;
}

bool Session::setBypass (int track, int slot, bool bypass, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (auto* s = slotAt (track, slot, error))
    {
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        s->bypass = bypass;
        updateLatenciesLocked();
        dirty = true;
        return true;
    }
    return false;
}

bool Session::setPluginPoint (int track, int slot, bool postFader, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (auto* s = slotAt (track, slot, error))
    {
        if (s->postFader == postFader)
            return true;
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        s->postFader = postFader;
        updateLatenciesLocked();   // sizes the post-fader buffer for the slot's channels
        dirty = true;
        return true;
    }
    return false;
}

bool Session::setPluginWet (int track, int slot, float wet, juce::String& error)
{
    if (! std::isfinite (wet))
    {
        error = "Wet must be a finite number (0..1).";
        return false;
    }
    wet = juce::jlimit (0.0f, 1.0f, wet);
    const juce::ScopedLock sl (lock);
    if (track == -1)
    {
        if (auto* s = monitorSlotAt (slot, error))
        {
            s->wet = wet;
            bumpRevision();
            return true;
        }
        return false;
    }
    if (track == -2)
    {
        if (auto* s = masterSlot (slot, error))
        {
            s->wet = wet;
            dirty = true;
            bumpRevision();
            return true;
        }
        return false;
    }
    if (auto* s = slotAt (track, slot, error))
    {
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        s->wet = wet;
        dirty = true;
        bumpRevision();
        return true;
    }
    return false;
}

bool Session::setChain (int track, const juce::StringArray& plugins, juce::String& error)
{
    double snapRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        snapRate = sampleRate;
    }
    std::vector<std::unique_ptr<Slot>> fresh;
    auto releaseFresh = [&fresh]
    {
        for (auto& s : fresh)
            if (s->instance != nullptr) { s->instance->releaseResources(); s->instance->setPlayHead (nullptr); }
    };
    for (const auto& p : plugins)
    {
        const auto exact = catalog.resolve (p, error);
        if (exact.isEmpty()) { releaseFresh(); return false; }
        auto slot = makeSlot (exact, nullptr, error, snapRate);
        if (slot == nullptr) { releaseFresh(); return false; }
        fresh.push_back (std::move (slot));
    }
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
    {
        releaseFresh();
        error = "No track " + juce::String (track);
        return false;
    }
    if (tracks[(size_t) track]->frozen)
    {
        releaseFresh();
        error = frozenTrackError (*tracks[(size_t) track]);
        return false;
    }
    auto& trk = *tracks[(size_t) track];
    auto& chain = trk.chain;
    for (auto& s : chain)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    chain.swap (fresh);   // the old plugins go with `fresh`, after the lock
    clearPluginAutomation (trk);
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::copyChain (int from, const std::vector<int>& to, juce::String& error, juce::StringArray* dropped)
{
    struct Snap { juce::String plugin; bool bypass = false; bool postFader = false; float wet = 1.0f; int sidechainTrack = -1; juce::MemoryBlock state; };
    std::vector<Snap> chainSnap;
    std::vector<int> targets;
    double snapRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (from, (int) tracks.size())) { error = "No track " + juce::String (from); return false; }
        for (int t : to)
        {
            if (! juce::isPositiveAndBelow (t, (int) tracks.size())) { error = "No track " + juce::String (t); return false; }
            if (t != from && tracks[(size_t) t]->frozen) { error = frozenTrackError (*tracks[(size_t) t]); return false; }
            if (t != from && std::find (targets.begin(), targets.end(), t) == targets.end())
                targets.push_back (t);
        }
        snapRate = sampleRate;
        chainSnap.reserve (tracks[(size_t) from]->chain.size());
        for (auto& s : tracks[(size_t) from]->chain)
            chainSnap.push_back ({ s->plugin, s->bypass, s->postFader, s->wet, s->sidechainTrack, stateOf (*s) });
    }

    // Every new chain is built outside `lock` so plugin creation does not silence the audio callback:
    // a plugin that cannot be made leaves all the targets as they were.
    std::vector<std::pair<int, std::vector<std::unique_ptr<Slot>>>> built;
    auto releaseBuilt = [] (std::vector<std::unique_ptr<Slot>>& slots)
    {
        for (auto& s : slots)
            if (s->instance != nullptr) { s->instance->releaseResources(); s->instance->setPlayHead (nullptr); }
    };
    for (int t : targets)
    {
        std::vector<std::unique_ptr<Slot>> fresh;
        fresh.reserve (chainSnap.size());
        for (const auto& item : chainSnap)
        {
            auto slot = makeSlot (item.plugin, &item.state, error, snapRate);
            if (slot == nullptr)
            {
                releaseBuilt (fresh);
                for (auto& b : built)
                    releaseBuilt (b.second);
                return false;
            }
            slot->bypass = item.bypass;
            slot->postFader = item.postFader;
            slot->wet = item.wet;
            fresh.push_back (std::move (slot));
        }
        built.emplace_back (t, std::move (fresh));
    }

    const juce::ScopedLock sl (lock);
    for (auto& b : built)
    {
        if (! juce::isPositiveAndBelow (b.first, (int) tracks.size()))
        {
            for (auto& item : built)
                releaseBuilt (item.second);
            error = "No track " + juce::String (b.first);
            return false;
        }
        if (tracks[(size_t) b.first]->frozen)
        {
            for (auto& item : built)
                releaseBuilt (item.second);
            error = frozenTrackError (*tracks[(size_t) b.first]);
            return false;
        }
    }
    for (auto& b : built)
    {
        auto& trk = *tracks[(size_t) b.first];
        releaseBuilt (trk.chain);
        trk.chain.swap (b.second);   // the old plugins go with `built`, after the lock
        clearPluginAutomation (trk);
    }
    // only now, one by one: a loop can come from the chains that replaced the old ones and from the sources set just before
    for (const auto& b : built)
    {
        auto& trk = *tracks[(size_t) b.first];
        for (size_t i = 0; i < trk.chain.size() && i < chainSnap.size(); ++i)
        {
            const int source = chainSnap[i].sidechainTrack;
            juce::String why;
            if (source < 0)
                continue;
            if (canSidechainTrack (b.first, source, why))
                trk.chain[i]->sidechainTrack = source;
            else if (dropped != nullptr)
                dropped->add ("Track '" + trk.name + "', slot " + juce::String ((int) i) + " (" + trk.chain[i]->plugin + "): " + why);
        }
    }
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

Slot* Session::slotAt (int track, int slot, juce::String& error) const
{
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return nullptr; }
    auto& chain = tracks[(size_t) track]->chain;
    if (! juce::isPositiveAndBelow (slot, (int) chain.size())) { error = "No plugin " + juce::String (slot) + " on track " + juce::String (track); return nullptr; }
    return chain[(size_t) slot].get();
}

Slot* Session::instrumentSlot (int track, juce::String& error) const
{
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return nullptr; }
    auto* inst = tracks[(size_t) track]->instrument.get();
    if (inst == nullptr) { error = "No instrument on track " + juce::String (track); return nullptr; }
    return inst;
}

bool Session::setTrackInstrument (int track, const juce::String& query, juce::String& error,
                         const std::function<void()>& onBeforeReplace, int* lanesRemoved)
{
    double snapRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto& trk = *tracks[(size_t) track];
        if (trk.isBus()) { error = "Cannot set an instrument on a bus track."; return false; }
        if (trk.frozen) { error = frozenTrackError (trk); return false; }
        snapRate = sampleRate;
    }
    const auto exact = catalog.resolve (query, error);
    if (exact.isEmpty()) return false;
    auto slot = makeSlot (exact, nullptr, error, snapRate);
    if (slot == nullptr) return false;
    if (onBeforeReplace)
        onBeforeReplace();
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
    {
        if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
        error = "No track " + juce::String (track);
        return false;
    }
    auto& trk = *tracks[(size_t) track];
    if (trk.isBus())
    {
        if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
        error = "Cannot set an instrument on a bus track.";
        return false;
    }
    if (trk.frozen)
    {
        if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
        error = frozenTrackError (trk);
        return false;
    }
    if (trk.instrument != nullptr && trk.instrument->instance != nullptr)
        trk.instrument->instance->setPlayHead (nullptr);
    std::swap (trk.instrument, slot);   // the old one goes with `slot`, after the lock
    const int removed = clearInstrumentAutomation (trk);
    if (lanesRemoved != nullptr) *lanesRemoved = removed;
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::removeTrackInstrument (int track, juce::String& error, int* lanesRemoved)
{
    std::unique_ptr<Slot> gone;   // before the lock, so it is destroyed after it
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    auto& trk = *tracks[(size_t) track];
    if (trk.frozen) { error = frozenTrackError (trk); return false; }
    if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
    if (trk.instrument->instance != nullptr)
        trk.instrument->instance->setPlayHead (nullptr);
    gone = std::move (trk.instrument);
    const int removed = clearInstrumentAutomation (trk);
    if (lanesRemoved != nullptr) *lanesRemoved = removed;
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::bypassTrackInstrument (int track, bool bypass, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    auto& trk = *tracks[(size_t) track];
    if (trk.frozen) { error = frozenTrackError (trk); return false; }
    if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
    trk.instrument->bypass = bypass;
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::addMasterPlugin (const juce::String& query, int position, juce::String& error)
{
    double snapRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        snapRate = sampleRate;
    }
    const auto exact = catalog.resolve (query, error);
    if (exact.isEmpty()) return false;
    auto slot = makeSlot (exact, nullptr, error, snapRate);
    if (slot == nullptr) return false;
    const juce::ScopedLock sl (lock);
    position = position < 0 || position > (int) masterChain.size() ? (int) masterChain.size() : position;
    masterChain.insert (masterChain.begin() + position, std::move (slot));
    updateLatenciesLocked();
    dirty = true;
    return true;
}

bool Session::removeMasterPlugin (int index, juce::String& error)
{
    std::unique_ptr<Slot> gone;   // before the lock, so it is destroyed after it
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) { error = "No master plugin " + juce::String (index); return false; }
    if (masterChain[(size_t) index]->instance != nullptr) masterChain[(size_t) index]->instance->setPlayHead (nullptr);
    gone = std::move (masterChain[(size_t) index]);
    masterChain.erase (masterChain.begin() + index);
    updateLatenciesLocked();
    dirty = true;
    return true;
}

bool Session::moveMasterPlugin (int from, int to, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (from, (int) masterChain.size()) || ! juce::isPositiveAndBelow (to, (int) masterChain.size()))
    { error = "No master plugin " + juce::String (juce::isPositiveAndBelow (from, (int) masterChain.size()) ? to : from); return false; }
    auto slot = std::move (masterChain[(size_t) from]);
    masterChain.erase (masterChain.begin() + from);
    masterChain.insert (masterChain.begin() + to, std::move (slot));
    dirty = true;
    bumpRevision();
    return true;
}

bool Session::bypassMasterPlugin (int index, bool bypass, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) { error = "No master plugin " + juce::String (index); return false; }
    masterChain[(size_t) index]->bypass = bypass;
    updateLatenciesLocked();   // its dry signal waits only while it runs
    dirty = true;
    bumpRevision();
    return true;
}

bool Session::setMasterChain (const juce::StringArray& plugins, juce::String& error)
{
    double snapRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        snapRate = sampleRate;
    }
    std::vector<std::unique_ptr<Slot>> fresh;
    auto releaseFresh = [&fresh]
    {
        for (auto& s : fresh)
            if (s->instance != nullptr) { s->instance->releaseResources(); s->instance->setPlayHead (nullptr); }
    };
    for (const auto& p : plugins)
    {
        const auto exact = catalog.resolve (p, error);
        if (exact.isEmpty()) { releaseFresh(); return false; }
        auto slot = makeSlot (exact, nullptr, error, snapRate);
        if (slot == nullptr) { releaseFresh(); return false; }
        fresh.push_back (std::move (slot));
    }
    const juce::ScopedLock sl (lock);
    for (auto& s : masterChain)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    masterChain.swap (fresh);   // the old plugins go with `fresh`, after the lock
    updateLatenciesLocked();
    dirty = true;
    return true;
}

Slot* Session::masterSlot (int index) const
{
    if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) return nullptr;
    return masterChain[(size_t) index].get();
}

Slot* Session::masterSlot (int index, juce::String& error) const
{
    if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) { error = "No master plugin " + juce::String (index); return nullptr; }
    return masterChain[(size_t) index].get();
}

int Session::masterLatencyLocked() const
{
    int sum = 0;
    for (const auto& s : masterChain) sum += s->latency();
    return juce::jmax (0, sum);
}

int Session::masterLatency() const
{
    const juce::ScopedLock sl (lock);
    return masterLatencyLocked();
}

bool Session::sharesPluginState (const Track& t)
{
    auto shares = [] (const Slot& s) { return s.plugin.containsIgnoreCase ("Hestia") || s.plugin.containsIgnoreCase ("Iris") || profiles::profileFor (s.plugin).serialOnly; };
    if (t.instrument != nullptr && shares (*t.instrument))
        return true;
    for (const auto& s : t.chain)
        if (shares (*s))
            return true;
    return false;
}

void Session::trackGains (const Track& t, float vcaDb, float& left, float& right)
{
    const float gain = faderGain (t.gainDb, vcaDb);
    float l = 1.0f, r = 1.0f;
    panGains (t.pan, l, r);
    left = gain * l;
    right = gain * r;
}

bool Session::parsePluginTarget (const juce::String& targetId, int& slotIndex, int& paramIndex)
{
    if (! targetId.startsWith ("plugin:"))
        return false;
    const auto rest = targetId.substring (7);
    const int colon = rest.indexOfChar (':');
    if (colon <= 0 || colon + 1 >= rest.length())
        return false;
    const auto sStr = rest.substring (0, colon);
    const auto pStr = rest.substring (colon + 1);
    const bool isInst = (sStr == "-1");
    if ((! isInst && ! sStr.containsOnly ("0123456789")) || ! pStr.containsOnly ("0123456789"))
        return false;
    slotIndex = isInst ? -1 : sStr.getIntValue();
    paramIndex = pStr.getIntValue();
    return slotIndex >= -1 && paramIndex >= 0;
}

void Session::remapAutomationOnInsert (Track& t, int insertedSlot)
{
    for (auto& lane : t.automation)
    {
        if (lane.slotIndex >= insertedSlot)
        {
            ++lane.slotIndex;
            lane.targetId = pluginTargetId (lane.slotIndex, lane.paramIndex);
        }
    }
    int s = -1, p = -1;
    if (parsePluginTarget (t.activeAutoTarget, s, p) && s >= insertedSlot)
        t.activeAutoTarget = pluginTargetId (s + 1, p);
}

void Session::remapAutomationOnRemove (Track& t, int removedSlot)
{
    t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                        [removedSlot] (const AutomationLane& l) { return l.slotIndex == removedSlot; }),
                        t.automation.end());
    for (auto& lane : t.automation)
    {
        if (lane.slotIndex > removedSlot)
        {
            --lane.slotIndex;
            lane.targetId = pluginTargetId (lane.slotIndex, lane.paramIndex);
        }
    }
    int s = -1, p = -1;
    if (parsePluginTarget (t.activeAutoTarget, s, p))
    {
        if (s == removedSlot)
            t.activeAutoTarget = "volume";
        else if (s > removedSlot)
            t.activeAutoTarget = pluginTargetId (s - 1, p);
    }
}

int Session::remapMovedSlot (int s, int from, int to)
{
    if (from == to || s < 0) return s;
    if (s == from) return to;
    if (from < to && s > from && s <= to) return s - 1;
    if (from > to && s >= to && s < from) return s + 1;
    return s;
}

void Session::remapAutomationOnMove (Track& t, int from, int to)
{
    if (from == to) return;
    for (auto& lane : t.automation)
    {
        if (lane.slotIndex >= 0)
        {
            const int mapped = remapMovedSlot (lane.slotIndex, from, to);
            if (mapped != lane.slotIndex)
            {
                lane.slotIndex = mapped;
                lane.targetId = pluginTargetId (lane.slotIndex, lane.paramIndex);
            }
        }
    }
    int s = -1, p = -1;
    if (parsePluginTarget (t.activeAutoTarget, s, p))
    {
        const int mapped = remapMovedSlot (s, from, to);
        if (mapped != s)
            t.activeAutoTarget = pluginTargetId (mapped, p);
    }
}

void Session::clearPluginAutomation (Track& t)
{
    t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                        [] (const AutomationLane& l) { return l.slotIndex >= 0; }),
                        t.automation.end());
    int s = -1, p = -1;
    if (parsePluginTarget (t.activeAutoTarget, s, p) && s >= 0)
        t.activeAutoTarget = "volume";
}

int Session::clearInstrumentAutomation (Track& t)
{
    const auto first = std::remove_if (t.automation.begin(), t.automation.end(),
                                       [] (const AutomationLane& l) { return l.slotIndex == -1 && l.paramIndex >= 0; });
    const int removed = (int) (t.automation.end() - first);
    t.automation.erase (first, t.automation.end());
    int s = -1, p = -1;
    if (parsePluginTarget (t.activeAutoTarget, s, p) && s == -1)
        t.activeAutoTarget = "volume";
    return removed;
}

const AutomationLane* Session::findActiveLane (const std::vector<AutomationLane>& lanes, juce::StringRef targetId)
{
    for (const auto& lane : lanes)
        if (lane.enabled && ! lane.overriding && ! lane.points.empty() && lane.targetId == targetId)
            return &lane;
    return nullptr;
}
} // namespace olympus
