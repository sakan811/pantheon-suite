// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: clips, takes, ripple edits, layers, crossfades and gain lines.

#include "../Edit.h"

namespace olympus
{
ClipRef Editor::addClip (int track, const juce::File& file, juce::int64 start, juce::int64 offset, juce::int64 length, juce::String& error)
{
    std::optional<EditState> before;
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return {}; }
        if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a clip added to it would never be heard. Unfreeze it first."; return {}; }
        before = captureIfNeeded (kNoMidi);
    }
    // The file is decoded by the session with the lock free (the audio callback would be silent for the whole decode otherwise), and the
    // clip is checked and inserted under it in one step: a refusal leaves the session as it was, and nothing is recorded.
    const int index = session.addClip (track, file, juce::jmax ((juce::int64) 0, start), error, offset, length);
    if (index < 0) return {};
    const juce::ScopedLock sl (session.lock);
    record (before, "Add clip");
    return { track, index };
}

ClipRef Editor::splitClip (int track, int clip, juce::int64 at, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return {};
    if (at <= c->start || at >= c->end()) { error = "The split point must be inside the clip (after " + juce::String (c->start) + ", before " + juce::String (c->end()) + ")."; return {}; }
    Clip right = *c; // keeps the layer, the gain line and the mute: both halves are the same take
    session.placeStart (right.start, right.beatTicks, right.beatLocked, at); // the right half keeps the lock on its own beat
    // a beat-locked half lands on its tick, which may differ from `at`: the cut is where the right half really starts, so the halves meet
    const juce::int64 cut = right.start - c->start;
    if (cut <= 0 || cut >= c->length) { error = "The split point snaps to a beat outside the clip: split nearer its middle."; return {}; }
    auto before = captureIfNeeded (kNoMidi);
    right.offset = c->offset + cut;
    right.length = c->length - cut;
    right.fadeIn = 0;
    right.fadeOut = juce::jmin (c->fadeOut, right.length);
    c->length = cut;
    c->fadeIn = juce::jmin (c->fadeIn, cut);
    c->fadeOut = 0;
    auto& clips = session.tracks[(size_t) track]->clips;
    clips.insert (clips.begin() + clip + 1, std::move (right));
    record (before, "Split clip");
    return { track, clip + 1 };
}

MidiClipRef Editor::splitMidiClip (int track, int clip, juce::int64 at, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return {};
    if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so its clips are not split. Unfreeze it first."; return {}; }
    if (at <= mc->start || at >= mc->end()) { error = "The split point must be inside the clip (after " + juce::String (mc->start) + ", before " + juce::String (mc->end()) + ")."; return {}; }
    MidiClip right = *mc;
    right.identity = {};
    session.placeStart (right.start, right.beatTicks, right.beatLocked, at);
    const juce::int64 cut = right.start; // where the right half really starts, as in splitClip
    if (cut <= mc->start || cut >= mc->end()) { error = "The split point snaps to a beat outside the clip: split nearer its middle."; return {}; }
    auto before = captureIfNeeded (track);
    right.length = mc->end() - cut;
    right.notes.clear();
    right.controllers.clear();

    const double startBeats = session.tempo.samplesToBeats ((double) mc->start);
    const double cutBeats = session.tempo.samplesToBeats ((double) cut) - startBeats;
    // sides are taken in samples, as they are played: a beat on the cut may be a fraction of a sample to either side of it
    const auto sampleOf = [&] (double beat) { return (juce::int64) std::llround (session.tempo.beatsToSamples (startBeats + beat)); };

    std::vector<MidiNote> leftNotes;
    for (const auto& note : mc->notes)
    {
        const double end = note.startBeat + note.durationBeats;
        const bool startsLeft = sampleOf (note.startBeat) < cut;
        if (startsLeft)
        {
            leftNotes.push_back (note);
            if (sampleOf (end) <= cut) continue;
            leftNotes.back().durationBeats = cutBeats - note.startBeat;
        }
        MidiNote rest = note;
        rest.startBeat = juce::jmax (0.0, note.startBeat - cutBeats);
        rest.durationBeats = end - juce::jmax (cutBeats, note.startBeat); // the end stays where it was, also when the start was a fraction before the cut
        right.notes.push_back (rest);
    }

    // a controller a fraction of a sample before its clip is not played, so the first beat must not round to there
    const double edge = session.tempo.beatsToSamples (session.tempo.samplesToBeats ((double) cut)) < (double) cut ? 1.0e-7 : 0.0;
    std::vector<MidiController> leftControllers, held, onTheCut, rightControllers;
    for (auto c : mc->controllers)
    {
        if (sampleOf (c.beat) < cut)
        {
            leftControllers.push_back (c);
            const auto found = std::find_if (held.begin(), held.end(), [&] (const MidiController& h) { return sameControl (h, c); });
            if (found == held.end()) held.push_back (c);
            else if (c.beat >= found->beat) *found = c;
            continue;
        }
        if (sampleOf (c.beat) == cut) onTheCut.push_back (c);
        c.beat = juce::jmax (edge, c.beat - cutBeats);
        rightControllers.push_back (c);
    }
    for (auto h : held)
    {
        const bool rests = h.value == 0 && ((h.kind != MidiController::Kind::Cc && h.kind != MidiController::Kind::Program) || (h.kind == MidiController::Kind::Cc && h.number == 64)); // a pedal that is up, a wheel at rest or no pressure needs no word
        const bool setThere = std::any_of (onTheCut.begin(), onTheCut.end(), [&] (const MidiController& c) { return sameControl (c, h); });
        if (rests || setThere) continue;
        h.beat = edge;
        right.controllers.push_back (h);
    }
    right.controllers.insert (right.controllers.end(), rightControllers.begin(), rightControllers.end());

    mc->length = cut - mc->start;
    mc->notes = std::move (leftNotes);
    mc->controllers = std::move (leftControllers);
    auto& clips = session.tracks[(size_t) track]->midiClips;
    clips.insert (clips.begin() + clip + 1, std::move (right));
    record (before, "Split MIDI clip");
    return { track, clip + 1 };
}

