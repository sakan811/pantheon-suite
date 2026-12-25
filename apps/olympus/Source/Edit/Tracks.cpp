// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: tracks and chains (structural undo).

#include "../Edit.h"

namespace olympus
{
int Editor::addEmptyTrack (juce::String trackName)
{
    auto before = captureStructuralXml();
    const int idx = session.addEmptyTrack (std::move (trackName));
    if (idx >= 0)
        recordStructural (std::move (before), "Add track");
    return idx;
}

int Editor::addMidiTrack (juce::String trackName)
{
    auto before = captureStructuralXml();
    const int idx = session.addMidiTrack (std::move (trackName));
    if (idx >= 0)
        recordStructural (std::move (before), "Add MIDI track");
    return idx;
}

int Editor::addBusTrack (const juce::String& busName, juce::String& error)
{
    auto before = captureStructuralXml();
    const int idx = session.addBusTrack (busName, error);
    if (idx >= 0)
        recordStructural (std::move (before), "Add bus track");
    return idx;
}

bool Editor::setTrackOutput (int track, int targetBus, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (isTrack (track) && session.tracks[(size_t) track]->outputTrack == targetBus)
            return true;
    }
    auto before = captureStructuralXml();
    if (! session.setTrackOutput (track, targetBus, error))
        return false;
    recordStructural (std::move (before), "Set track output");
    return true;
}

bool Editor::setTrackSend (int track, int targetBus, float levelDb, bool preFader, bool mute, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.setTrackSend (track, targetBus, levelDb, preFader, mute, error))
        return false;
    recordStructural (std::move (before), "Set track send");
    return true;
}

bool Editor::removeTrackSend (int track, int sendIndex, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.removeTrackSend (track, sendIndex, error))
        return false;
    recordStructural (std::move (before), "Remove track send");
    return true;
}

bool Editor::setTrackSends (int track, const std::vector<AuxSend>& newSends, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.setTrackSends (track, newSends, error))
        return false;
    recordStructural (std::move (before), "Set track sends");
    return true;
}

bool Editor::setSlotSidechain (int track, int slot, int sourceTrack, juce::String& error)
{
    {
        // a route already set is a no-op only when the slot may still hold it: a refused one goes on to Session and its reason
        const juce::ScopedLock sl (session.lock);
        if (session.checkSidechainRoute (track, slot, sourceTrack, error))
        {
            if (auto* s = session.slotAt (track, slot, error))
            {
                if (s->sidechainTrack == sourceTrack)
                    return true;
            }
        }
    }
    auto before = captureStructuralXml();
    if (! session.setSlotSidechain (track, slot, sourceTrack, error))
        return false;
    recordStructural (std::move (before), "Set slot sidechain");
    return true;
}

bool Editor::addTrack (const juce::File& file, juce::String trackName, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.addTrack (file, std::move (trackName), error))
        return false;
    recordStructural (std::move (before), "Add track");
    return true;
}

bool Editor::removeTrack (int index, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.removeTrack (index, error))
        return false;
    recordStructural (std::move (before), "Remove track");
    return true;
}

bool Editor::moveTrack (int from, int to, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        for (int index : { from, to })
            if (! isTrack (index)) { error = "No track " + juce::String (index); return false; }
        if (from == to)
            return true;
    }
    auto before = captureStructuralXml();
    if (! session.moveTrack (from, to, error))
        return false;
    clearClipboard();
    ++trackMoves;
    recordStructural (std::move (before), "Move track", true);
    return true;
}

int Editor::duplicateTrack (int index, const juce::String& trackName, juce::String& error, juce::StringArray* problems)
{
    auto before = captureStructuralXml();
    const int copy = session.duplicateTrack (index, *before, trackName, error, problems);
    if (copy < 0)
        return -1;
    clearClipboard();
    ++trackMoves;
    recordStructural (std::move (before), "Duplicate track", true);
    return copy;
}

bool Editor::freezeTrack (int track, const juce::File& targetWav, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.freezeTrack (track, targetWav, error))
        return false;
    recordStructural (std::move (before), "Freeze track");
    return true;
}

bool Editor::unfreezeTrack (int track, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        if (! session.tracks[(size_t) track]->frozen)
            return true;
    }
    auto before = captureStructuralXml();
    if (! session.unfreezeTrack (track, error))
        return false;
    recordStructural (std::move (before), "Unfreeze track");
    return true;
}

bool Editor::addPlugin (int track, const juce::String& query, int position, juce::String& error, bool postFader, int sidechainTrack)
{
    auto before = captureStructuralXml();
    if (! session.addPlugin (track, query, position, error, postFader, sidechainTrack))
        return false;
    recordStructural (std::move (before), "Add plugin");
    return true;
}

bool Editor::removePlugin (int track, int slot, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.removePlugin (track, slot, error))
        return false;
    recordStructural (std::move (before), "Remove plugin");
    return true;
}

bool Editor::movePlugin (int track, int from, int to, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const int n = (int) session.tracks[(size_t) track]->chain.size();
        if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n))
        {
            error = "No such place in the chain";
            return false;
        }
        if (from == to)
            return true;
    }
    auto before = captureStructuralXml();
    if (! session.movePlugin (track, from, to, error))
        return false;
    recordStructural (std::move (before), "Move plugin");
    return true;
}

