// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: adding, removing, moving, copying and freezing tracks; sends, sidechains and the playheads' order.

#include "../Session.h"

namespace olympus
{
bool Session::addTrack (const juce::File& file, juce::String trackName, juce::String& error)
{
    auto audio = loadPooled (file, error);
    if (audio == nullptr)
        return false;
    auto track = std::make_unique<Track>();
    track->name = trackName.isNotEmpty() ? trackName : file.getFileNameWithoutExtension();
    Clip clip;
    clip.name = file.getFileNameWithoutExtension();
    clip.file = file;
    clip.audio = audio;
    clip.length = audio->getNumSamples();
    clip.layer = 0; // the only clip of a new track (nextLayerLocked of an empty track)
    track->clips.push_back (std::move (clip));
    const juce::ScopedLock sl (lock);
    makeTrackLocked (*track);
    tracks.push_back (std::move (track));
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

int Session::addEmptyTrack (juce::String trackName)
{
    auto track = std::make_unique<Track>();
    const juce::ScopedLock sl (lock);
    track->name = trackName.isNotEmpty() ? trackName : "Track " + juce::String ((int) tracks.size() + 1);
    makeTrackLocked (*track);
    tracks.push_back (std::move (track));
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return (int) tracks.size() - 1;
}

int Session::addMidiTrack (juce::String trackName)
{
    auto track = std::make_unique<Track>();
    track->kind = TrackKind::Midi;
    track->isMidi = true;
    track->synth = std::make_unique<BasicSynth>();
    const juce::ScopedLock sl (lock);
    track->name = trackName.isNotEmpty() ? trackName : "MIDI " + juce::String ((int) tracks.size() + 1);
    const bool setInitialRate = (sampleRate <= 0.0);
    if (setInitialRate)
        setSampleRateLocked (44100.0);
    tempo.sampleRate = sampleRate;
    makeTrackLocked (*track);
    tracks.push_back (std::move (track));
    if (setInitialRate)
        prepareLocked (false);
    else
        updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return (int) tracks.size() - 1;
}

int Session::addBusTrack (const juce::String& busName, juce::String& error)
{
    juce::ignoreUnused (error);
    auto track = std::make_unique<Track>();
    track->kind = TrackKind::Bus;
    track->isMidi = false;
    const juce::ScopedLock sl (lock);
    track->name = busName.isNotEmpty() ? busName : "Bus " + juce::String ((int) tracks.size() + 1);
    makeTrackLocked (*track);
    tracks.push_back (std::move (track));
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return (int) tracks.size() - 1;
}

bool Session::setTrackOutput (int track, int targetBus, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    if (targetBus < -1 || targetBus >= (int) tracks.size()) { error = "No bus track " + juce::String (targetBus); return false; }
    if (targetBus == track) { error = "A track cannot route to itself."; return false; }
    if (targetBus >= 0)
    {
        if (! tracks[(size_t) targetBus]->isBus())
        {
            error = "Target track '" + tracks[(size_t) targetBus]->name + "' is not a bus.";
            return false;
        }
        if (wouldCreateCycleLocked (track, targetBus))
        {
            error = "Routing '" + tracks[(size_t) track]->name + "' to '" + tracks[(size_t) targetBus]->name + "' would create a feedback cycle.";
            return false;
        }
    }
    auto& t = *tracks[(size_t) track];
    if (t.outputTrack == targetBus)
        return true;
    t.outputTrack = targetBus;
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::setTrackSend (int track, int targetBus, float levelDb, bool preFader, bool mute, juce::String& error)
{
    if (! std::isfinite (levelDb))
    {
        error = "Send level must be a finite number.";
        return false;
    }
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    if (! juce::isPositiveAndBelow (targetBus, (int) tracks.size())) { error = "No bus track " + juce::String (targetBus); return false; }
    if (targetBus == track) { error = "A track cannot send to itself."; return false; }
    if (! tracks[(size_t) targetBus]->isBus())
    {
        error = "Target track '" + tracks[(size_t) targetBus]->name + "' is not a bus.";
        return false;
    }
    if (wouldCreateCycleLocked (track, targetBus))
    {
        error = "Sending from '" + tracks[(size_t) track]->name + "' to '" + tracks[(size_t) targetBus]->name + "' would create a feedback cycle.";
        return false;
    }
    const float clampedDb = juce::jlimit (-100.0f, 12.0f, levelDb);
    auto& sends = tracks[(size_t) track]->sends;
    for (auto& s : sends)
    {
        if (s.targetTrack == targetBus)
        {
            s.levelDb = clampedDb;
            s.preFader = preFader;
            s.mute = mute;
            updateLatenciesLocked();
            publishPlaybackSnapshotLocked();
            dirty = true;
            return true;
        }
    }
    sends.push_back ({ targetBus, clampedDb, preFader, mute });
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::removeTrackSend (int track, int sendIndex, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    auto& sends = tracks[(size_t) track]->sends;
    if (! juce::isPositiveAndBelow (sendIndex, (int) sends.size()))
    {
        error = "No send " + juce::String (sendIndex) + " on track " + juce::String (track);
        return false;
    }
    sends.erase (sends.begin() + sendIndex);
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::setTrackSends (int track, const std::vector<AuxSend>& newSends, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    auto oldSends = tracks[(size_t) track]->sends;
    tracks[(size_t) track]->sends.clear();
    for (const auto& snd : newSends)
    {
        if (! std::isfinite (snd.levelDb))
        {
            tracks[(size_t) track]->sends = std::move (oldSends);
            error = "Send level must be a finite number.";
            return false;
        }
        if (! juce::isPositiveAndBelow (snd.targetTrack, (int) tracks.size()))
        {
            tracks[(size_t) track]->sends = std::move (oldSends);
            error = "No bus track " + juce::String (snd.targetTrack);
            return false;
        }
        if (snd.targetTrack == track)
        {
            tracks[(size_t) track]->sends = std::move (oldSends);
            error = "A track cannot send to itself.";
            return false;
        }
        if (! tracks[(size_t) snd.targetTrack]->isBus())
        {
            tracks[(size_t) track]->sends = std::move (oldSends);
            error = "Target track '" + tracks[(size_t) snd.targetTrack]->name + "' is not a bus.";
            return false;
        }
        if (wouldCreateCycleLocked (track, snd.targetTrack))
        {
            tracks[(size_t) track]->sends = std::move (oldSends);
            error = "Sending from '" + tracks[(size_t) track]->name + "' to '" + tracks[(size_t) snd.targetTrack]->name + "' would create a feedback cycle.";
            return false;
        }
        const float clampedDb = juce::jlimit (-100.0f, 12.0f, snd.levelDb);
        auto& sends = tracks[(size_t) track]->sends;
        bool updated = false;
        for (auto& existing : sends)
        {
            if (existing.targetTrack == snd.targetTrack)
            {
                existing.levelDb = clampedDb;
                existing.preFader = snd.preFader;
                existing.mute = snd.mute;
                updated = true;
                break;
            }
        }
        if (! updated)
            sends.push_back ({ snd.targetTrack, clampedDb, snd.preFader, snd.mute });
    }
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

bool Session::canSidechainTrack (int track, int sourceTrack, juce::String& error) const
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
    if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
    if (sourceTrack < -1 || sourceTrack >= (int) tracks.size()) { error = "No track " + juce::String (sourceTrack); return false; }
    if (sourceTrack == track) { error = "A track cannot sidechain from itself."; return false; }
    if (sourceTrack >= 0 && wouldCreateCycleLocked (sourceTrack, track))
    {
        error = "Sidechaining '" + tracks[(size_t) track]->name + "' from '" + tracks[(size_t) sourceTrack]->name + "' would create a feedback cycle.";
        return false;
    }
    return true;
}

bool Session::sidechainInputOk (const Slot& s, int sourceTrack, juce::String& error)
{
    if (sourceTrack < 0) return true;
    if (s.instance == nullptr)
    {
        error = "'" + s.plugin + "' is not installed on this machine, so it cannot be keyed from another track.";
        return false;
    }
    if (s.instance->getTotalNumInputChannels() < 4)
    {
        error = "'" + s.plugin + "' has no sidechain input, so it cannot be keyed from another track.";
        return false;
    }
    return true;
}

bool Session::checkSidechainRoute (int track, int slot, int sourceTrack, juce::String& error) const
{
    const juce::ScopedLock sl (lock);
    auto* s = slotAt (track, slot, error);
    if (s == nullptr) return false;
    if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
    if (sourceTrack < -1 || sourceTrack >= (int) tracks.size()) { error = "No track " + juce::String (sourceTrack); return false; }
    if (sourceTrack == track) { error = "A track cannot sidechain from itself."; return false; }
    if (sourceTrack >= 0 && wouldCreateCycleLocked (sourceTrack, track))
    {
        error = "Sidechaining '" + tracks[(size_t) track]->name + "' from '" + tracks[(size_t) sourceTrack]->name + "' would create a feedback cycle.";
        return false;
    }
    return sidechainInputOk (*s, sourceTrack, error);
}

bool Session::setSlotSidechain (int track, int slot, int sourceTrack, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! checkSidechainRoute (track, slot, sourceTrack, error))
        return false;
    auto* s = slotAt (track, slot, error);
    if (s->sidechainTrack == sourceTrack)
        return true;
    s->sidechainTrack = sourceTrack;
    updateLatenciesLocked();
    dirty = true;
    return true;
}

int Session::addClip (int track, const juce::File& file, juce::int64 startSample, juce::String& error, juce::int64 offset, juce::int64 length)
{
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return -1; }
    }
    auto audio = loadPooled (file, error);
    if (audio == nullptr)
        return -1;
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return -1; }
    const juce::int64 available = audio->getNumSamples();
    const juce::int64 play = length > 0 ? length : available - offset;
    if (offset < 0 || offset >= available || play < 1 || offset + play > available)
    {
        error = "The file is " + juce::String (available) + " samples long: a clip from sample " + juce::String (offset) + " for "
                + juce::String (play) + " samples does not fit in it.";
        return -1;
    }
    Clip clip;
    clip.name = file.getFileNameWithoutExtension();
    clip.file = file;
    clip.audio = audio;
    clip.start = juce::jmax ((juce::int64) 0, startSample);
    clip.offset = offset;
    clip.length = play;
    clip.layer = nextLayerLocked (track); // a new take goes on top of the track
    auto& clips = tracks[(size_t) track]->clips;
    clips.push_back (std::move (clip));
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    return (int) clips.size() - 1;
}

std::shared_ptr<const juce::AudioBuffer<float>> Session::loadPooled (const juce::File& file, juce::String& error)
{
    double rate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        rate = sampleRate;
    }
    auto audio = pooledAudio (file, rate, error);
    if (audio != nullptr)
    {
        const juce::ScopedLock sl (lock);
        if (sampleRate <= 0.0)
        {
            setSampleRateLocked (rate);
            prepareLocked (false); // every track's plugins at the new rate, and the latency compensation (addClip never prepares)
            publishPlaybackSnapshotLocked();
        }
    }
    return audio;
}

