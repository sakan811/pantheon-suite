// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: MIDI clips, notes, controllers and MIDI files.

#include "../Edit.h"

namespace olympus
{
bool Editor::importMidiFile (const juce::File& file, juce::int64 atSample, int intoTrack, bool useFileTempo, juce::String& error,
                     std::vector<int>* newTracks)
{
    std::vector<ImportedMidiTrack> imported;
    MidiTimeInfo time;
    if (! readMidiFile (file, imported, time, error))
        return false;
    if (imported.empty())
    {
        error = file.getFileName() + " has no notes to import.";
        return false;
    }
    {
        const juce::ScopedLock sl (session.lock);
        if (intoTrack >= 0 && (! isTrack (intoTrack) || ! session.tracks[(size_t) intoTrack]->isMidi))
        {
            error = isTrack (intoTrack) ? "Track " + juce::String (intoTrack) + " is not a MIDI track."
                                        : "No track " + juce::String (intoTrack);
            return false;
        }
        if (useFileTempo)
        {
            TempoMap probe = session.tempo;
            applyMidiTimeInfo (probe, time);
            TempoMap::Refusal refusal;
            if (frozenMoveRefused (session.relockBeats (probe, false), refusal)) { error = juce::String (refusal.why + " " + refusal.fix); return false; }
        }
    }

    auto before = captureStructuralXml();
    std::vector<int> touched;
    {
        const juce::ScopedLock sl (session.lock);
        // a new track sets the session's rate when there is none, so the tracks come first and the clip maths after
        std::vector<int> tracksForClips;
        if (intoTrack >= 0)
            tracksForClips.assign (1, intoTrack);
        else
            for (const auto& it : imported)
                tracksForClips.push_back (session.addMidiTrack (it.name));

        if (useFileTempo)
        {
            TempoMap next = session.tempo;
            applyMidiTimeInfo (next, time);
            const auto sounding = session.soundingLocked();
            session.relockBeats (next, true);   // the clips already here follow, as in every tempo edit
            session.tempo = next;
            session.releaseStoppedLocked (sounding);   // this step does not go through record()
        }
        const TempoMap& map = session.tempo;

        const auto addClip = [&] (int track, const std::vector<MidiNote>& notes, const std::vector<MidiController>& controllers, const juce::String& name)
        {
            double lastEnd = 0.0;
            for (const auto& n : notes) lastEnd = std::max (lastEnd, n.startBeat + n.durationBeats);
            // whole bars, at least one, measured from the clip's start with the metres in force there
            const double startBeat = map.samplesToBeats ((double) atSample);
            const double lengthSamples = map.beatsToSamples (map.barsEndAfter (startBeat, lastEnd)) - map.beatsToSamples (startBeat);
            MidiClip mc;
            mc.name = name;
            mc.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, atSample);
            mc.length = juce::jlimit ((juce::int64) 1, kMaxSafeSample, (juce::int64) std::llround (lengthSamples));
            mc.notes = notes;
            mc.controllers = controllers;
            session.tracks[(size_t) track]->midiClips.push_back (std::move (mc));
        };

        if (intoTrack >= 0)
        {
            std::vector<MidiNote> all;
            std::vector<MidiController> allControllers;
            for (const auto& it : imported)
            {
                all.insert (all.end(), it.notes.begin(), it.notes.end());
                allControllers.insert (allControllers.end(), it.controllers.begin(), it.controllers.end());
            }
            sortControllers (allControllers);
            std::stable_sort (all.begin(), all.end(), [] (const MidiNote& a, const MidiNote& b) { return a.startBeat < b.startBeat; });
            addClip (intoTrack, all, allControllers, file.getFileNameWithoutExtension());
            touched.push_back (intoTrack);
        }
        else
        {
            for (size_t i = 0; i < imported.size(); ++i)
            {
                addClip (tracksForClips[i], imported[i].notes, imported[i].controllers, imported[i].name);
                touched.push_back (tracksForClips[i]);
            }
        }
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
        session.dirty = true;
    }
    recordStructural (std::move (before), "Import MIDI");
    if (newTracks != nullptr)
        *newTracks = touched;
    return true;
}