bool Editor::moveClip (int track, int clip, juce::int64 newStart, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    const juce::int64 start = juce::jmax ((juce::int64) 0, newStart);
    if (start == c->start) return true;
    juce::int64 placed = c->start, ticks = c->beatTicks;
    session.placeStart (placed, ticks, c->beatLocked, start); // a beat-locked start snaps to its tick, which may be where it is
    if (placed == c->start && ticks == c->beatTicks) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->start = placed;
    c->beatTicks = ticks;
    record (before, "Move clip");
    return true;
}

bool Editor::setClipLock (int track, int clip, bool beats, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (c->beatLocked == beats) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->beatLocked = beats;
    session.placeStart (c->start, c->beatTicks, beats, c->start);
    record (before, beats ? "Lock clip to beats" : "Unlock clip");
    return true;
}

bool Editor::setMidiClipLock (int track, int clip, bool beats, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    if (mc->beatLocked == beats) return true;
    auto before = captureIfNeeded (track);
    mc->beatLocked = beats;
    session.placeStart (mc->start, mc->beatTicks, beats, mc->start);
    record (before, beats ? "Lock MIDI clip to beats" : "Unlock MIDI clip");
    return true;
}

ClipRef Editor::moveClipToTrack (int track, int clip, int newTrack, juce::int64 newStart, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (clipAt (track, clip, error) == nullptr) return {};
    if (! isTrack (newTrack)) { error = "No track " + juce::String (newTrack); return {}; }
    if (newTrack == track)
        return moveClip (track, clip, newStart, error) ? ClipRef { track, clip } : ClipRef {};
    if (session.tracks[(size_t) track]->frozen || session.tracks[(size_t) newTrack]->frozen) { error = "A frozen track plays its frozen audio: unfreeze the track before moving a clip off or onto it."; return {}; }
    if (session.tracks[(size_t) newTrack]->isMidi || session.tracks[(size_t) newTrack]->isBus()) { error = "Track " + juce::String (newTrack) + " holds no audio clips (a MIDI track or a bus)."; return {}; }
    auto before = captureIfNeeded (kNoMidi);
    auto& from = session.tracks[(size_t) track]->clips;
    Clip moved = from[(size_t) clip];
    from.erase (from.begin() + clip);
    session.placeStart (moved.start, moved.beatTicks, moved.beatLocked, juce::jmax ((juce::int64) 0, newStart));
    moved.layer = session.nextLayerLocked (newTrack); // on the new track it goes on top, as a new clip does
    auto& to = session.tracks[(size_t) newTrack]->clips;
    to.push_back (std::move (moved));
    record (before, "Move clip");
    return { newTrack, (int) to.size() - 1 };
}