bool Session::removeTrack (int index, juce::String& error)
{
    std::unique_ptr<Track> gone;   // before the lock, so it is destroyed after it
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) tracks.size())) { error = "No track " + juce::String (index); return false; }
    if (tracks[(size_t) index]->instrument != nullptr && tracks[(size_t) index]->instrument->instance != nullptr)
        tracks[(size_t) index]->instrument->instance->setPlayHead (nullptr);
    for (auto& s : tracks[(size_t) index]->chain)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    gone = std::move (tracks[(size_t) index]);
    tracks.erase (tracks.begin() + index);
    removeTrackFromScenesLocked (index);
    refreshMonitoringLocked();
    for (auto& t : tracks)
    {
        if (t->outputTrack == index) t->outputTrack = -1;
        else if (t->outputTrack > index) --t->outputTrack;
        t->sends.erase (std::remove_if (t->sends.begin(), t->sends.end(),
                                        [index] (const AuxSend& snd) { return snd.targetTrack == index; }),
                        t->sends.end());
        for (auto& snd : t->sends)
            if (snd.targetTrack > index) --snd.targetTrack;
        for (auto& slot : t->chain)
        {
            if (slot->sidechainTrack == index) slot->sidechainTrack = -1;
            else if (slot->sidechainTrack > index) --slot->sidechainTrack;
        }
    }
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    return true;
}

