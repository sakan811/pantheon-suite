// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: gestures, undo steps and the lookups every edit uses.

#include "../Edit.h"

namespace olympus
{
void Editor::pushStructuralForTest (std::shared_ptr<juce::XmlElement> before, std::shared_ptr<juce::XmlElement> after, const juce::String& label)
{
    Step step;
    step.label = label;
    step.structural = true;
    step.beforeXml = std::move (before);
    step.afterXml = std::move (after);
    push (std::move (step));
}

void Editor::clearUndo()
{
    const juce::ScopedLock sl (session.lock);
    undoSteps.clear();
    redoSteps.clear();
    if (gestureDepth > 0)
    {
        gestureInvalid = true;
        gestureChanged = false;
    }
}

void Editor::collectHistoryFiles (std::set<juce::String>& paths) const
{
    const auto fromClips = [&] (const std::vector<Clip>& clips)
    {
        for (const auto& c : clips)
            for (const auto& f : { c.file, c.fxOriginal }) paths.insert (f.getFullPathName());
    };
    for (const auto& cc : clipboardClips)
        if (! cc.isMidi)
            for (const auto& f : { cc.audio.file, cc.audio.fxOriginal }) paths.insert (f.getFullPathName());
    for (const auto* steps : { &undoSteps, &redoSteps })
        for (const auto& step : *steps)
        {
            for (const auto& xml : { step.beforeXml, step.afterXml })
                if (xml != nullptr) snapshots::collectAudioPaths (*xml, {}, paths);
            for (const auto& clips : step.state.clips) fromClips (clips);
            for (const auto& lists : step.state.playlists)
                for (const auto& p : lists) fromClips (p.clips);
        }
}

size_t Editor::xmlBytes (const juce::XmlElement* e)
{
    if (e == nullptr)
        return 0;
    size_t n = 64;
    for (int i = 0; i < e->getNumAttributes(); ++i)
        n += (size_t) e->getAttributeValue (i).length() + 16;
    for (auto* c : e->getChildIterator())
        n += xmlBytes (c);
    return n;
}

bool Editor::relinkClipOrMatching (int track, int clip, const juce::File& oldFile, const juce::File& newFile, int& relinkedCount, juce::String& error)
{
    relinkedCount = 0;
    if (! newFile.existsAsFile())
    {
        error = newFile.getFileName() + " could not be found.";
        return false;
    }
    const juce::ScopedLock sl (session.lock);
    Clip* target = nullptr;
    if (track >= 0)
    {
        target = clipAt (track, clip, error);
        if (target == nullptr)
            return false;
    }
    if (target == nullptr)
    {
        bool hasMatch = false;
        if (oldFile != juce::File())
        {
            for (const auto& t : session.tracks) // every playlist: a missing file on one that does not play is relinked too
                for (const auto* clipList : t->clipLists())
                    for (const auto& c : *clipList)
                        if (c.audio == nullptr && c.file == oldFile)
                            hasMatch = true;
        }
        if (! hasMatch)
        {
            error = "No matching missing audio clip was found.";
            return false;
        }
    }
    auto before = captureIfNeeded (kNoMidi);
    auto buf = session.loadPooledLocked (newFile, error);
    if (buf == nullptr)
        return false;
    auto applyRelink = [&] (Clip& c)
    {
        session.relinkClipLocked (c, newFile, buf);
        ++relinkedCount;
    };
    if (oldFile != juce::File())
    {
        for (auto& t : session.tracks)
            for (auto* clipList : t->clipLists())
                for (auto& c : *clipList)
                    if (c.audio == nullptr && c.file == oldFile)
                        applyRelink (c);
    }
    if (relinkedCount == 0 && target != nullptr)
        applyRelink (*target);
    if (relinkedCount == 0)
    {
        error = "No matching missing audio clip was found.";
        return false;
    }
    session.finishRelinkLocked();
    record (before, "Locate audio");
    return true;
}

std::optional<EditState> Editor::captureIfNeeded (int midi)
{
    soundingScope = midi;
    soundingBefore = midi == kNoMidi ? std::vector<Session::Sounding>() : session.soundingLocked (midi);
    if (gestureDepth > 0)
        return std::nullopt;
    return session.captureEdit();
}

void Editor::record (std::optional<EditState>& before, const juce::String& label)
{
    session.dirty = true;
    session.releaseStoppedLocked (soundingBefore, soundingScope); // whatever the edit was, a note it took away while it sounded ends
    soundingBefore.clear();
    session.publishPlaybackSnapshotLocked();
    session.bumpRevision();
    if (gestureDepth > 0)
    {
        if (! gestureInvalid)
            gestureChanged = true;
        return;
    }
    if (before)
        push ({ std::move (*before), (int) session.tracks.size(), label, false, {}, {} });
}

bool Editor::sameProject (const juce::XmlElement& a, const juce::XmlElement& b)
{
    if (a.isEquivalentTo (&b, true)) return true;
    juce::XmlElement x (a), y (b);
    for (auto* root : { &x, &y })
        for (auto* track : root->getChildIterator())
        {
            for (auto* clip : track->getChildWithTagNameIterator ("MidiClip")) clip->removeAttribute ("identity");
            for (auto* list : track->getChildWithTagNameIterator ("Playlist"))
                for (auto* clip : list->getChildWithTagNameIterator ("MidiClip")) clip->removeAttribute ("identity");
        }
    return x.isEquivalentTo (&y, true);
}

std::shared_ptr<juce::XmlElement> Editor::captureStructuralXml (bool forUndo) const
{
    const Session::StatePrefetch states (session); // plugin states are read before the lock, not under it
    const juce::ScopedLock sl (session.lock);
    auto xml = session.toXml (session.projectFile, forUndo);
    // the folder the relative audio paths were written against: after a Save As elsewhere, an undo must still find these files there
    if (xml != nullptr && session.projectFile != juce::File())
        xml->setAttribute ("undoBase", session.projectFile.getParentDirectory().getFullPathName());
    return xml;
}

void Editor::recordStructural (std::shared_ptr<juce::XmlElement> before, const juce::String& label, bool reorders)
{
    auto after = captureStructuralXml();
    const juce::ScopedLock sl (session.lock);
    if (gestureDepth > 0)
    {
        gestureInvalid = true;
        return;
    }
    Step step;
    step.label = label;
    step.structural = true;
    step.reorders = reorders;
    step.beforeXml = std::move (before);
    step.afterXml = std::move (after);
    push (std::move (step));
}

bool Editor::applyStep (std::vector<Step>& from, std::vector<Step>& to, bool undoing)
{
    Step step;
    {
        const juce::ScopedLock sl (session.lock);
        if (gestureDepth > 0 || from.empty()) return false;
        if (! from.back().structural)
        {
            if (from.back().tracks != (int) session.tracks.size()) { clearUndo(); return false; }
            step = std::move (from.back());
            from.pop_back();
            to.push_back ({ session.captureEdit(), step.tracks, step.label, false, {}, {} });
            trimSteps (to);
            session.restoreEdit (step.state);
            return true;
        }
        step = std::move (from.back());
        from.pop_back();
    }
    if (onBeforeStructureChange)
        onBeforeStructureChange();
    auto currentXml = captureStructuralXml();
    const auto& targetXml = undoing ? step.beforeXml : step.afterXml;
    if (targetXml == nullptr || ! session.restoreEditXml (*targetXml))
    {
        // nothing changed: the step goes back, so a refused restore does not erase the history
        const juce::ScopedLock sl (session.lock);
        from.push_back (std::move (step));
        return false;
    }
    Step opposite;
    opposite.label = step.label;
    opposite.structural = true;
    opposite.reorders = step.reorders;
    if (step.reorders)
        clearClipboard();
    opposite.beforeXml = undoing ? std::move (step.beforeXml) : std::move (currentXml);
    opposite.afterXml = undoing ? std::move (currentXml) : std::move (step.afterXml);
    const juce::ScopedLock sl (session.lock);
    to.push_back (std::move (opposite));
    trimSteps (to);
    return true;
}

void Editor::push (Step step)
{
    undoSteps.push_back (std::move (step));
    trimSteps (undoSteps);
    redoSteps.clear();
}

void Editor::trimSteps (std::vector<Step>& steps)
{
    if (steps.size() > kMaxSteps)
        steps.erase (steps.begin(), steps.begin() + (std::ptrdiff_t) (steps.size() - kMaxSteps));
    size_t total = 0;
    for (auto& st : steps)
    {
        if (st.structural && st.bytes == 0)
            st.bytes = xmlBytes (st.beforeXml.get()) + xmlBytes (st.afterXml.get());
        total += st.bytes;
    }
    size_t drop = 0;
    while (total > kMaxUndoBytes && drop + 1 < steps.size())
        total -= steps[drop++].bytes;
    if (drop > 0)
        steps.erase (steps.begin(), steps.begin() + (std::ptrdiff_t) drop);
}

std::vector<ClipRef> Editor::toClipRefs (const std::vector<std::pair<int, int>>& audioClips,
                                        const std::vector<std::pair<int, int>>& midiClips)
{
    std::vector<ClipRef> refs;
    refs.reserve (audioClips.size() + midiClips.size());
    for (const auto& p : audioClips) refs.push_back ({ p.first, p.second, false });
    for (const auto& p : midiClips)  refs.push_back ({ p.first, p.second, true });
    return refs;
}

bool Editor::resolveUniqueClipsLocked (const std::vector<ClipRef>& refs, std::vector<ClipRef>& uniqueOut, juce::String& error)
{
    uniqueOut.clear();
    for (const auto& r : refs)
    {
        if (r.isMidi)
        {
            if (midiClipAt (r.track, r.clip, error) == nullptr)
                return false;
        }
        else
        {
            if (clipAt (r.track, r.clip, error) == nullptr)
                return false;
        }
        if (std::find (uniqueOut.begin(), uniqueOut.end(), r) == uniqueOut.end())
            uniqueOut.push_back (r);
    }
    if (uniqueOut.empty())
    {
        error = "No clips selected.";
        return false;
    }
    return true;
}

void Editor::storeClipboardClipsLocked (const std::vector<ClipRef>& uniqueRefs)
{
    int minTrack = std::numeric_limits<int>::max();
    for (const auto& r : uniqueRefs)
        minTrack = juce::jmin (minTrack, r.track);
    std::vector<ClipboardClip> next;
    next.reserve (uniqueRefs.size());
    for (const auto& r : uniqueRefs)
    {
        ClipboardClip item;
        item.isMidi = r.isMidi;
        item.trackOffset = r.track - minTrack;
        if (r.isMidi)
        {
            item.midi = session.tracks[(size_t) r.track]->midiClips[(size_t) r.clip];
            item.midiBeats = item.midi.length > 0 ? Session::midiClipBeats (session.tempo, item.midi) : 0.0;
        }
        else
        {
            item.audio = session.tracks[(size_t) r.track]->clips[(size_t) r.clip];
        }
        next.push_back (std::move (item));
    }
    clipboardClips = std::move (next);
    clipboardFrom = minTrack;
    clipboardRate = session.sampleRate;
}

void Editor::eraseClipsLocked (std::vector<ClipRef> uniqueRefs)
{
    std::sort (uniqueRefs.begin(), uniqueRefs.end(), [] (const ClipRef& a, const ClipRef& b)
    {
        if (a.track != b.track) return a.track > b.track;
        if (a.isMidi != b.isMidi) return a.isMidi > b.isMidi;
        return a.clip > b.clip;
    });
    for (const auto& r : uniqueRefs)
    {
        if (r.isMidi)
        {
            auto& clips = session.tracks[(size_t) r.track]->midiClips;
            clips.erase (clips.begin() + r.clip);
        }
        else
        {
            auto& clips = session.tracks[(size_t) r.track]->clips;
            clips.erase (clips.begin() + r.clip);
        }
    }
}

void Editor::appendClipNotes (const TempoMap& map, const MidiClip& mc, bool absolute, std::vector<MidiNote>& out, std::vector<MidiController>* controllersOut)
{
    const double startBeat = absolute ? map.samplesToBeats ((double) mc.start) : 0.0;
    const double endBeat = absolute ? map.samplesToBeats ((double) mc.end())
                                    : map.samplesToBeats ((double) mc.end()) - map.samplesToBeats ((double) mc.start);
    for (const auto& n : mc.notes)
    {
        if (! std::isfinite (n.startBeat) || ! std::isfinite (n.durationBeats) || n.durationBeats <= 0.0)
            continue;
        const double on = startBeat + n.startBeat;
        if (on >= endBeat) continue;
        const double off = std::min (on + n.durationBeats, endBeat);
        MidiNote copy = n;
        copy.startBeat = on;
        copy.durationBeats = off - on;
        out.push_back (copy);
    }
    if (controllersOut != nullptr)
        for (const auto& c : mc.controllers)
        {
            if (! std::isfinite (c.beat) || startBeat + c.beat >= endBeat) continue;
            MidiController copy = c;
            copy.beat = startBeat + c.beat;
            controllersOut->push_back (copy);
        }
}

bool Editor::isOnTopLocked (int track, int clip) const
{
    const auto& clips = session.tracks[(size_t) track]->clips;
    const Clip& c = clips[(size_t) clip];
    for (size_t j = 0; j < clips.size(); ++j)
        if (j != (size_t) clip && Session::isUpperOf (clips[j], j, c, (size_t) clip))
            return false;
    return true;
}

bool Editor::isAtBottomLocked (int track, int clip) const
{
    const auto& clips = session.tracks[(size_t) track]->clips;
    const Clip& c = clips[(size_t) clip];
    for (size_t j = 0; j < clips.size(); ++j)
        if (j != (size_t) clip && Session::isUpperOf (c, (size_t) clip, clips[j], j))
            return false;
    return true;
}

Clip* Editor::clipAt (int track, int clip, juce::String& error)
{
    if (! isTrack (track)) { error = "No track " + juce::String (track); return nullptr; }
    auto& clips = session.tracks[(size_t) track]->clips;
    if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
    {
        error = "No clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")";
        return nullptr;
    }
    return &clips[(size_t) clip];
}