bool Editor::trimStart (int track, int clip, juce::int64 newStart, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    const juce::int64 low = juce::jmax ((juce::int64) 0, c->start - c->offset);
    const juce::int64 high = juce::jmax (low, c->end() - 1);
    const juce::int64 start = juce::jmax (low, juce::jmin (high, newStart));
    juce::int64 placed = c->start, ticks = c->beatTicks;
    session.placeStart (placed, ticks, c->beatLocked, start); // a beat-locked start lands on its tick
    if (c->beatLocked)
    {
        // the tick may fall outside what the clip's audio allows: take the next tick inside
        for (int i = 0; i < 4 && placed < low; ++i) placed = session.lockedSample (++ticks);
        for (int i = 0; i < 4 && placed > high; ++i) placed = session.lockedSample (--ticks);
        if (placed < low || placed > high) { error = "The start snaps to a beat outside the clip's audio."; return false; }
    }
    if (placed == c->start) return true;
    auto before = captureIfNeeded (kNoMidi);
    const juce::int64 shift = placed - c->start;
    c->start = placed;
    c->beatTicks = ticks;
    const juce::int64 length = c->length - shift;
    c->offset += shift;
    c->length = length;
    c->fadeIn = juce::jmin (c->fadeIn, length);
    c->fadeOut = juce::jmin (c->fadeOut, length - c->fadeIn);
    record (before, "Trim start");
    return true;
}

bool Editor::trimEnd (int track, int clip, juce::int64 newEnd, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    const juce::int64 low = c->start + 1;
    juce::int64 high = std::numeric_limits<juce::int64>::max();
    if (c->audio != nullptr)
        high = c->start + ((juce::int64) c->audio->getNumSamples() - c->offset);
    const juce::int64 end = juce::jmax (low, juce::jmin (juce::jmax (low, high), newEnd));
    const juce::int64 length = end - c->start;
    if (length == c->length) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->length = length;
    c->fadeIn = juce::jmin (c->fadeIn, length);
    c->fadeOut = juce::jmin (c->fadeOut, length - c->fadeIn);
    record (before, "Trim end");
    return true;
}

ClipRef Editor::duplicateClip (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return {};
    if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a copy on it would never be heard. Unfreeze it first."; return {}; }
    auto before = captureIfNeeded (kNoMidi);
    Clip copy = *c;
    session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, c->end()); // the copy keeps the lock, on its new beat
    copy.layer = session.nextLayerLocked (track); // a copy is a new layer on top
    auto& clips = session.tracks[(size_t) track]->clips;
    clips.push_back (std::move (copy));
    record (before, "Duplicate clip");
    return { track, (int) clips.size() - 1 };
}

MidiClipRef Editor::duplicateMidiClip (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    const MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return {};
    if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a copy on it would never be heard. Unfreeze it first."; return {}; }
    auto before = captureIfNeeded (track);
    MidiClip copy = *mc;
    copy.identity = {};
    const double beats = session.tempo.samplesToBeats ((double) mc->end()) - session.tempo.samplesToBeats ((double) mc->start);
    session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, mc->end());
    // as many beats as the original, also where the tempo is another one
    const double startBeats = session.tempo.samplesToBeats ((double) copy.start);
    copy.length = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (session.tempo.beatsToSamples (startBeats + beats)) - copy.start);
    auto& clips = session.tracks[(size_t) track]->midiClips;
    clips.push_back (std::move (copy));
    record (before, "Duplicate MIDI clip");
    return { track, (int) clips.size() - 1 };
}

int Editor::newTakeGroup()
{
    const juce::ScopedLock sl (session.lock);
    return session.nextTakeGroupLocked();
}

bool Editor::setTakeOf (ClipRef ref, int group, int index, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (ref.track, ref.clip, error);
    if (c == nullptr) return false;
    auto before = captureIfNeeded (kNoMidi);
    c->takeGroup = group;
    c->takeIndex = index;
    c->comp = false;
    record (before, "Record");
    return true;
}