void Session::removeTrackFromScenesLocked (int index)
{
    for (auto& shared : scenes)
    {
        auto scene = std::make_shared<Scene> (*shared);
        if (index < (int) scene->strips.size())
            scene->strips.erase (scene->strips.begin() + index);
        scene->trimStrips();
        for (auto& strip : scene->strips)
        {
            strip.sends.erase (std::remove_if (strip.sends.begin(), strip.sends.end(),
                                               [index] (const AuxSend& snd) { return snd.targetTrack == index; }),
                               strip.sends.end());
            for (auto& snd : strip.sends)
                if (snd.targetTrack > index) --snd.targetTrack;
        }
        shared = std::move (scene);
    }
}

int Session::movedIndex (int index, int from, int to)
{
    if (index == from) return to;
    if (from < to && index > from && index <= to) return index - 1;
    if (to < from && index >= to && index < from) return index + 1;
    return index;
}

bool Session::moveTrack (int from, int to, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    const int n = (int) tracks.size();
    for (int index : { from, to })
        if (! juce::isPositiveAndBelow (index, n)) { error = "No track " + juce::String (index); return false; }
    if (from == to)
        return true;
    const auto order = mixOrderLocked();
    for (int place = 0; place < n; ++place)
        tracks[(size_t) order[(size_t) place]]->mixOrder = place;
    if (from < to) std::rotate (tracks.begin() + from, tracks.begin() + from + 1, tracks.begin() + to + 1);
    else std::rotate (tracks.begin() + to, tracks.begin() + from, tracks.begin() + from + 1);
    bool asListed = true;
    for (int i = 0; i < n; ++i)
        asListed = asListed && tracks[(size_t) i]->mixOrder == i;
    for (auto& t : tracks)
    {
        if (asListed) t->mixOrder = Track::kNoMixOrder;   // moved back: the project is as it was
        t->outputTrack = movedIndex (t->outputTrack, from, to);
        for (auto& snd : t->sends)
            snd.targetTrack = movedIndex (snd.targetTrack, from, to);
        for (auto& slot : t->chain)
            slot->sidechainTrack = movedIndex (slot->sidechainTrack, from, to);
    }
    moveTrackInScenesLocked (from, to);
    ++trackOrder;
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    return true;
}