bool Editor::exportMidi (const juce::File& file, int track, int clip, juce::String& error)
{
    std::vector<ExportMidiTrack> out;
    TempoMap map;
    {
        const juce::ScopedLock sl (session.lock);
        map = session.tempo;
        if (track < 0)
        {
            if (clip >= 0) { error = "Give a track with a clip to export one clip."; return false; }
            for (const auto& t : session.tracks)
            {
                if (! t->isMidi) continue;
                ExportMidiTrack e;
                e.name = t->name;
                for (const auto& mc : t->midiClips)
                    if (! mc.mute) appendClipNotes (map, mc, true, e.notes, &e.controllers);
                out.push_back (std::move (e));
            }
            if (out.empty()) { error = "There are no MIDI tracks to export."; return false; }
        }
        else
        {
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            const auto& t = *session.tracks[(size_t) track];
            if (! t.isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track."; return false; }
            ExportMidiTrack e;
            e.name = t.name;
            if (clip < 0)
            {
                for (const auto& mc : t.midiClips)
                    if (! mc.mute) appendClipNotes (map, mc, true, e.notes, &e.controllers);
            }
            else
            {
                const MidiClip* mc = midiClipAt (track, clip, error);
                if (mc == nullptr) return false;
                e.name = mc->name.isNotEmpty() ? mc->name : t.name;
                appendClipNotes (map, *mc, false, e.notes, &e.controllers);
            }
            out.push_back (std::move (e));
        }
    }
    return writeMidiFile (file, out, map, error);
}

MidiClipRef Editor::addMidiClip (int track, juce::int64 start, juce::int64 length, const juce::String& name, juce::String& error)
{
    if (length < 1) { error = "MIDI clip length must be at least 1 sample."; return {}; }
    const juce::ScopedLock sl (session.lock);
    if (! isTrack (track)) { error = "No track " + juce::String (track); return {}; }
    auto before = captureIfNeeded (track);
    auto& clips = session.tracks[(size_t) track]->midiClips;
    MidiClip mc;
    const auto trimmed = name.trim();
    mc.name = trimmed.isNotEmpty() ? trimmed : "MIDI " + juce::String ((int) clips.size() + 1);
    mc.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, start);
    mc.length = juce::jlimit ((juce::int64) 1, kMaxSafeSample, length);
    clips.push_back (std::move (mc));
    record (before, "Add MIDI clip");
    return { track, (int) clips.size() - 1 };
}

bool Editor::deleteMidiClip (int track, int clip, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (midiClipAt (track, clip, error) == nullptr) return false;
    auto before = captureIfNeeded (track);
    auto& clips = session.tracks[(size_t) track]->midiClips;
    clips.erase (clips.begin() + clip);
    record (before, "Delete MIDI clip");
    return true;
}

bool Editor::renameMidiClip (int track, int clip, const juce::String& name, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const auto text = name.trim();
    if (text.isEmpty()) { error = "The name is empty."; return false; }
    if (text == mc->name) return true;
    auto before = captureIfNeeded (kNoMidi);
    mc->name = text;
    record (before, "Rename MIDI clip");
    return true;
}

bool Editor::setMidiClipMute (int track, int clip, bool mute, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    if (mc->mute == mute) return true;
    auto before = captureIfNeeded (track);
    mc->mute = mute;
    record (before, mute ? "Mute MIDI clip" : "Unmute MIDI clip");
    return true;
}

MidiClipRef Editor::moveMidiClipToTrack (int track, int clip, int newTrack, juce::int64 newStart, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (midiClipAt (track, clip, error) == nullptr) return {};
    if (! isTrack (newTrack)) { error = "No track " + juce::String (newTrack); return {}; }
    if (newTrack == track)
        return moveMidiClip (track, clip, newStart, error) ? MidiClipRef { track, clip } : MidiClipRef {};
    if (session.tracks[(size_t) track]->frozen || session.tracks[(size_t) newTrack]->frozen) { error = "A frozen track plays its frozen audio: unfreeze the track before moving a clip off or onto it."; return {}; }
    if (! session.tracks[(size_t) newTrack]->isMidi) { error = "Track " + juce::String (newTrack) + " is not a MIDI track: a MIDI clip moves to MIDI tracks only."; return {}; }
    auto before = captureIfNeeded();
    auto& from = session.tracks[(size_t) track]->midiClips;
    MidiClip moved = from[(size_t) clip];
    from.erase (from.begin() + clip);
    session.placeStart (moved.start, moved.beatTicks, moved.beatLocked, juce::jlimit ((juce::int64) 0, kMaxSafeSample, newStart));
    auto& to = session.tracks[(size_t) newTrack]->midiClips;
    to.push_back (std::move (moved));
    record (before, "Move MIDI clip");
    return { newTrack, (int) to.size() - 1 };
}

bool Editor::moveMidiClip (int track, int clip, juce::int64 newStart, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const juce::int64 start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, newStart);
    if (start == mc->start) return true;
    auto before = captureIfNeeded (track);
    session.placeStart (mc->start, mc->beatTicks, mc->beatLocked, start);
    record (before, "Move MIDI clip");
    return true;
}