ClipRef Editor::compTake (int track, int clip, juce::int64 start, juce::int64 end, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return {};
    if (c->takeGroup < 0 || c->comp) { error = "Clip " + juce::String (clip) + " on track " + juce::String (track) + " is not a take: only a take can be comped."; return {}; }
    if (start < c->start || end > c->end() || end <= start)
    {
        error = "The range " + juce::String (start) + "-" + juce::String (end) + " must lie inside take " + juce::String (clip) + " ("
                + juce::String (c->start) + "-" + juce::String (c->end()) + ").";
        return {};
    }
    const juce::int64 minLength = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (session.sampleRate / 1000.0));
    if (end - start < minLength)
    {
        error = "A comp must be at least 1 ms long.";
        return {};
    }
    auto before = captureIfNeeded (kNoMidi);
    Clip copy = *c;
    copy.offset = c->offset + (start - c->start);
    copy.start = start;
    copy.beatLocked = false; // a comp is cut from the take where it sits in samples (the take's lock is not carried over)
    copy.length = end - start;
    copy.fadeIn = 0;
    copy.fadeOut = 0;
    copy.comp = true;
    copy.mute = false; // takes are muted to try others; the range picked from one is picked to be heard
    copy.layer = session.nextLayerLocked (track);
    auto& clips = session.tracks[(size_t) track]->clips;
    clips.push_back (std::move (copy));
    record (before, "Comp take");
    return { track, (int) clips.size() - 1 };
}

bool Editor::promoteTake (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (c->takeGroup < 0)
    {
        error = "Clip " + juce::String (clip) + " on track " + juce::String (track) + " is not a take: only a recorded take can be promoted.";
        return false;
    }
    if (c->comp) { error = "Clip " + juce::String (clip) + " on track " + juce::String (track) + " is a comp: only a take can be promoted, the take it was comped from is the one to promote."; return false; }
    if (isOnTopLocked (track, clip)) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->layer = session.nextLayerLocked (track);
    record (before, "Promote take");
    return true;
}

bool Editor::deleteClip (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (clipAt (track, clip, error) == nullptr) return false;
    auto before = captureIfNeeded (kNoMidi);
    auto& clips = session.tracks[(size_t) track]->clips;
    clips.erase (clips.begin() + clip);
    record (before, "Delete clip");
    return true;
}

bool Editor::rippleDeleteClip (int track, int clip, const std::vector<int>& rippleTracks, bool dryRun, std::vector<RippleMove>& moves, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    moves.clear();
    const Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    std::vector<int> affected;
    if (! rippleTracksArg (track, rippleTracks, affected, error)) return false;
    const juce::int64 delta = -c->length;
    collectRipple (affected, c->end(), delta, track, clip, moves);
    if (dryRun) return true;
    auto before = captureIfNeeded();
    applyRipple (moves, delta);
    auto& clips = session.tracks[(size_t) track]->clips;
    clips.erase (clips.begin() + clip);
    record (before, "Ripple delete clip");
    return true;
}

bool Editor::rippleMoveClip (int track, int clip, juce::int64 newStart, const std::vector<int>& rippleTracks, bool dryRun, std::vector<RippleMove>& moves, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    moves.clear();
    const Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    std::vector<int> affected;
    if (! rippleTracksArg (track, rippleTracks, affected, error)) return false;
    const juce::int64 start = juce::jmax ((juce::int64) 0, newStart);
    const juce::int64 delta = start - c->start;
    if (delta == 0) return true;
    collectRipple (affected, c->end(), delta, track, clip, moves);
    if (dryRun) return true;
    auto before = captureIfNeeded();
    auto& own = session.tracks[(size_t) track]->clips[(size_t) clip];
    session.placeStart (own.start, own.beatTicks, own.beatLocked, start);
    applyRipple (moves, delta);
    record (before, "Ripple move clip");
    return true;
}

bool Editor::rippleTracksArg (int track, const std::vector<int>& named, std::vector<int>& affected, juce::String& error) const
{
    affected.clear();
    if (session.tracks[(size_t) track]->frozen)
    {
        error = "Track '" + session.tracks[(size_t) track]->name + "' is frozen: unfreeze it first, its audio is baked in and cannot move.";
        return false;
    }
    if (named.empty())
        affected.push_back (track);
    for (const int t : named)
    {
        if (! isTrack (t)) { error = "No track " + juce::String (t); return false; }
        for (const int seen : affected)
            if (seen == t) { error = "Track " + juce::String (t) + " is listed twice in the ripple tracks."; return false; }
        affected.push_back (t);
    }
    for (const int t : affected)
    {
        const auto& tr = *session.tracks[(size_t) t];
        if (tr.isBus()) { error = "Track '" + tr.name + "' is a bus: it has no clips, so it cannot take part in a ripple edit."; return false; }
        if (tr.frozen) { error = "Track '" + tr.name + "' is frozen: unfreeze it first, its audio is baked in and cannot move."; return false; }
    }
    return true;
}