void Session::moveTrackInScenesLocked (int from, int to)
{
    for (auto& shared : scenes)
    {
        auto scene = std::make_shared<Scene> (*shared);
        auto& strips = scene->strips;
        SceneStrip none;
        none.recorded = false;
        while ((int) strips.size() <= juce::jmax (from, to))
            strips.push_back (none);
        auto moved = std::move (strips[(size_t) from]);
        strips.erase (strips.begin() + from);
        strips.insert (strips.begin() + to, std::move (moved));
        scene->trimStrips();
        for (auto& strip : strips)
            for (auto& snd : strip.sends)
                snd.targetTrack = movedIndex (snd.targetTrack, from, to);
        shared = std::move (scene);
    }
}

int Session::duplicateTrack (int index, const juce::XmlElement& project, const juce::String& trackName, juce::String& error, juce::StringArray* problems)
{
    double rate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) tracks.size())) { error = "No track " + juce::String (index); return -1; }
        rate = sampleRate;
    }
    const juce::XmlElement* saved = nullptr;
    int place = 0;
    for (auto* e : project.getChildWithTagNameIterator ("Track"))
        if (place++ == index) saved = e;
    if (saved == nullptr) { error = "Track " + juce::String (index) + " could not be read."; return -1; }

    juce::XmlElement alone ("OlympusProject");
    auto* e = new juce::XmlElement (*saved);
    alone.addChildElement (e);
    for (const char* tag : { "Clip", "MidiClip", "Playlist", "Send" })
        e->deleteAllChildElementsWithTagName (tag);
    for (const char* attribute : { "group", "outputTrack", "mixOrder", "frozen", "armed" })
        e->removeAttribute (attribute);
    for (auto* slot : e->getChildWithTagNameIterator ("Slot"))
        slot->removeAttribute ("sidechainTrack");
    auto parsed = parseXml (alone, {}, rate);
    if (parsed.tracks.size() != 1) { error = "Track " + juce::String (index) + " could not be read."; return -1; }
    auto copy = std::move (parsed.tracks.front());

    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) tracks.size()) || tracks[(size_t) index]->chain.size() != copy->chain.size())
    {
        error = "Track " + juce::String (index) + " changed while it was copied.";
        return -1;
    }
    const auto& source = *tracks[(size_t) index];
    copy->name = trackName.trim().isNotEmpty() ? trackName.trim() : freeCopyNameLocked (source.name);
    copy->group = source.group;
    copy->outputTrack = source.outputTrack;
    copy->sends = source.sends;
    for (size_t i = 0; i < source.chain.size(); ++i)
        copy->chain[i]->sidechainTrack = source.chain[i]->sidechainTrack;
    copy->clips = source.clips;
    copy->midiClips = source.midiClips;
    copy->playlists = source.playlists;
    copy->activePlaylist = source.activePlaylist;
    copy->frozen = source.frozen;
    copy->frozenFile = source.frozenFile;
    copy->frozenAudio = source.frozenAudio;
    std::map<int, int> takeGroups;   // the copy's takes are takes of their own
    int nextGroup = nextTakeGroupLocked();
    for (auto* list : copy->clipLists())
        for (auto& c : *list)
            if (c.takeGroup >= 0)
            {
                const auto [it, isNew] = takeGroups.try_emplace (c.takeGroup, nextGroup);
                if (isNew) ++nextGroup;
                c.takeGroup = it->second;
            }
    for (auto* list : copy->midiClipLists())
        for (auto& mc : *list)
            mc.identity = {};
    makeTrackLocked (*copy);
    tracks.push_back (std::move (copy));
    const int last = (int) tracks.size() - 1;
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    moveTrack (last, index + 1, error);   // renumbers the routing and the scenes, and the other tracks keep their places in the sums
    if (problems != nullptr)
        problems->addArray (parsed.problems);
    return index + 1;
}