bool Editor::bypassPlugin (int track, int slot, bool bypass, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        auto* s = session.slotAt (track, slot, error);
        if (s == nullptr) return false;
        if (s->bypass == bypass) return true;
    }
    auto before = captureStructuralXml();
    if (! session.setBypass (track, slot, bypass, error))
        return false;
    recordStructural (std::move (before), bypass ? "Bypass plugin" : "Enable plugin");
    return true;
}

bool Editor::setPluginPoint (int track, int slot, bool postFader, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        auto* s = session.slotAt (track, slot, error);
        if (s == nullptr) return false;
        if (s->postFader == postFader) return true;
    }
    auto before = captureStructuralXml();
    if (! session.setPluginPoint (track, slot, postFader, error))
        return false;
    recordStructural (std::move (before), postFader ? "Plugin post-fader" : "Plugin pre-fader");
    return true;
}

bool Editor::setPluginWet (int track, int slot, float wet, juce::String& error)
{
    if (! std::isfinite (wet)) { error = "Wet must be a finite number (0..1)."; return false; }
    if (track == -1)
        return session.setPluginWet (track, slot, wet, error);
    {
        const juce::ScopedLock sl (session.lock);
        const auto* s = track == -2 ? session.masterSlot (slot, error) : session.slotAt (track, slot, error);
        if (s == nullptr) return false;
        if (same (s->wet, juce::jlimit (0.0f, 1.0f, wet))) return true;
    }
    auto before = captureStructuralXml();
    if (! session.setPluginWet (track, slot, wet, error))
        return false;
    recordStructural (std::move (before), "Plugin wet/dry");
    return true;
}

bool Editor::setTrackInstrument (int track, const juce::String& pluginName, juce::String& error, int* lanesRemoved)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto& trk = *session.tracks[(size_t) track];
        if (trk.isBus()) { error = "Cannot set an instrument on a bus track."; return false; }
        if (trk.frozen) { error = "Track '" + trk.name + "' is frozen: unfreeze track to edit plugins."; return false; }
    }
    auto before = captureStructuralXml();
    if (! session.setTrackInstrument (track, pluginName, error, [this] { if (onBeforeStructureChange) onBeforeStructureChange(); }, lanesRemoved))
        return false;
    recordStructural (std::move (before), "Set instrument");
    return true;
}

bool Editor::removeTrackInstrument (int track, juce::String& error, int* lanesRemoved)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto& trk = *session.tracks[(size_t) track];
        if (trk.frozen) { error = "Track '" + trk.name + "' is frozen: unfreeze track to edit plugins."; return false; }
        if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
    }
    auto before = captureStructuralXml();
    if (onBeforeStructureChange) onBeforeStructureChange();
    if (! session.removeTrackInstrument (track, error, lanesRemoved))
        return false;
    recordStructural (std::move (before), "Remove instrument");
    return true;
}

bool Editor::bypassTrackInstrument (int track, bool bypass, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto& trk = *session.tracks[(size_t) track];
        if (trk.frozen) { error = "Track '" + trk.name + "' is frozen: unfreeze track to edit plugins."; return false; }
        if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
        if (trk.instrument->bypass == bypass) return true;
    }
    auto before = captureStructuralXml();
    if (! session.bypassTrackInstrument (track, bypass, error))
        return false;
    recordStructural (std::move (before), "Bypass instrument");
    return true;
}

bool Editor::setChain (int track, const juce::StringArray& plugins, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.setChain (track, plugins, error))
        return false;
    recordStructural (std::move (before), "Set chain");
    return true;
}

bool Editor::copyChain (int from, const std::vector<int>& to, juce::String& error, juce::StringArray* dropped)
{
    auto before = captureStructuralXml();
    if (! session.copyChain (from, to, error, dropped))
        return false;
    recordStructural (std::move (before), "Copy chain");
    return true;
}

bool Editor::addMasterPlugin (const juce::String& query, int position, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.addMasterPlugin (query, position, error))
        return false;
    recordStructural (std::move (before), "Add master plugin");
    return true;
}

bool Editor::removeMasterPlugin (int index, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.removeMasterPlugin (index, error))
        return false;
    recordStructural (std::move (before), "Remove master plugin");
    return true;
}

bool Editor::moveMasterPlugin (int from, int to, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        const int n = (int) session.masterChain.size();
        if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n))
        {
            error = "No master plugin " + juce::String (juce::isPositiveAndBelow (from, n) ? to : from);
            return false;
        }
        if (from == to)
            return true;
    }
    auto before = captureStructuralXml();
    if (! session.moveMasterPlugin (from, to, error))
        return false;
    recordStructural (std::move (before), "Move master plugin");
    return true;
}

bool Editor::bypassMasterPlugin (int index, bool bypass, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (! juce::isPositiveAndBelow (index, (int) session.masterChain.size()))
        {
            error = "No master plugin " + juce::String (index);
            return false;
        }
        if (session.masterChain[(size_t) index]->bypass == bypass)
            return true;
    }
    auto before = captureStructuralXml();
    if (! session.bypassMasterPlugin (index, bypass, error))
        return false;
    recordStructural (std::move (before), bypass ? "Bypass master plugin" : "Enable master plugin");
    return true;
}

bool Editor::setMasterChain (const juce::StringArray& plugins, juce::String& error)
{
    auto before = captureStructuralXml();
    if (! session.setMasterChain (plugins, error))
        return false;
    recordStructural (std::move (before), "Set master chain");
    return true;
}
} // namespace olympus
