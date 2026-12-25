// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: copy, cut and paste of clips.

#include "../Edit.h"

namespace olympus
{
bool Editor::copyClips (const std::vector<ClipRef>& refs, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    std::vector<ClipRef> unique;
    if (! resolveUniqueClipsLocked (refs, unique, error)) return false;
    storeClipboardClipsLocked (unique);
    return true;
}

bool Editor::cutClips (const std::vector<ClipRef>& refs, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    std::vector<ClipRef> unique;
    if (! resolveUniqueClipsLocked (refs, unique, error)) return false;
    storeClipboardClipsLocked (unique);
    auto before = captureIfNeeded();
    eraseClipsLocked (unique);
    record (before, unique.size() == 1 ? "Cut clip" : "Cut clips");
    return true;
}

bool Editor::deleteClips (const std::vector<ClipRef>& refs, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    std::vector<ClipRef> unique;
    if (! resolveUniqueClipsLocked (refs, unique, error)) return false;
    auto before = captureIfNeeded();
    eraseClipsLocked (unique);
    record (before, unique.size() == 1 ? "Delete clip" : "Delete clips");
    return true;
}

ClipRef Editor::pasteClip (int track, juce::int64 at, juce::String& error)
{
    const auto pasted = pasteClips (track, at, error);
    return pasted.empty() ? ClipRef {} : pasted.front();
}

std::vector<ClipRef> Editor::pasteClips (int baseTrack, juce::int64 at, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (clipboardClips.empty()) { error = "The clipboard is empty: copy or cut a clip first."; return {}; }
    if (! isTrack (baseTrack)) { error = "No track " + juce::String (baseTrack); return {}; }
    if (at < 0) { error = "The paste position must be 0 or later."; return {}; }
    if (std::abs (clipboardRate - session.sampleRate) > 0.5) { error = "The clipboard holds audio at another sample rate: copy the clip again."; return {}; }
    // every destination is checked before anything is placed: a clip does not land on another track than its own offset says, or on a track of the wrong kind
    for (const auto& cc : clipboardClips)
    {
        const int dst = baseTrack + cc.trackOffset;
        if (! isTrack (dst)) { error = "The clipboard's clips reach track " + juce::String (dst) + ", which does not exist: paste on an earlier track."; return {}; }
        const auto& t = *session.tracks[(size_t) dst];
        if (cc.isMidi != t.isMidi) { error = juce::String (cc.isMidi ? "A MIDI clip" : "An audio clip") + " cannot go on track " + juce::String (dst) + " ('" + t.name + "'): it is " + (t.isMidi ? "a MIDI track." : "an audio track."); return {}; }
        if (t.frozen) { error = "Track " + juce::String (dst) + " ('" + t.name + "') is frozen: it plays its frozen audio, so a clip pasted on it would never be heard. Unfreeze it first."; return {}; }
        if (! cc.isMidi && t.isBus()) { error = "Track " + juce::String (dst) + " ('" + t.name + "') is a bus: it holds no clips."; return {}; }
    }
    // Where the clip the copy was made of would start now: a tempo change since the copy moves a beat-locked one. Clips keep these distances.
    const auto startNow = [this] (const ClipboardClip& cc)
    {
        const bool locked = cc.isMidi ? cc.midi.beatLocked : cc.audio.beatLocked;
        return locked ? session.lockedSample (cc.isMidi ? cc.midi.beatTicks : cc.audio.beatTicks) : cc.isMidi ? cc.midi.start : cc.audio.start;
    };
    auto first = std::numeric_limits<juce::int64>::max();
    for (const auto& cc : clipboardClips) first = juce::jmin (first, startNow (cc));
    auto before = captureIfNeeded();
    std::vector<ClipRef> pasted;
    pasted.reserve (clipboardClips.size());
    for (const auto& cc : clipboardClips)
    {
        const int dstTrack = baseTrack + cc.trackOffset;
        const juce::int64 dstStart = juce::jlimit ((juce::int64) 0, kMaxSafeSample, at + startNow (cc) - first);
        if (cc.isMidi)
        {
            MidiClip copy = cc.midi;
            copy.identity = {};
            if (copy.length > 0) // as long as the clip it was copied from is now: a tempo change since the copy keeps a MIDI clip's beats, not its samples
            {
                const juce::int64 from = startNow (cc);
                copy.length = Session::midiLengthUnder (session.tempo, from, copy.beatLocked ? ticksToBeats (copy.beatTicks) : session.tempo.samplesToBeats ((double) from), cc.midiBeats);
            }
            session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, dstStart); // a paste keeps the lock, on its new beat
            auto& clips = session.tracks[(size_t) dstTrack]->midiClips;
            clips.push_back (std::move (copy));
            pasted.push_back ({ dstTrack, (int) clips.size() - 1, true });
        }
        else
        {
            Clip copy = cc.audio;
            session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, dstStart); // a paste keeps the lock, on its new beat
            copy.layer = session.nextLayerLocked (dstTrack); // each pasted clip goes on top of what is there, the earlier ones included
            auto& clips = session.tracks[(size_t) dstTrack]->clips;
            clips.push_back (std::move (copy));
            pasted.push_back ({ dstTrack, (int) clips.size() - 1, false });
        }
    }
    record (before, clipboardClips.size() == 1 ? "Paste clip" : "Paste clips");
    return pasted;
}

void Editor::clearClipboard()
{
    clipboardClips.clear();
    clipboardFrom = -1;
    clipboardRate = 0.0;
}
} // namespace olympus