juce::String Session::freeCopyNameLocked (const juce::String& original) const
{
    const auto base = original + " copy";
    const auto taken = [this] (const juce::String& candidate)
    {
        return std::any_of (tracks.begin(), tracks.end(), [&] (const auto& t) { return t->name.equalsIgnoreCase (candidate); });
    };
    if (! taken (base)) return base;
    for (int n = 2; ; ++n)
        if (const auto candidate = base + " " + juce::String (n); ! taken (candidate)) return candidate;
}

std::vector<int> Session::mixOrderLocked() const
{
    std::vector<int> order (tracks.size());
    std::iota (order.begin(), order.end(), 0);
    std::stable_sort (order.begin(), order.end(), [this] (int a, int b) { return tracks[(size_t) a]->mixOrder < tracks[(size_t) b]->mixOrder; });
    return order;
}

std::vector<bool> Session::keySourcesLocked (int track) const
{
    const int n = (int) tracks.size();
    std::vector<bool> plays ((size_t) n, false);
    std::vector<int> open { track };
    while (! open.empty())
    {
        const int at = open.back();
        open.pop_back();
        const auto add = [&] (int source)
        {
            if (! juce::isPositiveAndBelow (source, n) || source == track || plays[(size_t) source]) return;
            plays[(size_t) source] = true;
            open.push_back (source);
        };
        const auto& t = *tracks[(size_t) at];
        if (t.frozen) continue;   // its audio is on disk
        for (const auto& s : t.chain)
            if (s->keyed()) add (s->sidechainTrack);
        if (! t.isBus()) continue;
        for (int i = 0; i < n; ++i)   // a bus is made of what is routed to it
        {
            if (tracks[(size_t) i]->outputTrack == at) add (i);
            for (const auto& snd : tracks[(size_t) i]->sends)
                if (snd.targetTrack == at) add (i);
        }
    }
    return plays;
}