void Editor::collectRipple (const std::vector<int>& affected, juce::int64 from, juce::int64 delta, int skipTrack, int skipClip, std::vector<RippleMove>& out) const
{
    for (const int t : affected)
    {
        const auto& tr = *session.tracks[(size_t) t];
        for (int i = 0; i < (int) tr.clips.size(); ++i)
        {
            const auto& c = tr.clips[(size_t) i];
            if ((t == skipTrack && i == skipClip) || c.start < from) continue;
            juce::int64 start = c.start, ticks = c.beatTicks;
            session.placeStart (start, ticks, c.beatLocked, c.start + delta);
            out.push_back ({ t, "clip", i, c.start, start });
        }
        for (int i = 0; i < (int) tr.midiClips.size(); ++i)
        {
            const auto& mc = tr.midiClips[(size_t) i];
            if (mc.start < from) continue;
            juce::int64 start = mc.start, ticks = mc.beatTicks;
            session.placeStart (start, ticks, mc.beatLocked, mc.start + delta);
            out.push_back ({ t, "midi_clip", i, mc.start, start });
        }
    }
}

void Editor::applyRipple (const std::vector<RippleMove>& moves, juce::int64 delta)
{
    for (const auto& mv : moves)
    {
        auto& tr = *session.tracks[(size_t) mv.track];
        if (mv.kind == "midi_clip")
        {
            auto& mc = tr.midiClips[(size_t) mv.index];
            session.placeStart (mc.start, mc.beatTicks, mc.beatLocked, mv.from + delta);
        }
        else
        {
            auto& c = tr.clips[(size_t) mv.index];
            session.placeStart (c.start, c.beatTicks, c.beatLocked, mv.from + delta);
        }
    }
}

bool Editor::setClipGain (int track, int clip, float db, juce::String& error)
{
    if (! std::isfinite (db)) { error = "Clip gain must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    const float gain = juce::jlimit (-100.0f, 24.0f, db);
    if (same (gain, c->gainDb)) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->gainDb = gain;
    record (before, "Clip gain");
    return true;
}

bool Editor::setClipFades (int track, int clip, juce::int64 fadeIn, juce::int64 fadeOut, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    const juce::int64 in = juce::jlimit ((juce::int64) 0, c->length, fadeIn);
    const juce::int64 out = juce::jmin (juce::jlimit ((juce::int64) 0, c->length, fadeOut), c->length - in);
    if (in == c->fadeIn && out == c->fadeOut) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->fadeIn = in;
    c->fadeOut = out;
    record (before, "Clip fades");
    return true;
}

bool Editor::setClipMute (int track, int clip, bool mute, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (mute == c->mute) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->mute = mute;
    record (before, mute ? "Mute clip" : "Unmute clip");
    return true;
}

bool Editor::renameClip (int track, int clip, const juce::String& name, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    const auto text = name.trim();
    if (text.isEmpty()) { error = "The name is empty."; return false; }
    if (text == c->name) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->name = text;
    record (before, "Rename clip");
    return true;
}

bool Editor::raiseClipToTop (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (isOnTopLocked (track, clip)) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->layer = session.nextLayerLocked (track);
    record (before, "Raise clip");
    return true;
}

bool Editor::lowerClipToBottom (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (isAtBottomLocked (track, clip)) return true;
    const auto& clips = session.tracks[(size_t) track]->clips;
    int lowest = c->layer;
    for (const auto& other : clips)
        lowest = juce::jmin (lowest, other.layer);
    auto before = captureIfNeeded (kNoMidi);
    c->layer = lowest - 1; // a negative layer is allowed: the file keeps it
    record (before, "Lower clip");
    return true;
}

bool Editor::setLayered (bool on)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (session.layered == on) return true;
    }
    auto before = captureStructuralXml();
    {
        const juce::ScopedLock sl (session.lock);
        session.layered = on;
        if (! on) session.punchOn = false; // a punch needs layers (setPunch): it goes off with them, in the same undo step
        session.dirty = true;
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
    }
    recordStructural (std::move (before), on ? "Layered clips on" : "Layered clips off");
    return true;
}