MidiClip* Editor::midiClipAt (int track, int clip, juce::String& error)
{
    if (! isTrack (track)) { error = "No track " + juce::String (track); return nullptr; }
    auto& clips = session.tracks[(size_t) track]->midiClips;
    if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
    {
        error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")";
        return nullptr;
    }
    return &clips[(size_t) clip];
}

MidiNote* Editor::midiNoteAt (int track, int clip, int note, juce::String& error)
{
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return nullptr;
    if (! juce::isPositiveAndBelow (note, (int) mc->notes.size()))
    {
        error = "No note " + juce::String (note) + " in MIDI clip " + juce::String (clip);
        return nullptr;
    }
    return &mc->notes[(size_t) note];
}

std::vector<int> Editor::resolveMidiNoteTargets (const MidiClip& mc, const std::vector<int>& notes, bool allIfEmpty)
{
    std::vector<int> targets;
    const int count = (int) mc.notes.size();
    if (notes.empty())
    {
        if (! allIfEmpty)
            return targets;
        targets.reserve ((size_t) count);
        for (int i = 0; i < count; ++i)
            targets.push_back (i);
        return targets;
    }
    std::vector<bool> seen ((size_t) count, false);
    targets.reserve (notes.size());
    for (int idx : notes)
    {
        if (juce::isPositiveAndBelow (idx, count) && ! seen[(size_t) idx])
        {
            seen[(size_t) idx] = true;
            targets.push_back (idx);
        }
    }
    return targets;
}

bool Editor::sameTempo (const TempoMap& a, const TempoMap& b)
{
    if (a.points.size() != b.points.size() || a.meters.size() != b.meters.size()) return false;
    for (size_t i = 0; i < a.points.size(); ++i)
        if (std::abs (a.points[i].beat - b.points[i].beat) > 1e-9 || std::abs (a.points[i].bpm - b.points[i].bpm) > 1e-9
            || a.points[i].ramp != b.points[i].ramp)
            return false;
    for (size_t i = 0; i < a.meters.size(); ++i)
        if (a.meters[i].bar != b.meters[i].bar || a.meters[i].numerator != b.meters[i].numerator
            || a.meters[i].denominator != b.meters[i].denominator)
            return false;
    return true;
}
} // namespace olympus