bool Session::freezeTrack (int track, const juce::File& targetWav, juce::String& error)
{
    if (recording.load())
    {
        error = "Stop recording before freezing a track.";
        return false;
    }
    if (renderBusy.load())
    {
        error = "A render is running: wait for it or cancel it first.";
        return false;
    }
    if (targetWav == juce::File())
    {
        error = "No target file given for frozen audio.";
        return false;
    }
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
        {
            error = "No track " + juce::String (track);
            return false;
        }
        auto& t = *tracks[(size_t) track];
        if (t.isBus())
        {
            error = "Cannot freeze a bus track.";
            return false;
        }
        if (t.frozen)
        {
            error = "Track '" + t.name + "' is already frozen.";
            return false;
        }
        if (t.hasPostFader())
        {
            error = "Track '" + t.name + "' has a post-fader plugin: freeze bakes the chain before the fader. Set it to pre-fader (set_plugin_point) or remove it first.";
            return false;
        }
        if (sampleRate <= 0.0)
        {
            error = "Nothing to freeze: no audio has been added.";
            return false;
        }
        const juce::int64 baseLength = t.length();
        if (baseLength <= 0)
        {
            error = "Track '" + t.name + "' has nothing to freeze.";
            return false;
        }
        const juce::int64 maxTail = (juce::int64) std::llround (1.0 * sampleRate);
        const juce::int64 renderLen = baseLength + maxTail;
        if (renderLen > (juce::int64) (limits::kRenderHours * 3600.0 * sampleRate)
            || renderLen > (juce::int64) std::numeric_limits<int>::max() - kBlockSize)
        {
            error = "Track '" + t.name + "' is too long to freeze.";
            return false;
        }
        if (! targetWav.getParentDirectory().createDirectory().wasOk())
        {
            error = "Cannot make the folder " + targetWav.getParentDirectory().getFullPathName();
            return false;
        }

        const OfflineScope offlineScope (*this);
        updateLatenciesLocked();   // the scope does it only when it is the outermost one
        const int chainLat = t.latency() + t.keyWaitPre;   // read here: a latency may have changed since the last update, or in render mode
        struct HeadStop
        {
            Session& session;
            ~HeadStop() { session.publishHead (0, false); }
        } headStop { *this };
        // What the track's keys are made of plays beside it, block by block, as in the mix: a muted source gives no key. A solo is a way to
        // listen, not a part of the mix, so it is left out: a track that is soloed while it is frozen keeps its ducking.
        const auto plays = keySourcesLocked (track);
        std::vector<int> order, inLat, outLat;
        computeRoutingLocked (order, inLat, outLat);
        std::vector<bool> audible, preOnly;
        {
            std::vector<bool> solos;
            for (auto& o : tracks) { solos.push_back (o->solo); o->solo = false; }
            computeAudibility (tracks, order, audible, preOnly);
            for (size_t i = 0; i < tracks.size(); ++i) tracks[i]->solo = solos[i];
        }
        std::vector<std::vector<OfflineRoute>> routes (tracks.size());
        for (int i = 0; i < (int) tracks.size(); ++i)
        {
            clearDelayLines (*tracks[(size_t) i]);
            tracks[(size_t) i]->postScratch.clear();   // a source that does not play leaves silence, not its last block
            if (plays[(size_t) i] && (audible[(size_t) i] || preOnly[(size_t) i]))
                routes[(size_t) i] = offlineRoutesLocked (i, inLat, outLat, preOnly[(size_t) i]);
        }

        juce::AudioBuffer<float> rendered (2, (int) renderLen);
        rendered.clear();
        const juce::int64 totalInput = renderLen + (juce::int64) chainLat;
        juce::int64 lastNonSilent = baseLength - 1;
        constexpr float kSilenceThreshold = 1.0e-6f;

        for (juce::int64 start = 0; start < totalInput; start += kBlockSize)
        {
            const int n = (int) juce::jmin ((juce::int64) kBlockSize, totalInput - start);
            publishHead (start, true);
            for (auto& o : tracks)
                if (o->isBus()) o->busInput.clear (0, n);
            for (int i : order)
                if (plays[(size_t) i] && (audible[(size_t) i] || preOnly[(size_t) i]))
                {
                    renderTrackLocked (i, start, n, outLat[(size_t) i], preOnly[(size_t) i]);
                    runRoutesLocked (*tracks[(size_t) i], routes[(size_t) i], n);
                }
            runChain (t, start, n);

            const juce::int64 first = juce::jmax ((juce::int64) 0, (juce::int64) chainLat - start);
            const juce::int64 last = juce::jmin ((juce::int64) n, renderLen + (juce::int64) chainLat - start);
            if (last <= first)
                continue;
            const int count = (int) (last - first);
            const int dstStart = (int) (start + first - (juce::int64) chainLat);
            for (int ch = 0; ch < 2; ++ch)
            {
                const int srcCh = juce::jmin (ch, t.scratch.getNumChannels() - 1);
                const float* src = t.scratch.getReadPointer (srcCh, (int) first);
                float* dst = rendered.getWritePointer (ch, dstStart);
                for (int i = 0; i < count; ++i)
                {
                    const float v = std::isfinite (src[i]) ? src[i] : 0.0f;
                    dst[i] = v;
                    if (std::abs (v) > kSilenceThreshold)
                        lastNonSilent = juce::jmax (lastNonSilent, (juce::int64) (dstStart + i));
                }
            }
        }

        const int finalLen = (int) juce::jlimit (baseLength, renderLen, lastNonSilent + 1);
        auto writer = makeWriter (targetWav, 32, error);
        if (writer == nullptr)
        {
            targetWav.deleteFile();
            return false;
        }
        if (! writer->writeFromAudioSampleBuffer (rendered, 0, finalLen))
        {
            writer.reset();
            targetWav.deleteFile();
            error = "Writing " + targetWav.getFileName() + " failed.";
            return false;
        }
        writer.reset();
        pool.erase (targetWav.getFullPathName());
    }

    auto pooled = loadPooled (targetWav, error);
    if (pooled == nullptr)
    {
        targetWav.deleteFile();
        return false;
    }

    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
    {
        error = "No track " + juce::String (track);
        return false;
    }
    auto& t = *tracks[(size_t) track];
    if (t.frozen)
    {
        error = "Track '" + t.name + "' is already frozen.";
        return false;
    }
    t.frozen = true;
    t.frozenFile = targetWav;
    t.frozenAudio = std::move (pooled);
    updateLatenciesLocked();
    clearDelayRingsLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    return true;
}