bool Editor::setCrossfadeMs (int ms, juce::String& error)
{
    if (ms < 0 || ms > 2000) { error = "The crossfade length must be 0 to 2000 ms."; return false; }
    {
        const juce::ScopedLock sl (session.lock);
        if (session.crossfadeMs == ms) return true;
    }
    auto before = captureStructuralXml();
    {
        const juce::ScopedLock sl (session.lock);
        session.crossfadeMs = ms;
        session.updateCrossfadeLocked();
        session.dirty = true;
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
    }
    recordStructural (std::move (before), "Crossfade length");
    return true;
}

int Editor::addClipGainPoint (int track, int clip, juce::int64 at, float db, juce::String& error)
{
    if (! std::isfinite (db)) { error = "A gain point must be a finite dB value."; return -1; }
    if (at < 0) { error = "A gain point must be at a source sample of 0 or later."; return -1; }
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return -1;
    const float value = juce::jlimit (-60.0f, 12.0f, db);
    auto& pts = c->gainEnv;
    const auto it = gainPointPosition (pts, at);
    const bool exists = it != pts.end() && it->at == at;
    if (exists && same (it->db, value))
        return (int) (it - pts.begin());
    auto before = captureIfNeeded (kNoMidi);
    int index = (int) (it - pts.begin());
    if (exists)
        it->db = value;
    else
        pts.insert (it, ClipGainPoint { at, value });
    record (before, "Add gain point");
    return index;
}

int Editor::moveClipGainPoint (int track, int clip, int point, juce::int64 at, float db, juce::String& error)
{
    if (! std::isfinite (db)) { error = "A gain point must be a finite dB value."; return -1; }
    if (at < 0) { error = "A gain point must be at a source sample of 0 or later."; return -1; }
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return -1;
    auto& pts = c->gainEnv;
    if (! juce::isPositiveAndBelow (point, (int) pts.size())) { error = "No gain point " + juce::String (point) + " on that clip."; return -1; }
    const float value = juce::jlimit (-60.0f, 12.0f, db);
    if (pts[(size_t) point].at == at && same (pts[(size_t) point].db, value))
        return point;
    const auto from = pts[(size_t) point].at;
    const auto taken = [&pts, point] (juce::int64 sample)
    {
        for (size_t i = 0; i < pts.size(); ++i)
            if ((int) i != point && pts[i].at == sample) return true;
        return false;
    };
    while (at != from && taken (at)) // ends at `from` at the latest, which is the point's own sample
        at += from < at ? -1 : 1;
    if (pts[(size_t) point].at == at && same (pts[(size_t) point].db, value))
        return point;
    auto before = captureIfNeeded (kNoMidi);
    pts.erase (pts.begin() + point);
    const auto it = gainPointPosition (pts, at);
    const int index = (int) (it - pts.begin());
    pts.insert (it, ClipGainPoint { at, value });
    record (before, "Move gain point");
    return index;
}

bool Editor::removeClipGainPoint (int track, int clip, int point, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    auto& pts = c->gainEnv;
    if (! juce::isPositiveAndBelow (point, (int) pts.size())) { error = "No gain point " + juce::String (point) + " on that clip."; return false; }
    auto before = captureIfNeeded (kNoMidi);
    pts.erase (pts.begin() + point);
    record (before, "Delete gain point");
    return true;
}

bool Editor::clearClipGain (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    Clip* c = clipAt (track, clip, error);
    if (c == nullptr) return false;
    if (c->gainEnv.empty()) return true;
    auto before = captureIfNeeded (kNoMidi);
    c->gainEnv.clear();
    record (before, "Clear clip gain");
    return true;
}

bool Editor::relinkClipAudio (int track, int clip, const juce::File& newFile, juce::String& error, int* relinked)
{
    int relinkedCount = 0;
    const struct Tell { int& n; int* out; ~Tell() { if (out != nullptr) *out = n; } } tell { relinkedCount, relinked };
    juce::File oldFile;
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        oldFile = c->file;
    }
    return relinkClipOrMatching (track, clip, oldFile, newFile, relinkedCount, error);
}

int Editor::rescanMissingAudio (const juce::File& searchRoot, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    auto before = captureIfNeeded (kNoMidi);
    const int relinked = session.rescanMissingAudioLocked (searchRoot, error);
    if (relinked > 0)
        record (before, "Rescan missing audio");
    return relinked;
}
} // namespace olympus