bool Editor::resizeMidiClip (int track, int clip, juce::int64 newLength, juce::String& error)
{
    if (newLength < 1) { error = "MIDI clip length must be at least 1 sample."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const juce::int64 len = juce::jlimit ((juce::int64) 1, kMaxSafeSample, newLength);
    if (len == mc->length) return true;
    auto before = captureIfNeeded (track);
    mc->length = len;
    record (before, "Resize MIDI clip");
    return true;
}

void Editor::trimControllersStart (std::vector<MidiController>& list, double deltaBeats)
{
    constexpr double kEdge = 1e-6;
    std::vector<MidiController> held, kept;
    for (auto c : list)
    {
        c.beat -= deltaBeats;
        if (c.beat >= -kEdge)
        {
            c.beat = juce::jmax (0.0, c.beat);
            kept.push_back (c);
            continue;
        }
        const auto found = std::find_if (held.begin(), held.end(), [&] (const MidiController& h) { return sameControl (h, c); });
        if (found == held.end()) held.push_back (c);
        else if (c.beat >= found->beat) *found = c;
    }
    std::vector<MidiController> out;
    for (auto h : held)
    {
        if (std::any_of (kept.begin(), kept.end(), [&] (const MidiController& k) { return k.beat <= kEdge && sameControl (k, h); }))
            continue;   // it is set again on the edge itself
        h.beat = 0.0;
        out.push_back (h);
    }
    out.insert (out.end(), kept.begin(), kept.end());
    list = std::move (out);
}

bool Editor::resizeMidiClipStart (int track, int clip, juce::int64 newStart, juce::String& error, const MidiClip* baseClip)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const juce::int64 baseStart = (baseClip != nullptr) ? baseClip->start : mc->start;
    const juce::int64 baseEnd = (baseClip != nullptr) ? baseClip->end() : mc->end();
    const juce::int64 start = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, baseEnd - 1), newStart);
    if (start == mc->start && baseEnd == mc->end()) return true;
    auto before = captureIfNeeded (track);
    juce::int64 placed = mc->start;
    session.placeStart (placed, mc->beatTicks, mc->beatLocked, start); // a beat-locked start lands on its tick, and the notes move by that
    const double deltaBeats = session.tempo.samplesToBeats ((double) placed) - session.tempo.samplesToBeats ((double) baseStart);
    mc->length = baseEnd - placed;
    mc->start = placed;
    if (baseClip != nullptr && baseClip != mc)
    {
        mc->notes = baseClip->notes;
        mc->controllers = baseClip->controllers;
    }
    trimControllersStart (mc->controllers, deltaBeats);
    for (auto it = mc->notes.begin(); it != mc->notes.end();)
    {
        it->startBeat -= deltaBeats;
        if (it->startBeat + it->durationBeats <= 1e-6)
            it = mc->notes.erase (it);
        else
        {
            if (it->startBeat < 0.0)
            {
                it->durationBeats += it->startBeat;
                it->startBeat = 0.0;
            }
            ++it;
        }
    }
    record (before, "Resize MIDI clip");
    return true;
}

int Editor::addMidiNote (int track, int clip, double startBeat, double durationBeats, int pitch, int velocity, int channel, juce::String& error)
{
    if (! std::isfinite (startBeat) || ! std::isfinite (durationBeats))
    {
        error = "Note start and duration must be finite numbers.";
        return -1;
    }
    if (startBeat < 0.0 || startBeat > 1e7) { error = "Note start beat must be between 0 and 1e7."; return -1; }
    if (durationBeats <= 0.0 || durationBeats > 1e6) { error = "Note duration must be between 0 and 1e6 beats."; return -1; }
    if (pitch < 0 || pitch > 127) { error = "Note pitch must be between 0 and 127."; return -1; }
    if (velocity < 1 || velocity > 127) { error = "Note velocity must be between 1 and 127."; return -1; }
    if (channel < 1 || channel > 16) { error = "MIDI channel must be between 1 and 16."; return -1; }

    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return -1;
    auto before = captureIfNeeded (track);
    MidiNote note;
    note.startBeat = startBeat;
    note.durationBeats = durationBeats;
    note.pitch = pitch;
    note.velocity = velocity;
    note.channel = channel;
    mc->notes.push_back (note);
    record (before, "Add MIDI note");
    return (int) mc->notes.size() - 1;
}

bool Editor::deleteMidiNote (int track, int clip, int note, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    if (! juce::isPositiveAndBelow (note, (int) mc->notes.size()))
    {
        error = "No note " + juce::String (note) + " in MIDI clip " + juce::String (clip);
        return false;
    }
    auto before = captureIfNeeded (track);
    mc->notes.erase (mc->notes.begin() + note);
    record (before, "Delete MIDI note");
    return true;
}

bool Editor::deleteMidiNotes (int track, int clip, const std::vector<int>& notes, int& deleted, juce::String& error)
{
    deleted = 0;
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    std::vector<bool> gone (mc->notes.size(), false);
    for (const int n : notes)
    {
        if (! juce::isPositiveAndBelow (n, (int) mc->notes.size()))
        {
            error = "No note " + juce::String (n) + " in MIDI clip " + juce::String (clip) + " (it has " + juce::String ((int) mc->notes.size()) + ").";
            return false;
        }
        gone[(size_t) n] = true;
    }
    if (notes.empty()) return true;
    auto before = captureIfNeeded (track);
    std::vector<MidiNote> kept;
    for (size_t i = 0; i < mc->notes.size(); ++i)
        if (! gone[i]) kept.push_back (mc->notes[i]);
    deleted = (int) (mc->notes.size() - kept.size());
    mc->notes = std::move (kept);
    record (before, "Delete MIDI notes");
    return true;
}