bool Session::unfreezeTrack (int track, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
    {
        error = "No track " + juce::String (track);
        return false;
    }
    auto& t = *tracks[(size_t) track];
    if (! t.frozen)
        return true;
    // blocks that played after the freeze's render, while its file was read back, are still in the plugins
    const auto empty = [] (Slot& s)
    {
        if (s.instance != nullptr) s.instance->reset();
        s.dryDelay.clear();
    };
    if (t.instrument != nullptr) empty (*t.instrument);
    for (auto& s : t.chain) empty (*s);
    t.frozen = false;
    t.frozenAudio.reset();
    t.frozenFile = juce::File();
    updateLatenciesLocked();   // the lines cross over to their new delays: emptied, every track would drop out (unfreezeFadeChecks)
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    return true;
}

int Session::findTrack (const juce::var& which, juce::String& error) const
{
    int i = -1;
    if (which.isString())
    {
        const auto s = which.toString().trim();
        if (s.isEmpty())
        {
            error = "Give 'track' (a track number from 0, or a track name).";
            return -1;
        }
        if (! s.containsOnly ("0123456789"))
        {
            for (int t = 0; t < (int) tracks.size(); ++t)
                if (tracks[(size_t) t]->name.equalsIgnoreCase (s)) return t;
            error = "No track called '" + which.toString() + "'";
            return -1;
        }
        juce::int64 parsed = 0;
        for (int k = 0; k < s.length(); ++k)
        {
            const int d = (int) (s[k] - '0');
            if (parsed > (std::numeric_limits<int>::max() - d) / 10)
            {
                error = "No track " + s + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
                return -1;
            }
            parsed = parsed * 10 + d;
        }
        i = (int) parsed;
    }
    else if (which.isInt())
    {
        i = (int) which;
    }
    else if (which.isInt64())
    {
        const juce::int64 n = (juce::int64) which;
        if (n < 0 || n > (juce::int64) std::numeric_limits<int>::max())
        {
            error = "No track " + which.toString() + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
            return -1;
        }
        i = (int) n;
    }
    else if (which.isDouble())
    {
        const double d = (double) which;
        if (! std::isfinite (d) || std::trunc (d) != d)
        {
            error = "Track must be a whole number (from 0) or a track name.";
            return -1;
        }
        if (d < 0.0 || d > (double) std::numeric_limits<int>::max())
        {
            error = "No track " + which.toString() + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
            return -1;
        }
        i = (int) d;
    }
    else
    {
        error = "Track must be a track number (from 0) or a track name.";
        return -1;
    }
    if (juce::isPositiveAndBelow (i, (int) tracks.size())) return i;
    error = "No track " + juce::String (i) + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
    return -1;
}
} // namespace olympus