bool Editor::moveMidiNote (int track, int clip, int note, double newStartBeat, int newPitch, juce::String& error)
{
    if (! std::isfinite (newStartBeat)) { error = "Note start beat must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiNote* n = midiNoteAt (track, clip, note, error);
    if (n == nullptr) return false;
    const double startBeat = juce::jlimit (0.0, 1e7, newStartBeat);
    const int pitch = juce::jlimit (0, 127, newPitch);
    if (std::abs (startBeat - n->startBeat) < 1e-9 && pitch == n->pitch) return true;
    auto before = captureIfNeeded (track);
    n->startBeat = startBeat;
    n->pitch = pitch;
    record (before, "Move MIDI note");
    return true;
}

bool Editor::resizeMidiNote (int track, int clip, int note, double newDurationBeats, juce::String& error)
{
    if (! std::isfinite (newDurationBeats) || newDurationBeats <= 0.0 || newDurationBeats > 1e6)
    {
        error = "Note duration must be a positive finite number up to 1e6.";
        return false;
    }
    const juce::ScopedLock sl (session.lock);
    MidiNote* n = midiNoteAt (track, clip, note, error);
    if (n == nullptr) return false;
    if (std::abs (newDurationBeats - n->durationBeats) < 1e-9) return true;
    auto before = captureIfNeeded (track);
    n->durationBeats = newDurationBeats;
    record (before, "Resize MIDI note");
    return true;
}

bool Editor::setMidiNoteVelocity (int track, int clip, int note, int velocity, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiNote* n = midiNoteAt (track, clip, note, error);
    if (n == nullptr) return false;
    const int vel = juce::jlimit (1, 127, velocity);
    if (vel == n->velocity) return true;
    auto before = captureIfNeeded (track);
    n->velocity = vel;
    record (before, "MIDI note velocity");
    return true;
}

bool Editor::moveMidiNotes (int track, int clip, const std::vector<int>& notes, double deltaBeats, int deltaPitch, juce::String& error, bool keyPressure)
{
    if (! std::isfinite (deltaBeats)) { error = "Delta beats must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const auto targets = resolveMidiNoteTargets (*mc, notes, false);
    bool changed = false;
    for (int idx : targets)
    {
        const auto& n = mc->notes[(size_t) idx];
        const double nextStart = juce::jlimit (0.0, 1e7, n.startBeat + deltaBeats);
        const int nextPitch = juce::jlimit (0, 127, n.pitch + deltaPitch);
        if (std::abs (nextStart - n.startBeat) >= 1e-9 || nextPitch != n.pitch)
        {
            changed = true;
            break;
        }
    }
    if (! changed) return true;
    auto before = captureIfNeeded (track);
    if (keyPressure) rekeyPressure (mc->controllers, notesAt (*mc, targets), [deltaPitch] (size_t, int pitch) { return juce::jlimit (0, 127, pitch + deltaPitch); });
    for (int idx : targets)
    {
        auto& n = mc->notes[(size_t) idx];
        n.startBeat = juce::jlimit (0.0, 1e7, n.startBeat + deltaBeats);
        n.pitch = juce::jlimit (0, 127, n.pitch + deltaPitch);
    }
    record (before, "Move MIDI notes");
    return true;
}

bool Editor::resizeMidiNotes (int track, int clip, const std::vector<int>& notes, double deltaDurationBeats, juce::String& error)
{
    if (! std::isfinite (deltaDurationBeats)) { error = "Delta duration must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const auto targets = resolveMidiNoteTargets (*mc, notes, false);
    bool changed = false;
    for (int idx : targets)
    {
        const auto& n = mc->notes[(size_t) idx];
        const double nextDur = juce::jlimit (0.05, 1e6, n.durationBeats + deltaDurationBeats);
        if (std::abs (nextDur - n.durationBeats) >= 1e-9)
        {
            changed = true;
            break;
        }
    }
    if (! changed) return true;
    auto before = captureIfNeeded (track);
    for (int idx : targets)
    {
        auto& n = mc->notes[(size_t) idx];
        n.durationBeats = juce::jlimit (0.05, 1e6, n.durationBeats + deltaDurationBeats);
    }
    record (before, "Resize MIDI notes");
    return true;
}

bool Editor::previewMidi (int track, int clip, const std::function<bool (juce::String&)>& op, std::vector<MidiNote>& after, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (gestureDepth > 0) { error = "A drag is in progress; try again when it ends."; return false; }
    if (midiClipAt (track, clip, error) == nullptr) return false;
    const auto state = session.captureEdit();
    const auto undoCopy = undoSteps;
    const auto redoCopy = redoSteps;
    const bool wasDirty = session.dirty;
    const bool ok = op (error);
    if (ok)
        if (const auto* mc = midiClipAt (track, clip, error))
            after = mc->notes;
    session.restoreEdit (state);
    undoSteps = undoCopy;
    redoSteps = redoCopy;
    session.dirty = wasDirty;
    session.publishPlaybackSnapshotLocked();
    session.bumpRevision();
    return ok;
}

bool Editor::restoreSnapshot (const juce::XmlElement& xml, const juce::String& label, juce::String& error)
{
    {
        const juce::ScopedLock sl (session.lock);
        if (gestureDepth > 0) { error = "A drag is in progress; try again when it ends."; return false; }
    }
    auto before = captureStructuralXml();
    if (onBeforeStructureChange)
        onBeforeStructureChange();
    juce::String why;
    if (! session.restoreEditXml (xml, nullptr, &why))
    {
        error = "The snapshot could not be restored: " + (why.isNotEmpty() ? why : juce::String ("it was written by a newer version of Olympus."));
        return false;
    }
    // The snapshot may hold the tracks in another order: what remembers one by number lets go, as after a move (here, and at undo and redo).
    clearClipboard();
    recordStructural (std::move (before), label, true);
    return true;
}

bool Editor::runBatch (const juce::String& label, const std::function<bool (juce::String&)>& calls, bool dryRun, bool& changed, juce::String& error)
{
    changed = false;
    FreeLater later;   // before the lock: the plugins and audio the batch takes out are destroyed after it
    const FreeLater::Scope keeps (later);
    const juce::ScopedLock sl (session.lock);
    if (gestureDepth > 0) { error = "A drag is in progress; try again when it ends."; return false; }
    const auto before = captureStructuralXml();
    const auto undoCopy = undoSteps;
    const auto redoCopy = redoSteps;
    const bool wasDirty = session.dirty;
    const int movesBefore = trackMoves;
    const bool ok = calls (error);
    const auto after = captureStructuralXml();
    changed = ok && (before == nullptr || after == nullptr || ! sameProject (*after, *before));
    if (ok && ! dryRun)
    {
        undoSteps = undoCopy;
        redoSteps = redoCopy;
        if (changed)
        {
            Step step;
            step.label = label;
            step.structural = true;
            step.beforeXml = before;
            step.afterXml = after;
            step.reorders = trackMoves != movesBefore;
            push (std::move (step));
            session.dirty = true;
        }
        else
            session.dirty = wasDirty;
        return true;
    }
    // a refusal, or a dry run: put everything back
    const bool same = before != nullptr && after != nullptr && after->isEquivalentTo (before.get(), true);
    if (! same)
    {
        if (onBeforeStructureChange)
            onBeforeStructureChange();
        if (before == nullptr || ! session.restoreEditXml (*before))
        {
            error = (ok ? juce::String() : error + " ") + "The batch could not be rolled back: reopen the project from its file.";
            return false;
        }
    }
    undoSteps = undoCopy;
    redoSteps = redoCopy;
    session.dirty = wasDirty;
    session.publishPlaybackSnapshotLocked();
    session.bumpRevision();
    return ok;
}

bool Editor::quantizeMidiNotes (int track, int clip, const std::vector<int>& notes, Grid grid, double strength, double swing, juce::String& error)
{
    if (! std::isfinite (strength)) { error = "Quantize strength must be a finite number."; return false; }
    if (! std::isfinite (swing)) { error = "Quantize swing must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const double s = juce::jlimit (0.0, 1.0, strength);
    const double sw = juce::jlimit (0.0, 1.0, swing);
    const TempoMap map = session.tempo;
    if (! (map.gridBeats (grid, 0.0) > 0.0) || s <= 0.0) return true;
    const auto targets = resolveMidiNoteTargets (*mc, notes, true);
    if (targets.empty()) return true;
    const double clipStartBeats = session.tempo.sampleRate > 0.0
                                    ? session.tempo.samplesToBeats ((double) mc->start)
                                    : 0.0;
    // the grid's line is the map's (a bar is as long as the metre at the note); swing moves every other line of a note-free step
    auto snapBeat = [map, grid, clipStartBeats, s, sw] (double localBeat)
    {
        const double timelineBeat = clipStartBeats + localBeat;
        double snapped = map.snapBeat (timelineBeat, grid);
        const double step = map.gridBeats (grid, timelineBeat);
        if (sw > 0.0 && grid != Grid::Bar && (std::llround (std::abs (std::floor (timelineBeat / step + 0.5 + TempoMap::kGridEps))) % 2) == 1)
            snapped += sw * 0.5 * step;
        const double snappedLocal = juce::jlimit (0.0, 1e7, snapped - clipStartBeats);
        return juce::jlimit (0.0, 1e7, localBeat + (snappedLocal - localBeat) * s);
    };
    bool changed = false;
    for (int idx : targets)
    {
        const double q = snapBeat (mc->notes[(size_t) idx].startBeat);
        if (std::abs (q - mc->notes[(size_t) idx].startBeat) > 1e-9) { changed = true; break; }
    }
    if (! changed) return true;
    auto before = captureIfNeeded (track);
    for (int idx : targets)
        mc->notes[(size_t) idx].startBeat = snapBeat (mc->notes[(size_t) idx].startBeat);
    record (before, notes.empty() ? "Quantize MIDI clip" : "Quantize MIDI notes");
    return true;
}

std::vector<int> Editor::duplicateMidiNotes (int track, int clip, const std::vector<int>& notes, double offsetBeats, juce::String& error)
{
    if (! std::isfinite (offsetBeats)) { error = "Offset beats must be a finite number."; return {}; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return {};
    const auto targets = resolveMidiNoteTargets (*mc, notes, false);
    if (targets.empty()) return {};
    auto before = captureIfNeeded (track);
    std::vector<int> created;
    created.reserve (targets.size());
    mc->notes.reserve (mc->notes.size() + targets.size());
    for (int idx : targets)
    {
        MidiNote copy = mc->notes[(size_t) idx];
        copy.startBeat = juce::jlimit (0.0, 1e7, copy.startBeat + offsetBeats);
        created.push_back ((int) mc->notes.size());
        mc->notes.push_back (copy);
    }
    record (before, "Duplicate MIDI notes");
    return created;
}

std::vector<MidiNote> Editor::notesAt (const MidiClip& mc, const std::vector<int>& targets)
{
    std::vector<MidiNote> out;
    for (const int idx : targets) out.push_back (mc.notes[(size_t) idx]);
    return out;
}

bool Editor::carryKeyPressure (int track, int clip, const std::vector<MidiNote>& was, const std::vector<int>& pitches, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    if (pitches.size() != was.size()) { error = "Each note needs its new pitch."; return false; }
    auto list = mc->controllers;
    if (! rekeyPressure (list, was, [&pitches] (size_t k, int) { return juce::jlimit (0, 127, pitches[k]); })) return true;
    auto before = captureIfNeeded (track);
    mc->controllers = std::move (list);
    record (before, "Move MIDI notes");
    return true;
}

bool Editor::transposeMidiNotes (int track, int clip, const std::vector<int>& notes, int semitones, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const auto targets = resolveMidiNoteTargets (*mc, notes, true);
    bool changed = false;
    for (int idx : targets)
    {
        const int nextPitch = juce::jlimit (0, 127, mc->notes[(size_t) idx].pitch + semitones);
        if (nextPitch != mc->notes[(size_t) idx].pitch)
        {
            changed = true;
            break;
        }
    }
    if (! changed) return true;
    auto before = captureIfNeeded (track);
    rekeyPressure (mc->controllers, notesAt (*mc, targets), [semitones] (size_t, int pitch) { return juce::jlimit (0, 127, pitch + semitones); });
    for (int idx : targets)
        mc->notes[(size_t) idx].pitch = juce::jlimit (0, 127, mc->notes[(size_t) idx].pitch + semitones);
    record (before, "Transpose MIDI notes");
    return true;
}

bool Editor::legatoMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    auto targets = resolveMidiNoteTargets (*mc, notes, true);
    if (targets.size() < 2) return true;

    std::sort (targets.begin(), targets.end(), [mc] (int a, int b)
    {
        const auto& na = mc->notes[(size_t) a];
        const auto& nb = mc->notes[(size_t) b];
        if (na.startBeat < nb.startBeat) return true;
        if (nb.startBeat < na.startBeat) return false;
        if (na.pitch != nb.pitch) return na.pitch < nb.pitch;
        return a < b;
    });

    const size_t m = targets.size();
    std::vector<double> durations (m);
    for (size_t k = 0; k < m; ++k)
        durations[k] = mc->notes[(size_t) targets[k]].durationBeats;

    // First: trim same-pitch overlaps.
    for (size_t i = 0; i < m; ++i)
    {
        const auto& a = mc->notes[(size_t) targets[i]];
        for (size_t j = i + 1; j < m; ++j)
        {
            const auto& b = mc->notes[(size_t) targets[j]];
            if (b.pitch == a.pitch)
            {
                if (a.startBeat + durations[i] > b.startBeat)
                    durations[i] = juce::jmin (durations[i], juce::jmax (1e-4, b.startBeat - a.startBeat));
                break;
            }
        }
    }

    // Second: extend each note to the next note starting strictly later unless followed by an earlier same-pitch note.
    for (size_t i = 0; i < m; ++i)
    {
        const auto& ni = mc->notes[(size_t) targets[i]];
        size_t nextIdx = m;
        for (size_t j = i + 1; j < m; ++j)
        {
            if (mc->notes[(size_t) targets[j]].startBeat > ni.startBeat + 1e-6)
            {
                nextIdx = j;
                break;
            }
        }
        if (nextIdx == m)
            continue;

        bool earlierSamePitch = false;
        for (size_t k = i + 1; k < nextIdx; ++k)
        {
            if (mc->notes[(size_t) targets[k]].pitch == ni.pitch)
            {
                earlierSamePitch = true;
                break;
            }
        }
        if (! earlierSamePitch)
            durations[i] = juce::jlimit (0.05, 1e6, mc->notes[(size_t) targets[nextIdx]].startBeat - ni.startBeat);
    }

    bool changed = false;
    for (size_t k = 0; k < m; ++k)
    {
        if (std::abs (durations[k] - mc->notes[(size_t) targets[k]].durationBeats) >= 1e-9)
        {
            changed = true;
            break;
        }
    }
    if (! changed) return true;

    auto before = captureIfNeeded (track);
    for (size_t k = 0; k < m; ++k)
        mc->notes[(size_t) targets[k]].durationBeats = durations[k];
    record (before, "Legato MIDI notes");
    return true;
}

bool Editor::removeOverlapsMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    auto targets = resolveMidiNoteTargets (*mc, notes, true);
    if (targets.size() < 2) return true;

    std::sort (targets.begin(), targets.end(), [mc] (int a, int b)
    {
        const auto& na = mc->notes[(size_t) a];
        const auto& nb = mc->notes[(size_t) b];
        if (na.startBeat < nb.startBeat) return true;
        if (nb.startBeat < na.startBeat) return false;
        if (na.pitch != nb.pitch) return na.pitch < nb.pitch;
        return a < b;
    });

    const size_t m = targets.size();
    std::vector<double> durations (m);
    for (size_t k = 0; k < m; ++k)
        durations[k] = mc->notes[(size_t) targets[k]].durationBeats;

    for (size_t i = 0; i < m; ++i)
    {
        const auto& a = mc->notes[(size_t) targets[i]];
        for (size_t j = i + 1; j < m; ++j)
        {
            const auto& b = mc->notes[(size_t) targets[j]];
            if (b.pitch == a.pitch && b.startBeat > a.startBeat + 1e-9)
            {
                if (a.startBeat + durations[i] > b.startBeat)
                    durations[i] = juce::jmin (durations[i], juce::jmax (1e-4, b.startBeat - a.startBeat));
                break;
            }
        }
    }

    bool changed = false;
    for (size_t k = 0; k < m; ++k)
    {
        if (std::abs (durations[k] - mc->notes[(size_t) targets[k]].durationBeats) >= 1e-9)
        {
            changed = true;
            break;
        }
    }
    if (! changed) return true;

    auto before = captureIfNeeded (track);
    for (size_t k = 0; k < m; ++k)
        mc->notes[(size_t) targets[k]].durationBeats = durations[k];
    record (before, "Remove MIDI note overlaps");
    return true;
}

bool Editor::invertMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const auto targets = resolveMidiNoteTargets (*mc, notes, true);
    if (targets.size() < 2) return true;

    int minPitch = 127;
    int maxPitch = 0;
    for (int idx : targets)
    {
        minPitch = juce::jmin (minPitch, mc->notes[(size_t) idx].pitch);
        maxPitch = juce::jmax (maxPitch, mc->notes[(size_t) idx].pitch);
    }

    bool changed = false;
    for (int idx : targets)
    {
        const int inv = juce::jlimit (0, 127, minPitch + maxPitch - mc->notes[(size_t) idx].pitch);
        if (inv != mc->notes[(size_t) idx].pitch) { changed = true; break; }
    }
    if (! changed) return true;

    auto before = captureIfNeeded (track);
    rekeyPressure (mc->controllers, notesAt (*mc, targets), [sum = minPitch + maxPitch] (size_t, int pitch) { return juce::jlimit (0, 127, sum - pitch); });
    for (int idx : targets)
        mc->notes[(size_t) idx].pitch = juce::jlimit (0, 127, minPitch + maxPitch - mc->notes[(size_t) idx].pitch);
    record (before, "Invert MIDI notes");
    return true;
}

bool Editor::reverseMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const auto targets = resolveMidiNoteTargets (*mc, notes, true);
    if (targets.size() < 2) return true;

    double minStart = std::numeric_limits<double>::max();
    double maxEnd = 0.0;
    for (int idx : targets)
    {
        const auto& n = mc->notes[(size_t) idx];
        minStart = juce::jmin (minStart, n.startBeat);
        maxEnd = juce::jmax (maxEnd, n.startBeat + n.durationBeats);
    }

    bool changed = false;
    for (int idx : targets)
    {
        const auto& n = mc->notes[(size_t) idx];
        const double rev = juce::jlimit (0.0, 1e7, minStart + maxEnd - (n.startBeat + n.durationBeats));
        if (std::abs (rev - n.startBeat) > 1e-9) { changed = true; break; }
    }
    if (! changed) return true;

    auto before = captureIfNeeded (track);
    for (int idx : targets)
    {
        auto& n = mc->notes[(size_t) idx];
        n.startBeat = juce::jlimit (0.0, 1e7, minStart + maxEnd - (n.startBeat + n.durationBeats));
    }
    record (before, "Reverse MIDI notes");
    return true;
}

bool Editor::strumMidiNotes (int track, int clip, const std::vector<int>& notes, double spacingBeats, bool down, juce::String& error)
{
    if (! std::isfinite (spacingBeats) || spacingBeats <= 0.0 || spacingBeats > 4.0) { error = "Strum spacing must be above 0 and at most 4 beats."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    auto targets = resolveMidiNoteTargets (*mc, notes, true);
    std::sort (targets.begin(), targets.end(), [mc] (int x, int y)
    {
        const auto& a = mc->notes[(size_t) x]; const auto& b = mc->notes[(size_t) y];
        return a.startBeat != b.startBeat ? a.startBeat < b.startBeat : a.pitch < b.pitch;
    });
    constexpr double kChordTolerance = 1.0 / 32.0;
    std::vector<std::pair<int, double>> moves;   // note index, new start
    for (size_t i = 0; i < targets.size();)
    {
        size_t j = i + 1;
        while (j < targets.size() && mc->notes[(size_t) targets[j]].startBeat - mc->notes[(size_t) targets[i]].startBeat < kChordTolerance) ++j;
        const double chordStart = mc->notes[(size_t) targets[i]].startBeat;
        const size_t n = j - i;
        if (n >= 2)
            for (size_t k = 0; k < n; ++k)
            {
                const size_t order = down ? k : n - 1 - k;   // targets are low to high
                moves.push_back ({ targets[i + k], chordStart + spacingBeats * (double) order });
            }
        i = j;
    }
    if (moves.empty()) return true;
    auto before = captureIfNeeded (track);
    for (const auto& [idx, start] : moves)
    {
        auto& n = mc->notes[(size_t) idx];
        const double end = n.startBeat + n.durationBeats;
        n.startBeat = start;
        n.durationBeats = juce::jmax (0.05, end - start);
    }
    record (before, "Strum MIDI notes");
    return true;
}

bool Editor::addMidiNotes (int track, int clip, const std::vector<MidiNote>& notes, int& first, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    for (const auto& n : notes)
    {
        if (! std::isfinite (n.startBeat) || n.startBeat < 0.0 || n.startBeat > 1e7) { error = "A note start must be between 0 and 1e7 beats."; return false; }
        if (! std::isfinite (n.durationBeats) || n.durationBeats <= 0.0 || n.durationBeats > 1e6) { error = "A note duration must be above 0 and at most 1e6 beats."; return false; }
        if (n.pitch < 0 || n.pitch > 127 || n.velocity < 1 || n.velocity > 127 || n.channel < 1 || n.channel > 16) { error = "A note's pitch is 0-127, its velocity 1-127 and its channel 1-16."; return false; }
    }
    first = (int) mc->notes.size();
    if (notes.empty()) return true;
    auto before = captureIfNeeded (track);
    for (const auto& n : notes) mc->notes.push_back (n);
    record (before, "Add MIDI notes");
    return true;
}

bool Editor::controllersValid (const std::vector<MidiController>& events, juce::String& error)
{
    for (const auto& c : events)
    {
        if (! std::isfinite (c.beat) || c.beat < 0.0 || c.beat > 1e7) { error = "A controller's beat must be between 0 and 1e7."; return false; }
        if (c.channel < 1 || c.channel > 16) { error = "A controller's channel is 1-16."; return false; }
        if (c.kind == MidiController::Kind::Cc && (c.number < 0 || c.number > 127 || c.value < 0 || c.value > 127)) { error = "A control change's number and value are 0-127."; return false; }
        if (c.kind == MidiController::Kind::Bend && (c.value < -8192 || c.value > 8191)) { error = "A pitch bend is -8192 to 8191."; return false; }
        if (c.kind != MidiController::Kind::Cc && c.kind != MidiController::Kind::Bend && (c.value < 0 || c.value > 127)) { error = "A pressure's value and a program number are 0-127."; return false; }
        if (c.kind == MidiController::Kind::KeyPressure && (c.number < 0 || c.number > 127)) { error = "The key of a key pressure is 0-127."; return false; }
    }
    return true;
}

bool Editor::addMidiControllers (int track, int clip, const std::vector<MidiController>& events, bool clear, int& added, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    if (! controllersValid (events, error)) return false;
    added = (int) events.size();
    if (events.empty() && (! clear || mc->controllers.empty())) return true;
    auto before = captureIfNeeded (track);
    if (clear) mc->controllers.clear();
    for (const auto& c : events) mc->controllers.push_back (c);
    sortControllers (mc->controllers);
    record (before, "Add MIDI controllers");
    return true;
}

bool Editor::setMidiControllers (int track, int clip, const std::vector<MidiController>& list, const juce::String& label, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    if (! controllersValid (list, error)) return false;
    std::vector<MidiController> sorted = list;
    sortControllers (sorted);
    bool same = sorted.size() == mc->controllers.size();
    for (size_t i = 0; same && i < sorted.size(); ++i)
    {
        const auto& a = sorted[i];
        const auto& b = mc->controllers[i];
        same = std::abs (a.beat - b.beat) < 1.0e-12 && a.kind == b.kind && a.number == b.number && a.value == b.value && a.channel == b.channel;
    }
    if (same) return true;
    auto before = captureIfNeeded (track);
    mc->controllers = std::move (sorted);
    record (before, label.isEmpty() ? juce::String ("Edit MIDI controllers") : label);
    return true;
}

bool Editor::humanizeMidiNotes (int track, int clip, const std::vector<int>& notes, double maxTimingBeats, int maxVelocityDelta, juce::String& error)
{
    if (! std::isfinite (maxTimingBeats)) { error = "Timing humanize amount must be a finite number."; return false; }
    const juce::ScopedLock sl (session.lock);
    MidiClip* mc = midiClipAt (track, clip, error);
    if (mc == nullptr) return false;
    const double timingRange = juce::jlimit (0.0, 1e6, maxTimingBeats);
    const int velRange = juce::jlimit (0, 127, maxVelocityDelta);
    if (timingRange <= 0.0 && velRange <= 0) return true;
    const auto targets = resolveMidiNoteTargets (*mc, notes, true);
    if (targets.empty()) return true;

    auto splitMix64 = [] (std::uint64_t x) -> std::uint64_t
    {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    };

    std::vector<double> nextStarts (targets.size());
    std::vector<int> nextVels (targets.size());
    bool changed = false;
    for (size_t k = 0; k < targets.size(); ++k)
    {
        const int idx = targets[k];
        const auto& n = mc->notes[(size_t) idx];
        const std::uint64_t seed = splitMix64 (static_cast<std::uint64_t> (idx) * 0x9e3779b97f4a7c15ULL
                                               ^ static_cast<std::uint64_t> (n.pitch) * 0xbf58476d1ce4e5b9ULL
                                               ^ static_cast<std::uint64_t> (std::llround (n.startBeat * 1e6)));
        const std::uint64_t h1 = splitMix64 (seed);
        const std::uint64_t h2 = splitMix64 (seed ^ 0x517cc1b727220a95ULL);
        const double u1 = static_cast<double> (h1 >> 11) * (1.0 / 9007199254740992.0);
        const double dt = (u1 * 2.0 - 1.0) * timingRange;
        const int dv = velRange > 0 ? static_cast<int> (h2 % static_cast<std::uint64_t> (2 * velRange + 1)) - velRange : 0;

        nextStarts[k] = juce::jlimit (0.0, 1e7, n.startBeat + dt);
        nextVels[k] = juce::jlimit (1, 127, n.velocity + dv);
        if (std::abs (nextStarts[k] - n.startBeat) >= 1e-9 || nextVels[k] != n.velocity)
            changed = true;
    }
    if (! changed) return true;

    auto before = captureIfNeeded (track);
    for (size_t k = 0; k < targets.size(); ++k)
    {
        auto& n = mc->notes[(size_t) targets[k]];
        n.startBeat = nextStarts[k];
        n.velocity = nextVels[k];
    }
    record (before, "Humanize MIDI notes");
    return true;
}
} // namespace olympus
